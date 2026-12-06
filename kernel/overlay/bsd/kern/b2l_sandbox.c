/* SPDX-License-Identifier: BSD-2-Clause */
/* Built-in development policy for the explicitly unsigned B2L port.
 * This registers the name queried by libsystem_sandbox; it does not implement
 * production profile enforcement or container paths. Private development
 * extension capabilities have separate bounded lifetime bookkeeping. */
#if defined(ARM64_BOARD_CONFIG_B2L) && CONFIG_MACF
#include <sys/types.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <sys/kauth.h>
#include <sys/proc.h>
#include <sys/proc_private.h>
#include <sys/random.h>
#include <kern/locks.h>
#include <sys/priv.h>
#include <sys/codesign.h>
#include <sys/proc_internal.h>
#include <sys/vnode.h>
#include <kern/task.h>
#include <bsm/audit.h>
#include <sys/ubc.h>
#include <security/mac_policy.h>
#include <os/atomic_private.h>
#include <os/refcnt.h>
#include <kern/kalloc.h>
#include <kern/mach_filter.h>
#include <arm64/b2l_arm64e_compat.h>
#include <arm64/b2l_diag.h>

void b2l_sandbox_register(void);

static _Atomic uint64_t b2l_sandbox_seen[2];
static _Atomic uint32_t b2l_sandbox_other_seen;
static _Atomic uint64_t b2l_sandbox_priv_seen;
static _Atomic uint32_t b2l_sandbox_other_priv_seen;
static bool b2l_sandbox_registered; /* only written by the BSD init thread */
static mac_policy_handle_t b2l_sandbox_handle;

static bool
b2l_sandbox_development_enabled(void)
{
    return b2l_arm64e_compat_enabled() && !cs_process_global_enforcement();
}

#include "b2l_sandbox_extensions.h"
#include "b2l_mach_filter.h"

/* At most129 operation and65 privilege lines per boot, regardless of callers.
 * Only numeric API identifiers are logged; no task names, IDs or user data. */
static void
b2l_sandbox_log_operation(int operation)
{
    if (operation >= 0 && operation < 128) {
        unsigned index = (unsigned)operation / 64u;
        uint64_t bit = UINT64_C(1) << ((unsigned)operation % 64u);
        if (!(os_atomic_or_orig(&b2l_sandbox_seen[index], bit, relaxed) & bit)) {
            printf("B2L Sandbox: operation %d\n", operation);
        }
    } else if (!os_atomic_xchg(&b2l_sandbox_other_seen, 1u, relaxed)) {
        printf("B2L Sandbox: unrecognized operation range\n");
    }
}

/* Verified iOS26 op0x43 is two pointers to64-bit outputs. Keep the successful
 * zero-output contract, rather than the older A5 ENOENT behavior for this op.
 * A later copyout failure may follow an already completed earlier copyout,
 * matching normal copyio semantics; no fabricated nonzero outputs are used. */
static int
b2l_sandbox_container_expected(user_addr_t argument)
{
    struct { user64_addr_t expected; user64_addr_t restricted; } outputs;
    const uint64_t none = 0;
    int error = copyin(argument, &outputs, sizeof(outputs));
    if (error) return error;
    if (outputs.expected) {
        error = copyout(&none, outputs.expected, sizeof(none));
        if (error) return error;
    }
    if (outputs.restricted) {
        error = copyout(&none, outputs.restricted, sizeof(none));
    }
    return error;
}

/* B1L-0489: sandbox_check(pid, NULL, SANDBOX_FILTER_NONE) asks "is this process sandboxed at all": libsystem_sandbox's
 * sandbox_check_common sends op 2 with { u64 result address, u64 pid, u64 operation (0 here), u64 filter type, u64 filter
 * argument, u64 flags } and reads the 8-byte result: non-zero means sandboxed. Answering 0 (unconfined) made iMessage's
 * MessagesBlastDoorService stop at start ("BlastDoor/Sandbox.swift:62: Fatal error: BlastDoor cannot run unsandboxed",
 * 0488, every ~10 s). Only the BlastDoor services are told "sandboxed", and only for that question; every operation check
 * stays allowed. */
static int
b2l_sandbox_check_whole(struct proc *process, user_addr_t argument)
{
    struct { uint64_t result, pid, operation, filter, filter_arg, flags; } a;
    static _Atomic uint32_t said;
    uint64_t one = 1;

    if (strnstr(proc_best_name(process), "BlastDoor", MAXCOMLEN + 1) == NULL) {
        return 0;
    }
    if (copyin(argument, &a, sizeof(a)) != 0 || a.operation != 0 || a.filter != 0 || a.result == 0) {
        return 0;
    }
    if (os_atomic_inc_orig(&said, relaxed) < 4) {
        printf("B2L Sandbox: B1L-0489 %s[%d] asked whether it is sandboxed: yes\n", proc_best_name(process),
            proc_pid(process));
    }
    return copyout(&one, (user_addr_t)a.result, sizeof(one));
}

