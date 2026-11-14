/* SPDX-License-Identifier: BSD-2-Clause
 * Opt-in, stripped-pointer ARM64e development ABI. This does not authenticate
 * pointers, claim hardware PAC, or change kernel pointer/security contracts.
 */
#ifndef B2L_COMPAT_HOST_TEST
#include <arm64/b2l_arm64e_compat.h>
#include <arm64/b2l_early.h>
#include <arm64/proc_reg.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <kern/misc_protos.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
#include <string.h>
#include <mach/machine.h>
#include <mach/arm/thread_status.h>
#include <mach/arm/vm_param.h>
#include <mach/vm_region.h>
#include <pexpert/pexpert.h>
/* Source-public sys/random.h contract, without mixing BSD and Mach types. */
extern void read_frandom(void *, unsigned int);
#include <vm/vm_map_internal.h>
#include <vm/vm_map_xnu.h>
#include <vm/vm_map_lock_internal.h>
#include <vm/vm_object_internal.h>
#include <vm/memory_object_internal.h>
#include <vm/vm_protos_internal.h>
#include <sys/errno.h>
extern void b2l_native_cache_observe(uint64_t,uint32_t);
#endif
#include "b2l_compat.h"
#include "b2l_pacga_qarma5.h"
extern uint64_t b2l_pacga_qarma5_asm(uint64_t, uint64_t, uint64_t, uint64_t);
extern uint64_t b2l_pacga_siphash(uint64_t, uint64_t, const uint64_t[2]);

static bool b2l_compat_requested;
/* Written only at TUNABLES, before any userspace object can be signed. */
static bool b2l_compat_siphash;
static bool b2l_compat_pair;
static bool b2l_compat_fastcheck = true;   /* B1L-0100: boot-arg b2l_pac_fastcheck (b2l_compat_validate_pc_fast) */
static bool b2l_prof_on;   /* B1L-0110: the PAC trap profile (B1L-0101), boot-arg b2l_pacprof=1 */
/* Samples cover successful wrapper work only, not exception entry/return. */
static uint64_t b2l_compat_perf[6];
struct b2l_compat_measurement { bool sample; uint64_t vm_ticks, hash_ticks; };
static uint64_t b2l_compat_telemetry[4];
#ifndef B2L_COMPAT_HOST_TEST
extern int proc_selfpid(void);
#endif
/* B1L-0050: traps by kind -- 0 PAC/AUT register forms, 1 hint forms, 2 RETAA/RETAB, 3 BRAA/BLRAA(Z), 4 LDRAA/LDRAB,
 * 5 LDAPR, 6 PACGA, 7 other -- and 8: of all, those whose PC is in the shared cache (0x180000000-0x280000000 + slide
 * range, taken as 0x180000000-0x300000000) */
static uint64_t b2l_compat_class[9];
/* B1L-0077: one watched thread (sysctl kern.hakios.pac_watch): its traps by kind and the 64 first distinct PCs that
 * trapped, with a count each -- what one Metal draw costs, read by the test that asked */
#define B2L_WATCH_PCS 64
static void *volatile b2l_watch_thread;
static uint64_t b2l_watch_class[9], b2l_watch_pc[B2L_WATCH_PCS], b2l_watch_pc_n[B2L_WATCH_PCS], b2l_watch_lost;
void
b2l_arm64e_watch(void *thread)
{
    b2l_watch_thread = NULL;
    memset(b2l_watch_class, 0, sizeof(b2l_watch_class));
    memset(b2l_watch_pc, 0, sizeof(b2l_watch_pc));
    memset(b2l_watch_pc_n, 0, sizeof(b2l_watch_pc_n));
    b2l_watch_lost = 0;
    b2l_watch_thread = thread;
}
/* 9 kinds, then 64 PCs and 64 counts, then the traps whose PC found no slot: 138 words */
void
b2l_arm64e_watch_read(uint64_t *out)
{
    memcpy(out, b2l_watch_class, sizeof(b2l_watch_class));
    memcpy(out + 9, b2l_watch_pc, sizeof(b2l_watch_pc));
    memcpy(out + 9 + B2L_WATCH_PCS, b2l_watch_pc_n, sizeof(b2l_watch_pc_n));
    out[9 + 2 * B2L_WATCH_PCS] = b2l_watch_lost;
}
#ifndef B2L_COMPAT_HOST_TEST
/*
 * B1L-0101: WHERE THE TRAPS COME FROM. backboardd's render thread spends ~88 s of 90 in the kernel, and the traps are
 * 20 000-80 000 a second -- yet the cache translated on the Mac has almost no PAC left but corecrypto's measured text
 * (5 187 words kept original). Every trap is counted by (PC, LR, process) in a lossy table; every 30 s the 24 most
 * frequent are said (b2l_persistent_log.c) and the table starts again:
 *   B2L PACPROF: <count> <process>[pid] pc=0x.. lr=0x.. insn=0x..
 * The PC and LR are runtime (slid) addresses: the slide is found on the Mac by matching the instructions.
 */
