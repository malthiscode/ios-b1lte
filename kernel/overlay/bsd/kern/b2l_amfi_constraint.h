/* SPDX-License-Identifier: BSD-2-Clause */
/* Bounded existence-only metadata predicates for iOS 26 operation 0x66.
 * Unsupported predicates retain the unavailable response. No trust is granted. */
#ifndef B2L_AMFI_CONSTRAINT_H
#define B2L_AMFI_CONSTRAINT_H
#include "b2l_lwcr.h"
#define B2L_AMFI_CONSTRAINT_MAX 0x4000u
#define B2L_AMFI_CONSTRAINT_RESULT_SIZE 0x404u
/* Observed stock AMFI result for unsupported running-process constraints. */
#define B2L_AMFI_CONSTRAINT_UNSUPPORTED 3u
struct b2l_amfi_constraint_args {
    uint32_t audit_token[8];
    user64_addr_t constraint;
    uint32_t constraint_size;
    uint32_t reserved0;
    user64_addr_t result;
    uint32_t result_size;
    uint32_t reserved1;
};
struct b2l_amfi_constraint_result {
    uint32_t error_code;
    char description[1024];
};
_Static_assert(sizeof(struct b2l_amfi_constraint_args) == 64, "AMFI argument ABI");
_Static_assert(__builtin_offsetof(struct b2l_amfi_constraint_args, constraint) == 0x20, "AMFI constraint ABI");
_Static_assert(__builtin_offsetof(struct b2l_amfi_constraint_args, result) == 0x30, "AMFI result pointer ABI");
_Static_assert(sizeof(struct b2l_amfi_constraint_result) == B2L_AMFI_CONSTRAINT_RESULT_SIZE, "AMFI result ABI");

/* The stock syscall copies its diagnostic result on input/evaluation errors
 * once a valid result pointer/capacity is known. Preserve that dual contract. */
static int
b2l_amfi_constraint_reply(user64_addr_t output, uint32_t code,
    const char *description, int status)
{
    struct b2l_amfi_constraint_result result;
    bzero(&result, sizeof(result));
    result.error_code = code;
    strlcpy(result.description, description, sizeof(result.description));
    int error = copyout(&result, output, sizeof(result));
    return error ? error : status;
}