static int
b2l_sandbox_syscall(struct proc *process, int operation, user_addr_t argument)
{
    /* Also gate callbacks, so an enforcement transition cannot leave this
     * provider permissive after its boot-time registration decision. */
    if (!b2l_sandbox_development_enabled() || !proc_is64bit(process)) {
        return ENOPOLICY;
    }
    b2l_sandbox_log_operation(operation);
    switch (operation) {
    case 2: /* B1L-0489: sandbox_check */
        return b2l_sandbox_check_whole(process, argument);
    case 4: /* container-path query: no fabricated path */
        return ENOENT;
    case 5: case 6: case 7: case 0x50:
        return b2l_extension_syscall(process, operation, argument);
    case 0x43:
        return b2l_sandbox_container_expected(argument);
    default:
        /* Explicit unconfined development behavior, matching the A5 port. */
        return 0;
    }
}

static _Atomic uint32_t b2l_sandbox_upipe_seen;

static int
b2l_sandbox_priv_grant(kauth_cred_t credential __unused, int privilege)
{
    if (!b2l_sandbox_development_enabled()) return EPERM;
    /* B1L-0282: bluetoothd's A2DP audio goes through a Skywalk user pipe; it holds
     * com.apple.private.skywalk.register-user-pipe, which the real Sandbox turns into this privilege.
     * Without it (0281) __nexus_register got EPERM and bluetoothd crashed in os_channel_get_fd(NULL)
     * as soon as headphones connected. Granted to bluetoothd only (pid recorded at its exec). */
    extern int b2l_btd_dyld_pid;
    if (privilege == PRIV_SKYWALK_REGISTER_USER_PIPE && b2l_btd_dyld_pid > 0 &&
        proc_selfpid() == b2l_btd_dyld_pid) {
        if (!os_atomic_xchg(&b2l_sandbox_upipe_seen, 1u, relaxed)) {
            printf("B2L Sandbox: Skywalk user pipe granted to bluetoothd (pid %d)\n", b2l_btd_dyld_pid);
        }
        return 0;
    }
    if (privilege >= 1000 && privilege < 1064) {
        uint64_t bit = UINT64_C(1) << ((unsigned)privilege - 1000u);
        if (!(os_atomic_or_orig(&b2l_sandbox_priv_seen, bit, relaxed) & bit)) {
            printf("B2L Sandbox: privilege %d %s\n", privilege,
                privilege == PRIV_WORK_INTERVAL ? "granted" : "not granted");
        }
    } else if (!os_atomic_xchg(&b2l_sandbox_other_priv_seen, 1u, relaxed)) {
        printf("B2L Sandbox: other privilege not granted\n");
    }
    return privilege == PRIV_WORK_INTERVAL ? 0 : EPERM;
}

static const struct mac_policy_ops b2l_sandbox_ops = {
    .mpo_policy_syscall = b2l_sandbox_syscall,
    .mpo_priv_grant = b2l_sandbox_priv_grant,
    .mpo_proc_notify_exit = b2l_extension_process_exit,
};

static struct mac_policy_conf b2l_sandbox_conf = {
    .mpc_name = "Sandbox",
    .mpc_fullname = "B2L unsigned development Sandbox policy",
    .mpc_ops = &b2l_sandbox_ops,
};

#if XNU_TARGET_OS_OSX
/* macOS: cfprefsd exits ("Failure to configure quarantine") when no "Quarantine" policy answers __mac_syscall, and
 * macOS gets it from a kext this kernel lacks. Stand-in: accept every call, quarantine nothing, log the first 32.
 * (Approach from ios-guacamole xnu/macos27/0005.) */
static unsigned b2l_qtn_logged;
static mac_policy_handle_t b2l_qtn_handle;