#define B2L_PROF_SLOTS 1024u
struct b2l_prof_entry { uint64_t pc, lr, n; uint32_t insn, pid; };
static struct b2l_prof_entry b2l_prof_tab[B2L_PROF_SLOTS];
static uint64_t b2l_prof_lost;
static void
b2l_prof_note(uint64_t pc, uint64_t lr, uint32_t insn, uint32_t pid)
{
    unsigned h = (unsigned)(((pc >> 2) * 0x9e3779b1u) ^ ((lr >> 2) * 0x85ebca6bu) ^ pid) & (B2L_PROF_SLOTS - 1);
    for (unsigned k = 0; k < 16; k++) {
        struct b2l_prof_entry *e = &b2l_prof_tab[(h + k) & (B2L_PROF_SLOTS - 1)];
        uint64_t cur = __atomic_load_n(&e->pc, __ATOMIC_ACQUIRE);
        if (cur == pc && e->lr == lr && e->pid == pid) {
            __atomic_fetch_add(&e->n, 1, __ATOMIC_RELAXED);
            return;
        }
        if (cur == 0) {
            uint64_t zero = 0;
            if (__atomic_compare_exchange_n(&e->pc, &zero, UINT64_MAX, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
                e->lr = lr; e->insn = insn; e->pid = pid; e->n = 1;
                __atomic_store_n(&e->pc, pc, __ATOMIC_RELEASE);
                return;
            }
        }
    }
    __atomic_fetch_add(&b2l_prof_lost, 1, __ATOMIC_RELAXED);
}
extern void proc_name(int pid, char *buf, int size);
void
b2l_arm64e_prof_report(void)
{
    if (!b2l_prof_on) return;
    struct b2l_prof_entry top[24];
    unsigned used = 0;
    memset(top, 0, sizeof(top));
    for (unsigned i = 0; i < B2L_PROF_SLOTS; i++) {
        struct b2l_prof_entry e = b2l_prof_tab[i];
        if (e.pc == 0 || e.pc == UINT64_MAX) continue;
        used++;
        unsigned at = 24;
        while (at > 0 && top[at - 1].n < e.n) at--;
        if (at >= 24) continue;
        memmove(&top[at + 1], &top[at], (23 - at) * sizeof(top[0]));
        top[at] = e;
    }
    uint64_t lost = __atomic_exchange_n(&b2l_prof_lost, 0, __ATOMIC_RELAXED);
    memset(b2l_prof_tab, 0, sizeof(b2l_prof_tab));
    b2l_early_trace("B2L PACPROF: %u places, %llu not counted (table full)\n", used, lost);
    for (unsigned i = 0; i < 24 && top[i].n; i++) {
        char name[32] = "?";
        proc_name((int)top[i].pid, name, sizeof(name));
        b2l_early_trace("B2L PACPROF: %llu %s[%u] pc=0x%llx lr=0x%llx insn=0x%08x\n", top[i].n, name, top[i].pid,
            top[i].pc, top[i].lr, top[i].insn);
    }
}
#endif

static unsigned
b2l_compat_class_of(uint32_t i)
{
    if ((i & UINT32_C(0xffffc000)) == UINT32_C(0xdac10000) ||
        (i & UINT32_C(0xfffffbe0)) == UINT32_C(0xdac143e0)) return 0;   /* PAC/AUT, and XPACI/XPACD */
    if ((i & UINT32_C(0xfffff01f)) == UINT32_C(0xd503201f)) return 1;
    if (i == UINT32_C(0xd65f0bff) || i == UINT32_C(0xd65f0fff)) return 2;
    /* same masks as the decoder (b2l_compat.c): BRAA/BLRAA, then the Z forms whose Rm field must be 31 */
    if ((i & UINT32_C(0xffdff800)) == UINT32_C(0xd71f0800) || (i & UINT32_C(0xffdff81f)) == UINT32_C(0xd61f081f)) return 3;
    if ((i & UINT32_C(0xff200400)) == UINT32_C(0xf8200400)) return 4;
    if ((i & UINT32_C(0x3ffffc00)) == UINT32_C(0x38bfc000)) return 5;
    if ((i & UINT32_C(0xffe0fc00)) == UINT32_C(0x9ac03000)) return 6;
    return 7;
}
void b2l_arm64e_class_snapshot(uint64_t values[9])
{
    for (unsigned i = 0; i < 9; i++) values[i] = __atomic_load_n(&b2l_compat_class[i], __ATOMIC_RELAXED);
}
void b2l_arm64e_compat_snapshot(uint64_t values[4])
{
    for(unsigned i=0;i<4;i++)values[i]=__atomic_load_n(&b2l_compat_telemetry[i],__ATOMIC_RELAXED);
}

void
b2l_arm64e_perf_snapshot(uint64_t values[6])
{
    for (unsigned i=0;i<6;i++) values[i]=__atomic_load_n(&b2l_compat_perf[i],__ATOMIC_RELAXED);
#ifndef B2L_COMPAT_HOST_TEST
    for (unsigned i=1;i<=3;i++) {
        uint64_t ns=0;absolutetime_to_nanoseconds(values[i],&ns);values[i]=ns;
    }
#endif
}

static void
b2l_compat_init(void)
{
    int requested = 0;
    b2l_compat_requested =
        PE_parse_boot_argn("b2l_arm64e_compat", &requested, sizeof(requested)) && requested == 1;
    int siphash = 0;
    b2l_compat_siphash = b2l_compat_requested &&
        PE_parse_boot_argn("b2l_pacga_siphash", &siphash, sizeof(siphash)) && siphash == 1;
    {   /* B1L-0110 */
        int prof = 0;
        (void)PE_parse_boot_argn("b2l_pacprof", &prof, sizeof(prof));
        b2l_prof_on = prof == 1;
    }
    {   /* B1L-0100 */
        int fast = 1;
        (void)PE_parse_boot_argn("b2l_pac_fastcheck", &fast, sizeof(fast));
        b2l_compat_fastcheck = fast != 0;
    }
    int pair = 0;
    b2l_compat_pair = b2l_compat_requested &&
        PE_parse_boot_argn("b2l_pacga_pair", &pair, sizeof(pair)) && pair == 1;
    if (b2l_compat_requested) {
        /* TUNABLES runs before log_lock initialization. Use only the
         * already mapped, lock-free early framebuffer sink here. */
        const char *message = "B2L ARM64e: development stripped-pointer runtime enabled; hardware PAC unchanged\n";
        while (*message) b2l_early_putc(*message++);
        /* The decoder computes PACGA itself (b2l_compat.c, ABI v2); b2l_pacga_siphash selects nothing any more. */
        message = "B2L PACGA: ABI v2 (EOR Xn, Xm ROR #32), unkeyed; QARMA5/SipHash not used\n";
        while (*message) b2l_early_putc(*message++);
        if (b2l_compat_pair) {
            message="B2L PACGA: bounded adjacent pair enabled; execute checks retained\n";
            while (*message) b2l_early_putc(*message++);
        }
    }
}
STARTUP(TUNABLES, STARTUP_RANK_MIDDLE, b2l_compat_init);

bool
b2l_arm64e_compat_enabled(void)
{
    return b2l_compat_requested;
}

const char *
b2l_arm64e_pacga_name(void)
{
    if (!b2l_compat_requested) return "disabled";
    return "abi-v2";   /* what the decoder computes, whatever b2l_pacga_siphash says */
}

LCK_GRP_DECLARE(b2l_compat_lck_grp, "b2l_arm64e_compat");
LCK_MTX_DECLARE(b2l_compat_key_lock, &b2l_compat_lck_grp);
static uint64_t b2l_compat_key[2];
static bool b2l_compat_key_ready;

/* No top-byte/PAC guessing. Every access stays in the current EL0 address
 * space and remains faultable through copyin. End is exclusive. */
static bool
b2l_user_range(uint64_t address, unsigned width)
{
    return width && address && address < MACH_VM_MAX_ADDRESS &&
           width <= MACH_VM_MAX_ADDRESS - address;
}

static int
b2l_compat_read(uint64_t address, unsigned width, uint64_t *out, void *opaque __unused)
{
    uint64_t value = 0;
    if (!out || (width != 1 && width != 2 && width != 4 && width != 8) ||
        !b2l_user_range(address, width) || copyin(address, &value, width)) return -1;
    *out = value; /* Both kernel and target are little endian. */
    return 0;
}

static int
b2l_compat_read_acquire(uint64_t address, unsigned width, uint64_t *out, void *opaque)
{
    /* Fault-recoverable scalar atomics, followed by a stronger acquire
     * barrier. Byte/halfword use their containing aligned user word; it cannot
     * cross a page and remains inside the same process mapping. */
    if (!out || (width != 1 && width != 2 && width != 4 && width != 8) ||
        !b2l_user_range(address, width) || (address & (width - 1u))) return -1;
    int error;
    if (width == 8) {
        error = copyin_atomic64(address, out);
    } else {
        uint32_t word = 0;
        error = copyin_atomic32(address & ~UINT64_C(3), &word);
        if (!error) *out = (word >> ((address & 3u) * 8u)) &
                          (width == 4 ? UINT32_MAX : ((1u << (width * 8u)) - 1u));
    }
    if (!error) {
#ifndef B2L_COMPAT_HOST_TEST
        __asm__ volatile("dmb ish" ::: "memory");
#else
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
#endif
    }
    return error;
}

static int
b2l_compat_validate_pc(uint64_t address, void *opaque)
{
    uint32_t instruction;
    static unsigned check_samples;
    bool trace = check_samples < 2;
    if (trace) { ++check_samples; b2l_early_trace("B2L COMPAT: execute-map check begin pc=0x%llx\n", address); }
    if ((address & 3u) || !b2l_user_range(address, sizeof(instruction))) return -1;
    /* Inspect only the exact instruction range under shared entry locks.
     * Constant/transparent submaps must resolve to the executable leaf, with
     * bounds translated/clamped back into the caller's parent address space.
     * The region-info API also gathers object/share/refcount metadata, taking
     * exclusive VM object locks even for SHORT_INFO. None of that metadata is
     * needed for this permission check. Never cache an unlocked permission. */
    struct b2l_compat_measurement *measurement=opaque;
    uint64_t began=measurement && measurement->sample ? mach_absolute_time() : 0;
    VM_MAP_LOCK_CTX_DECLARE(ctx);
    vm_map_t map=current_map();
    kern_return_t kr=vm_map_range_sh_lock(ctx,&map,address,address+sizeof(instruction),
        VMRL_SH_STREAM_NO_HOLES | VMRL_SH_DESCEND_INTO_CONSTANT);
    bool executable=false;
    if (kr==KERN_SUCCESS) {
        vm_map_entry_t entry=vm_map_range_stream_next_with_error(ctx,&kr);
        if (kr==KERN_SUCCESS && entry && !entry->is_sub_map &&
            (entry->protection & VM_PROT_EXECUTE)) {
            vm_map_address_t start=0,end=0;
            vm_map_lock_ctx_bounds_in_parent(ctx,&start,&end,NULL);
            executable=start<=address && end>=address+sizeof(instruction);
        }
        vm_map_range_sh_unlock(ctx,&map);
    }
    if (measurement && measurement->sample) measurement->vm_ticks += mach_absolute_time()-began;
    if (!executable) return -1;
    /* Release all map locks BEFORE faultable instruction copyin. */
    if (trace) b2l_early_trace("B2L COMPAT: execute-map check passed; copyin begin\n");
    int error = copyin_atomic32(address, &instruction);
    if (trace) b2l_early_trace("B2L COMPAT: execute-PC copyin result=%d\n", error);
    return error ? -1 : 0;
}

/*
 * B1L-0100: the cheap check. The emulator only ever sets a user PC: whatever lies there is then fetched by the
 * processor at EL0, which enforces execute permission itself (a non-executable or unmapped target is an instruction
 * abort of that program, as it would be on a phone with PAC). So alignment and the user range are what keep the kernel
 * safe; the map walk (vm_map_range_sh_lock, ~3.5 us of the ~11 us each trap cost at B1L-0098) and the copyin only
 * restated what the hardware enforces. Two of them a trap, 20 000 to 80 000 traps a second in backboardd alone.
 * Boot-arg b2l_pac_fastcheck=0: the full check again.
 */
static int
b2l_compat_validate_pc_fast(uint64_t address, void *opaque)
{
    (void)opaque;
    return ((address & 3u) || !b2l_user_range(address, sizeof(uint32_t))) ? -1 : 0;
}

static int
b2l_compat_pacga(uint64_t a, uint64_t b, uint64_t *out, void *opaque)
{
    if (!out || !b2l_compat_requested) return -1;
    struct b2l_compat_measurement *measurement=opaque;
    uint64_t began=measurement && measurement->sample ? mach_absolute_time() : 0;
    /* First invocation is an EL0 trap after BSD startup and PRNG registration.
     * One key and one algorithm cover every task and CPU for the entire boot.
     * Release publishes the completed key; acquire readers never need a mutex.
     * The key is never replaced, persisted or printed. */
    if (!__atomic_load_n(&b2l_compat_key_ready, __ATOMIC_ACQUIRE)) {
        lck_mtx_lock(&b2l_compat_key_lock);
        if (!__atomic_load_n(&b2l_compat_key_ready, __ATOMIC_RELAXED)) {
            read_frandom(b2l_compat_key, sizeof(b2l_compat_key));
            __atomic_store_n(&b2l_compat_key_ready, true, __ATOMIC_RELEASE);
        }
        lck_mtx_unlock(&b2l_compat_key_lock);
    }
    if (b2l_compat_siphash) {
        /* BSD owns the SipHash context; do not mix its types into Mach VM.
         * This experimental result ABI does not reproduce QARMA outputs. */
        *out = b2l_pacga_siphash(a, b, b2l_compat_key);
    } else {
        *out = b2l_pacga_qarma5_asm(a, b,
            b2l_compat_key[0], b2l_compat_key[1]);
    }
    if (measurement && measurement->sample) measurement->hash_ticks += mach_absolute_time()-began;
    return 0;
}

/* FJCVTZS source: the user SIMD/FP registers, saved in the thread's PCB at exception entry from EL0 and restored on
 * return (pcb.c: machine.uNeon = &contextData->ns). Only the low 64 bits (Dn) are read. */
static int
b2l_compat_read_d(unsigned n, uint64_t *out, void *opaque __unused)
{
    if (n > 31) return -1;
#ifdef B2L_COMPAT_HOST_TEST
    *out = b2l_host_fp[n];
#else
    arm_neon_saved_state_t *ns = current_thread()->machine.uNeon;
    if (ns == NULL || !is_neon_saved_state64(ns)) return -1;
    *out = (uint64_t)neon_state64(ns)->v.q[n];
#endif
    return 0;
}

static bool
b2l_compat_is_pacga(uint32_t instruction)
{
    return (instruction & UINT32_C(0xffe0fc00)) == UINT32_C(0x9ac03000);
}

bool
b2l_arm64e_compat_emulate(arm_saved_state_t *state, uint32_t instruction)
{
    static unsigned wrapper_samples;
    bool trace = wrapper_samples < 2;
    if (trace) { ++wrapper_samples; b2l_early_trace("B2L COMPAT: wrapper entered insn=0x%x\n", instruction); }
    if (!b2l_compat_requested || !state || !is_saved_state64(state) ||
        !PSR64_IS_USER64(get_saved_state_cpsr(state)) ||
        !b2l_arm64e_current_task()) return false;
    if (trace) b2l_early_trace("B2L COMPAT: process and EL0 gates passed\n");
    uint64_t ticket=__atomic_fetch_add(&b2l_compat_telemetry[0],1,__ATOMIC_RELAXED);
    __atomic_fetch_add(&b2l_compat_class[b2l_compat_class_of(instruction)],1,__ATOMIC_RELAXED);
    {
        uint64_t trap_pc = get_saved_state_pc(state);
        if (trap_pc >= UINT64_C(0x180000000) && trap_pc < UINT64_C(0x300000000))
            __atomic_fetch_add(&b2l_compat_class[8],1,__ATOMIC_RELAXED);
#ifndef B2L_COMPAT_HOST_TEST
        if (b2l_prof_on) {   /* B1L-0110: boot-arg b2l_pacprof=1 */
            b2l_prof_note(trap_pc, get_saved_state_lr(state), instruction, (uint32_t)proc_selfpid());   /* B1L-0101 */
        }
        if (b2l_watch_thread != NULL && (void *)current_thread() == b2l_watch_thread) {   /* B1L-0077 */
            b2l_watch_class[b2l_compat_class_of(instruction)]++;
            if (trap_pc >= UINT64_C(0x180000000) && trap_pc < UINT64_C(0x300000000)) b2l_watch_class[8]++;
            unsigned k;
            for (k = 0; k < B2L_WATCH_PCS && b2l_watch_pc[k] != 0 && b2l_watch_pc[k] != trap_pc; k++) {}
            if (k < B2L_WATCH_PCS) { b2l_watch_pc[k] = trap_pc; b2l_watch_pc_n[k]++; } else b2l_watch_lost++;
        }
#endif
    }
    struct b2l_compat_measurement measurement={.sample=(ticket & 1023u)==0};
    uint64_t began=measurement.sample ? mach_absolute_time() : 0;
#ifndef B2L_COMPAT_HOST_TEST
    __atomic_store_n(&b2l_compat_telemetry[2],(uint64_t)proc_selfpid(),__ATOMIC_RELAXED);
#endif
    __atomic_store_n(&b2l_compat_telemetry[3],get_saved_state_pc(state),__ATOMIC_RELAXED);
    struct b2l_compat_ctx context = {0};
    for (unsigned i = 0; i < 29; ++i) context.x[i] = get_saved_state_reg(state, i);
    context.x[29] = get_saved_state_fp(state);
    context.x[30] = get_saved_state_lr(state);
    context.sp = get_saved_state_sp(state);
    context.pc = get_saved_state_pc(state);
    context.cpsr = get_saved_state_cpsr(state);
    if (!b2l_compat_fastcheck && b2l_compat_validate_pc(context.pc, &measurement)) return false;
    if (b2l_compat_fastcheck && b2l_compat_validate_pc_fast(context.pc, NULL)) return false;   /* B1L-0100 */
    const struct b2l_compat_ops operations = {
        .mode = B2L_COMPAT_MODE_STRIPPED,
        .read = b2l_compat_read, .read_acquire = b2l_compat_read_acquire,
        .validate_pc = b2l_compat_fastcheck ? b2l_compat_validate_pc_fast : b2l_compat_validate_pc,
        .pacga = b2l_compat_pacga,
        .opaque = &measurement,
        .read_d = b2l_compat_read_d
    };
    if (trace) b2l_early_trace("B2L COMPAT: decoder begin\n");
    enum b2l_compat_result result = b2l_compat_emulate(instruction, &context, &operations);
    if (trace) b2l_early_trace("B2L COMPAT: decoder result=%u\n", result);
    if (result != B2L_COMPAT_OK) {
        b2l_early_trace("B2L COMPAT: rejected result=%u pc=0x%llx x8=0x%llx x16=0x%llx lr=0x%llx\n",
            result, context.pc, context.x[8], context.x[16], context.x[30]);
        return false;
    }
    if (b2l_compat_pair && !(context.cpsr & PSR64_SS) &&
        current_thread()->machine.DebugData == NULL && b2l_compat_is_pacga(instruction)) {
        /* The first decoder has already validated its next PC as executable.
         * Fetch only one following instruction through recoverable EL0 copyin.
         * Reuse the actual decoder for all operand/ZR/SP and next-PC checks.
         * Failure to consume the second instruction commits ONLY the first;
         * the next EL0 instruction then executes/traps normally. No loop,
         * branch, data operation or speculative cache entry is consumed.
         * Debug contexts and software single-step retain one-instruction traps. */
        uint32_t following=0;
        if (copyin_atomic32(context.pc,&following)) {
            __atomic_fetch_add(&b2l_compat_perf[5],1,__ATOMIC_RELAXED);
        } else if (b2l_compat_is_pacga(following)) {
            struct b2l_compat_ctx candidate=context;
            if (b2l_compat_emulate(following,&candidate,&operations)==B2L_COMPAT_OK) {
                context=candidate;
                __atomic_fetch_add(&b2l_compat_perf[4],1,__ATOMIC_RELAXED);
            } else {
                __atomic_fetch_add(&b2l_compat_perf[5],1,__ATOMIC_RELAXED);
            }
        }
    }
#ifndef B2L_COMPAT_HOST_TEST
    /* Enqueue only after successful emulation, using the original PC. */
    b2l_native_cache_observe(get_saved_state_pc(state),instruction);
#endif
    __atomic_fetch_add(&b2l_compat_telemetry[1],1,__ATOMIC_RELAXED);
    for (unsigned i = 0; i < 29; ++i) set_user_saved_state_reg(state, i, context.x[i]);
    set_saved_state_fp(state, context.x[29]);
    set_user_saved_state_lr(state, context.x[30]);
    set_saved_state_sp(state, context.sp);
    set_user_saved_state_pc(state, context.pc);
    {   /* only FJCVTZS changes NZCV; mode, masks and SS stay as the processor left them */
        uint32_t old = get_saved_state_cpsr(state), nzcv = context.cpsr & UINT32_C(0xf0000000);
        if ((old & UINT32_C(0xf0000000)) != nzcv) mask_user_saved_state_cpsr(state, nzcv, UINT32_C(0xf0000000) & ~nzcv);
    }
    if (measurement.sample) {
        __atomic_fetch_add(&b2l_compat_perf[0],1,__ATOMIC_RELAXED);
        __atomic_fetch_add(&b2l_compat_perf[1],mach_absolute_time()-began,__ATOMIC_RELAXED);
        __atomic_fetch_add(&b2l_compat_perf[2],measurement.vm_ticks,__ATOMIC_RELAXED);
        __atomic_fetch_add(&b2l_compat_perf[3],measurement.hash_ticks,__ATOMIC_RELAXED);
    }
    /* Decoder preserves CPSR except NZCV after FJCVTZS; mode/masks are never modified. */
    return true;
}

#ifndef B2L_COMPAT_HOST_TEST

#if defined(B2L)
/* Read-only address->file resolution for the background cache learner.
 * Parent-address translation handles transparent and constant submaps; shadow
 * and backing-pager offsets are accumulated exactly as code-signing mapping.
 * The caller owns a map reference. No VFS I/O occurs while a VM lock is held.
 */
extern int vnode_getwithvid(struct vnode *,uint32_t);
extern uint32_t vnode_vid(struct vnode *);
int
b2l_cache_resolve(vm_map_t source,uint64_t address,struct vnode **out,uint64_t *file_offset)
{
 VM_MAP_LOCK_CTX_DECLARE(ctx);
 vm_map_t map=source;vm_map_entry_t entry;vm_object_t object,next;
 uint64_t offset;struct vnode *vp=NULL;uint32_t vid=0;int error=EINVAL;
 *out=NULL;*file_offset=0;
 if((address&3)||address>UINT64_MAX-4)return EINVAL;
 if(vm_map_range_sh_lock(ctx,&map,address,address+4,
    VMRL_SH_STREAM_NO_HOLES|VMRL_SH_DESCEND_INTO_CONSTANT)!=KERN_SUCCESS)return EFAULT;
 entry=vm_map_range_stream_next(ctx);
 if(!entry||entry->is_sub_map||!(entry->protection&VM_PROT_EXECUTE)||VME_OBJECT(entry)==VM_OBJECT_NULL)goto unlock;
 offset=vm_map_lock_ctx_offset_for_parent_address(ctx,address);
 object=VME_OBJECT(entry);vm_object_lock_shared(object);
 for(unsigned depth=0;depth<128;depth++){
  if(object->shadow!=VM_OBJECT_NULL){
   if(offset>UINT64_MAX-object->vo_shadow_offset)break;
   offset+=object->vo_shadow_offset;next=object->shadow;
   vm_object_lock_shared(next);vm_object_unlock(object);object=next;continue;
  }
  if(object->internal||!object->pager_ready||object->terminating||!object->alive||object->pager==MEMORY_OBJECT_NULL||offset>UINT64_MAX-object->paging_offset)break;
  offset+=object->paging_offset;
  vm_object_offset_t backing_offset;
  if(memory_object_backing_object(object->pager,offset,&next,&backing_offset)){
   if(next==VM_OBJECT_NULL||next==object)break;
   vm_object_lock_shared(next);vm_object_unlock(object);object=next;offset=backing_offset;continue;
  }
  vp=vnode_pager_lookup_vnode(object->pager);
  if(vp){vid=vnode_vid(vp);error=0;}
  break;
 }
 vm_object_unlock(object);
 unlock:vm_map_range_sh_unlock(ctx,&map);
 if(error||!vp)return EINVAL;
 if(vnode_getwithvid(vp,vid))return EAGAIN;
 *out=vp;*file_offset=offset;return 0;
}
#endif

#endif