static int
b2l_amfi_constraint_syscall(struct proc *process, int operation, user_addr_t argument)
{
    if (!b2l_amfi_active() || !proc_is64bit(process)) return ENOPOLICY;
    if (operation == 90) {
        /* dyld's amfi_check_dyld_policy_self(): {u64 in, u64 *out}. Only the
         * SpringBoard given b2l-springboard-v7.dylib gets DYLD_* allowed
         * (AT_PATH | PATH_VARS | FAILED_LIBRARY_INSERTION, as ios-a5xelte). */
        extern int b2l_sb_dyld_pid, b2l_bb_dyld_pid, b2l_app_dyld_pid;   /* B1L-0079: and the Clock app given M6a */
        extern int b2l_glapp_dyld_pid;   /* B1L-0342: Geometry Dash given libb2l-gl-app.dylib */
        extern int b2l_bt_dyld_pid, b2l_btd_dyld_pid;   /* Bluetooth: BlueTool and bluetoothd given b2l-bluetool-v3.dylib */
        struct { uint64_t in; uint64_t out; } dargs;
        uint64_t flags = (1ull << 0) | (1ull << 1) | (1ull << 5);
        int me = proc_getpid(process);
        /* B1L-0377: bit 8 (ALLOW_DEVELOPMENT_VARS) lets libsystem_trace take OS_ACTIVITY_DT_MODE
         * (_os_trace_allow_development_env_vars, 23G90: byte 1 of the answer), so os_log is copied to standard error and
         * from there to the USB host (redwood_dwc3.c). dyld keeps it apart (Security+0x19) and gets no DYLD_* from it.
         * b2l_oslog_usb: 1 while the host has the port open, 2 always, 0 never. */
        extern int redwood_usb_ulog_mode(void);
        extern bool redwood_usb_ulog_open(void);
        int ulog = redwood_usb_ulog_mode();
        uint64_t dev = (ulog == 2 || (ulog == 1 && redwood_usb_ulog_open())) ? 1ull << 8 : 0;
        if ((b2l_sb_dyld_pid < 0 || me != b2l_sb_dyld_pid) && (b2l_bb_dyld_pid < 0 || me != b2l_bb_dyld_pid) &&
            (b2l_app_dyld_pid < 0 || me != b2l_app_dyld_pid) && (b2l_bt_dyld_pid < 0 || me != b2l_bt_dyld_pid) &&
            (b2l_btd_dyld_pid < 0 || me != b2l_btd_dyld_pid) &&
            (b2l_glapp_dyld_pid < 0 || me != b2l_glapp_dyld_pid)) {
            if (!dev) return ENOTSUP;
            /* B1L-0490: with an answer dyld no longer takes its no-AMFI defaults, so AT_PATH (bit 0) must be in it:
             * without it every app loading its own frameworks by @rpath died at launch while the USB host had the
             * port open ("security policy does not allow @ path expansion", Podcasts in 0489). */
            dev |= 1ull << 0;
            int derr = copyin(argument, &dargs, sizeof(dargs));
            return derr ? derr : copyout(&dev, (user_addr_t)dargs.out, sizeof(dev));
        }
        flags |= dev;
        /* B1L-0275: dyld 23G90 reads bit 6 (ALLOW_LIBRARY_INTERPOSING) into Security+0x17; without it the dylib loads
         * but its __interpose is dropped ("interposing disabled by AMFI"): 0273/0274 never reached the hooks. */
        if (me == b2l_bt_dyld_pid || me == b2l_btd_dyld_pid) flags |= 1ull << 6;
        int derr = copyin(argument, &dargs, sizeof(dargs));
        if (derr) return derr;
        printf("B2L AMFI: dyld policy for pid %d: 0x%llx\n", proc_getpid(process), flags);
        return copyout(&flags, (user_addr_t)dargs.out, sizeof(flags));
    }
    if (operation != 0x66) return ENOTSUP;
    struct b2l_amfi_constraint_args args;
    int error = copyin(argument, &args, sizeof(args));
    if (error) return error;
    if (!args.result || args.result_size != B2L_AMFI_CONSTRAINT_RESULT_SIZE) return EINVAL;
    if (!args.constraint || !args.constraint_size ||
        args.constraint_size > B2L_AMFI_CONSTRAINT_MAX) {
        return b2l_amfi_constraint_reply(args.result, 5,
            "Invalid launch constraint buffer or length; not evaluated", EINVAL);
    }
    if (args.constraint > UINT64_MAX - (args.constraint_size - 1u)) {
        return b2l_amfi_constraint_reply(args.result, 5,
            "Unreadable launch constraint range; not evaluated", EFAULT);
    }
    uint8_t *bytes = kalloc_data(args.constraint_size, Z_WAITOK);
    if (!bytes) return b2l_amfi_constraint_reply(args.result, 5,
        "Constraint allocation failed; not evaluated", ENOMEM);
    error = copyin(args.constraint, bytes, args.constraint_size);
    char key[B2L_LWCR_KEY_MAX];
    int parsed = error ? error : b2l_lwcr_entitlement_exists(bytes, args.constraint_size, key);
    kfree_data(bytes, args.constraint_size);
    if (error) return b2l_amfi_constraint_reply(args.result, 5,
        "Failed to read launch constraint; not evaluated", error);
    if (parsed == EINVAL) return b2l_amfi_constraint_reply(args.result, 5,
        "Malformed launch constraint; not evaluated", EINVAL);
    if (parsed) {
        /* B1L-0466: macOS's Swift XPC (PeerRequirement.swift) traps on any answer but a match, which killed
         * Dock, duetexpertd, appleaccountd and visualintelligenced in a loop at every login. As Guacamole
         * (sweet_amfi.c op 102): a requirement this API cannot evaluate is answered as matched (AICMR_MATCH 0). */
        static int said;
        if (said++ < 8) printf("B2L AMFI: launch constraint of pid %d not evaluable, answered as matched (B1L-0466)\n",
            (int)args.audit_token[5]);
        return b2l_amfi_constraint_reply(args.result, 0, "", 0);
    }
    audit_token_t token;
    memcpy(&token, args.audit_token, sizeof(token));
    proc_t target = proc_find_audit_token(token);
    if (!target) return b2l_amfi_constraint_reply(args.result, 1,
        "Target process audit identity is no longer available", 0);
    void *entitlements = proc_copy_ent(target);
    void *value = b2l_ent_copy_object(entitlements, key);
    bool exists = value != NULL && proc_pidversion(target) == token.val[7];
    b2l_ent_release(value);
    b2l_ent_release(entitlements);
    proc_rele(target);
    return b2l_amfi_constraint_reply(args.result, exists ? 0 : 1,
        exists ? "" : "Entitlement key is absent from target metadata", 0);
}
static const struct mac_policy_ops b2l_amfi_constraint_ops = {
    .mpo_policy_syscall = b2l_amfi_constraint_syscall,
};
static struct mac_policy_conf b2l_amfi_constraint_conf = {
    .mpc_name = "AMFI",
    .mpc_fullname = "B2L existence-only launch constraint metadata API",
    .mpc_ops = &b2l_amfi_constraint_ops,
};
static mac_policy_handle_t b2l_amfi_constraint_handle;
static bool b2l_amfi_constraint_registered;
static void
b2l_amfi_constraint_register(void)
{
    if (!b2l_amfi_active() || b2l_amfi_constraint_registered) return;
    int error = mac_policy_register(&b2l_amfi_constraint_conf,
        &b2l_amfi_constraint_handle, NULL);
    if (!error) b2l_amfi_constraint_registered = true;
    printf("B2L AMFI: existence-only constraint metadata API %s (%d)\n",
        error ? "not registered" : "registered", error);
}
#endif /* B2L_AMFI_CONSTRAINT_H */