/*
 * B1L-0426 (from ios-guacamole xnu/macos27/0027, 2026-11-23): responsibility. tccd builds an "attribution chain" for every TCC request from libquarantine's
 * responsibility_* calls, which are __mac_syscall("Quarantine", 180..187) (research: outputs/libquarantine-
 * responsibility.txt). The stand-in above answered them 0 without filling anything, so tccd got PID 0 back
 * ("proc_pidpath_audittoken() failed from PID[0]", "failed to construct a process for the responsible audit token",
 * "Failed to create attribution chain") and denied every request: the Accessibility Keyboard's key events ("Sender is
 * prohibited from synthesizing events"), the nameless "Application" prompt, all TCC. Answered now; the responsible
 * process is the one launchd/posix_spawn recorded (p_responsible_pid) when it is alive, else the process itself.
 *   180 get        {pid, int32 *resp_pid, uint64 *resp_uniqueid, [get2 fields: refused]}
 *   181 set        {pid, responsible pid}
 *   182 get3       {pid, pidversion, audit_token_t *resp_token (token query) | 0 (attribution query), ...}
 *   183-187        set audit-token / hosted path / team: accepted, nothing kept
 */
extern void proc_set_responsible_pid(proc_t target_proc, pid_t responsible_pid);

static proc_t
b2l_resp_find(pid_t pid, int64_t pidversion, bool check_version)
{
	proc_t t = proc_find(pid);
	if (t == PROC_NULL) {
		return PROC_NULL;
	}
	if (check_version && pidversion != 0 && proc_pidversion(t) != (int)pidversion) {
		proc_rele(t);
		return PROC_NULL;
	}
	pid_t rp = t->p_responsible_pid;
	if (rp > 0 && rp != proc_pid(t)) {
		proc_t r = proc_find(rp);
		if (r != PROC_NULL) {
			proc_rele(t);
			return r;
		}
	}
	return t;
}

static int
b2l_resp_put64(user_addr_t where, uint64_t v)
{
	return where ? copyout(&v, where, sizeof(v)) : 0;
}

static int
b2l_resp_put32(user_addr_t where, uint32_t v)
{
	return where ? copyout(&v, where, sizeof(v)) : 0;
}

/* a string into (size pointer, buffer): in, the buffer's size; out, the length with its NUL (0: none) */
static int
b2l_resp_putstr(user_addr_t sizep, user_addr_t buf, const char *str)
{
	uint64_t cap = 0, len = str ? strlen(str) + 1 : 0;
	if (!sizep) {
		return 0;
	}
	int e = copyin(sizep, &cap, sizeof(cap));
	if (e) {
		return e;
	}
	if (len > cap || !buf) {
		len = 0;
	}
	if (len && (e = copyout(str, buf, (size_t)len))) {
		return e;
	}
	return copyout(&len, sizep, sizeof(len));
}

static int
b2l_resp_attribution(proc_t r, const uint64_t *f)
{
	int e = 0;
	char *path = kalloc_data(MAXPATHLEN, Z_WAITOK | Z_ZERO);
	vnode_t vp = proc_getexecutablevnode(r);
	if (path && vp != NULLVP) {
		int len = MAXPATHLEN;
		if (vn_getpath(vp, path, &len) != 0) {
			path[0] = 0;
		}
	}
	if (vp != NULLVP) {
		vnode_put(vp);
	}
	uint8_t zero32[32] = { 0 };
	uint32_t csflags = proc_getcsflags(r);
	bool platform = csproc_get_platform_binary(r) != 0;
	const char *ident = cs_identity_get(r), *team = csproc_get_teamid(r);
	if (!e) e = b2l_resp_putstr(f[0x18 / 8], f[0x20 / 8], path && path[0] ? path : NULL);    /* binary path */
	if (!e) e = b2l_resp_put64(f[0x28 / 8], 0);                                               /* binary offset */
	if (!e) e = b2l_resp_putstr(f[0x30 / 8], f[0x38 / 8], team);                              /* team ID */
	if (!e) e = b2l_resp_putstr(f[0x40 / 8], f[0x48 / 8], ident);                             /* signing ID */
	if (!e && f[0x50 / 8]) e = copyout(zero32, f[0x50 / 8], 16);                                /* user UUID */
	if (!e) e = b2l_resp_put64(f[0x58 / 8], platform ? 1 : 0);                                /* bit 0: platform */
	if (!e) e = b2l_resp_putstr(f[0x60 / 8], f[0x68 / 8], NULL);                              /* entitlements: none */
	if (!e) e = b2l_resp_putstr(f[0x70 / 8], f[0x78 / 8], NULL);                              /* hosted path */
	if (!e && f[0x80 / 8]) e = copyout(zero32, f[0x80 / 8], 32);                                /* persistent ID */
	if (!e) e = b2l_resp_put32(f[0x88 / 8], proc_platform(r));
	if (!e) e = b2l_resp_put32(f[0x90 / 8], proc_sdk(r));
	if (!e) e = b2l_resp_put64(f[0x98 / 8], csflags);
	if (!e) e = b2l_resp_put32(f[0xa0 / 8], 0);
	if (!e) e = b2l_resp_put64(f[0xa8 / 8], 0);
	if (!e) e = b2l_resp_putstr(f[0xb0 / 8], f[0xb8 / 8], NULL);                              /* hosted team ID */
	if (!e && f[0xc0 / 8]) {
		uint8_t b = 0;
		e = copyout(&b, f[0xc0 / 8], 1);
	}
	if (path) {
		kfree_data(path, MAXPATHLEN);
	}
	return e;
}

static int
b2l_qtn_syscall(struct proc *p, int call, user_addr_t arg)
{
	int ret = 0;
	if (call == 180 && arg) {
		uint64_t f[5];
		if ((ret = copyin(arg, f, sizeof(f))) == 0) {
			if (f[3] != 0) {
				ret = ENOTSUP;          /* the get2 form (path out): no caller in tccd */
			} else {
				proc_t r = b2l_resp_find((pid_t)f[0], 0, false);
				if (r == PROC_NULL) {
					ret = ESRCH;
				} else {
					ret = b2l_resp_put32(f[1], (uint32_t)proc_pid(r));
					if (!ret) ret = b2l_resp_put64(f[2], proc_uniqueid(r));
					proc_rele(r);
				}
			}
		}
	} else if (call == 181 && arg) {
		int64_t f[2];
		if ((ret = copyin(arg, f, sizeof(f))) == 0 && f[0] > 0 && f[1] > 0 &&
		    (f[0] == proc_pid(p) || kauth_cred_issuser(kauth_cred_get()))) {
			proc_t t = proc_find((pid_t)f[0]);
			if (t != PROC_NULL) {
				proc_set_responsible_pid(t, (pid_t)f[1]);
				proc_rele(t);
			}
		}
	} else if (call == 182 && arg) {
		uint64_t f[0xc8 / 8];
		if ((ret = copyin(arg, f, 0x28)) == 0) {
			bool token_query = f[2] != 0;
			if (!token_query) {
				ret = copyin(arg, f, sizeof(f));
			}
			proc_t r = ret ? PROC_NULL : b2l_resp_find((pid_t)f[0], (int64_t)f[1], true);
			if (!ret && r == PROC_NULL) {
				ret = ESRCH;
			} else if (!ret && token_query) {
				audit_token_t tok;
				task_get_audit_token(proc_task(r), &tok);
				ret = copyout(&tok, (user_addr_t)f[2], sizeof(tok));
				if (!ret) ret = b2l_resp_put64(f[3], proc_uniqueid(r));
			} else if (!ret) {
				ret = b2l_resp_attribution(r, f);
			}
			if (r != PROC_NULL) {
				proc_rele(r);
			}
		}
	}
	if (b2l_qtn_logged < 64) {
		char name[20];
		b2l_qtn_logged++;
		proc_name(proc_pid(p), name, sizeof(name));
		printf("B2L Quarantine: %s[%d] op %d -> %d\n", name, proc_pid(p), call, ret);
	}
	return ret;
}

static const struct mac_policy_ops b2l_qtn_ops = { .mpo_policy_syscall = b2l_qtn_syscall };
static struct mac_policy_conf b2l_qtn_conf = {
    .mpc_name = "Quarantine",
    .mpc_fullname = "B2L permissive Quarantine stand-in (macOS)",
    .mpc_ops = &b2l_qtn_ops,
};
#endif /* XNU_TARGET_OS_OSX */

/* Invoked by mac_policy_init(), before machine_lockdown and userspace exec.
 * No NOTLATE/UNLOADOK flag: it is a permanent built-in development provider.
 * A real preexisting Sandbox policy wins through mac_policy_register EEXIST. */
void
b2l_sandbox_register(void)
{
    if (!b2l_sandbox_development_enabled() || b2l_sandbox_registered) return;
    int error = mac_policy_register(&b2l_sandbox_conf, &b2l_sandbox_handle, NULL);
    if (!error) {
        b2l_sandbox_registered = true;
        kern_return_t filter_error = b2l_mach_filter_register();
        printf("B2L Sandbox: Mach filter v1 provider %s (%d)\n",
            filter_error ? "not registered" : "registered", filter_error);
    }
    printf("B2L Sandbox: development provider %s (%d)\n",
        error ? "not registered" : "registered", error);
#if XNU_TARGET_OS_OSX
    error = mac_policy_register(&b2l_qtn_conf, &b2l_qtn_handle, NULL);
    printf("B2L Quarantine: stand-in %s (%d)\n", error ? "not registered" : "registered", error);
#endif
}
#endif /* ARM64_BOARD_CONFIG_B2L && CONFIG_MACF */
