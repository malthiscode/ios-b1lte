/* B1L-0429: guacamole macos27/0012 (user SIMD emulation: SHA3, SHA512, FHM, FRINTTS, ...), macOS only.
 * Called after b2l_arm64e_compat_emulate() in handle_uncategorized(); the S10 (Exynos 9820) is ARMv8.2 too. */
#if defined(ARM64_BOARD_CONFIG_B2L) && XNU_TARGET_OS_OSX
/*
 * SWEET: the iOS 26 userland is built for apple-a13 and newer (ARMv8.4+), the Cortex-A76/A55 of SM8150 are
 * ARMv8.2 (+LRCPC, DotProd). Emulate the user instructions they lack that the compiler emits freely:
 *   FEAT_LRCPC2  STLUR/LDAPUR/LDAPURS* (thousands of sites in the shared cache: acquire/release atomics)
 *   FEAT_FlagM   CFINV, RMIF, SETF8/SETF16; FEAT_FlagM2 AXFLAG/XAFLAG
 *   FEAT_SB      SB (speculation barrier: DSB+ISB is stronger)
 *   FEAT_DIT     MSR DIT, #imm / MSR DIT, Xt (ignored), MRS Xt, DIT (reads 0)
 * Trapping costs a few microseconds per execution, fine for bring-up. Everything else that is undefined is
 * logged (first 64) with the process, pc and instruction word, then raised as before (SIGILL).
 */
#include <arm/atomic.h>
#include <kern/clock.h>
#include <kern/misc_protos.h>
static unsigned b2lg_emul_logged, b2lg_undef_logged;
extern void proc_selfname(char *buf, int size);  /* bsd/kern/proc_info / kern_proc.c */

static inline uint64_t
b2lg_xreg(arm_saved_state_t *state, unsigned r, bool sp_for_31)
{
	if (r == 31) {
		return sp_for_31 ? saved_state64(state)->sp : 0;
	}
	return saved_state64(state)->x[r];
}

static inline void
b2lg_set_xreg(arm_saved_state_t *state, unsigned r, uint64_t v)
{
	if (r != 31) {
		saved_state64(state)->x[r] = v;
	}
}

/*
 * 2026-11-17: user memory for the LRCPC2 emulation is accessed single-copy atomically. copyin()/copyout() of fewer
 * than 16 bytes copy BYTE BY BYTE (BCOPY_IMPL), so an emulated STLUR of a pointer was visible to the other cores
 * half written, and an emulated LDAPUR could read one half old, one half new: with 8 cores that tears the
 * acquire/release atomics libdispatch and others use (suspected in locationd's spin in _dispatch_wait_for_enqueuer
 * and its SIGBUS on a CFString where a voucher belongs). Aligned 4/8-byte accesses use copy{in,out}_atomic{32,64};
 * an aligned 2-byte load reads its containing aligned word atomically. Unaligned accesses (not atomic in hardware
 * either) and 2-byte stores (no user-memory compare-and-swap here) keep the byte copy.
 */
static int
b2lg_user_load(user_addr_t addr, unsigned bytes, uint64_t *v)
{
	*v = 0;
	if (bytes == 8 && !(addr & 7)) {
		return copyin_atomic64(addr, v);
	}
	if (bytes == 4 && !(addr & 3)) {
		uint32_t w;
		int err = copyin_atomic32(addr, &w);
		if (!err) {
			*v = w;
		}
		return err;
	}
	if (bytes == 2 && !(addr & 1)) {
		uint32_t w;
		int err = copyin_atomic32(addr & ~(user_addr_t)3, &w);
		if (!err) {
			*v = (w >> (8 * (addr & 3))) & 0xffff;
		}
		return err;
	}
	return copyin(addr, v, bytes);  /* little-endian: the low bytes of *v */
}

static int
b2lg_user_store(user_addr_t addr, unsigned bytes, uint64_t v)
{
	if (bytes == 8 && !(addr & 7)) {
		return copyout_atomic64(v, addr);
	}
	if (bytes == 4 && !(addr & 3)) {
		return copyout_atomic32((uint32_t)v, addr);
	}
	return copyout(&v, addr, bytes);
}

/*
 * How often user code traps here: every LRCPC2 site in the shared cache (acquire/release atomics with an offset)
 * costs an exception. One line at most every 10 s: the count since the last line, LRCPC2 loads and stores apart.
 */
static uint64_t b2lg_emul_total, b2lg_emul_ld, b2lg_emul_st, b2lg_emul_last;
enum {
	B2LG_EMUL_EOR3 = 3, B2LG_EMUL_BCAX, B2LG_EMUL_RAX1, B2LG_EMUL_XAR,
	B2LG_EMUL_SHA512H, B2LG_EMUL_SHA512H2, B2LG_EMUL_SHA512SU0, B2LG_EMUL_SHA512SU1,
	B2LG_EMUL_FMLAL, B2LG_EMUL_FMLAL2, B2LG_EMUL_FMLSL, B2LG_EMUL_FMLSL2,
	B2LG_EMUL_FRINT32Z, B2LG_EMUL_FRINT32X,
	B2LG_EMUL_FRINT64Z, B2LG_EMUL_FRINT64X, B2LG_EMUL_KIND_MAX
};
static uint64_t b2lg_emul_kinds[B2LG_EMUL_KIND_MAX];

static void
b2lg_emul_count(int kind)      /* 0 other, 1 LDAPUR, 2 STLUR */
{
	os_atomic_inc(&b2lg_emul_total, relaxed);
	if (kind == 1) {
		os_atomic_inc(&b2lg_emul_ld, relaxed);
	} else if (kind == 2) {
		os_atomic_inc(&b2lg_emul_st, relaxed);
	} else if (kind > 2 && kind < B2LG_EMUL_KIND_MAX) {
		os_atomic_inc(&b2lg_emul_kinds[kind], relaxed);
	}
	uint64_t now = mach_absolute_time(), last = os_atomic_load(&b2lg_emul_last, relaxed), ns;
	absolutetime_to_nanoseconds(now - last, &ns);
	if (ns < 10ull * NSEC_PER_SEC || !os_atomic_cmpxchg(&b2lg_emul_last, last, now, relaxed)) {
		return;
	}
	uint64_t total = os_atomic_xchg(&b2lg_emul_total, 0, relaxed);
	uint64_t ld = os_atomic_xchg(&b2lg_emul_ld, 0, relaxed), st = os_atomic_xchg(&b2lg_emul_st, 0, relaxed);
	uint64_t k[B2LG_EMUL_KIND_MAX];
	for (unsigned i = 3; i < B2LG_EMUL_KIND_MAX; i++) {
		k[i] = os_atomic_xchg(&b2lg_emul_kinds[i], 0, relaxed);
	}
	if (last == 0) {
		return;                 /* first call: just starts the clock */
	}
	char name[32];
	proc_selfname(name, sizeof(name));
	printf("B2L SIMD: %llu emulated in %llu ms (%llu/s): LDAPUR %llu, STLUR %llu, other %llu; EOR3 %llu BCAX %llu RAX1 %llu XAR %llu SHA512H %llu H2 %llu SU0 %llu SU1 %llu FMLAL %llu FMLAL2 %llu FMLSL %llu FMLSL2 %llu FRINT32Z %llu 32X %llu 64Z %llu 64X %llu; now in %s\n",
	    total, ns / NSEC_PER_MSEC, total * NSEC_PER_SEC / (ns ? ns : 1), ld, st, total - ld - st,
	    k[B2LG_EMUL_EOR3], k[B2LG_EMUL_BCAX], k[B2LG_EMUL_RAX1], k[B2LG_EMUL_XAR],
	    k[B2LG_EMUL_SHA512H], k[B2LG_EMUL_SHA512H2], k[B2LG_EMUL_SHA512SU0], k[B2LG_EMUL_SHA512SU1],
	    k[B2LG_EMUL_FMLAL], k[B2LG_EMUL_FMLAL2], k[B2LG_EMUL_FMLSL], k[B2LG_EMUL_FMLSL2],
	    k[B2LG_EMUL_FRINT32Z], k[B2LG_EMUL_FRINT32X],
	    k[B2LG_EMUL_FRINT64Z], k[B2LG_EMUL_FRINT64X], name);
}

static void
b2lg_emul_note(const char *what, arm_saved_state_t *state, uint32_t instr)
{
	if (b2lg_emul_logged < 32) {
		b2lg_emul_logged++;
		char name[32];
		proc_selfname(name, sizeof(name));
		printf("B2L SIMD: %s in %s pc 0x%llx instr 0x%08x\n", what, name,
		    (uint64_t)saved_state64(state)->pc, instr);
	}
}

#define B2LG_PSR_N (1u << 31)
#define B2LG_PSR_Z (1u << 30)
#define B2LG_PSR_C (1u << 29)
#define B2LG_PSR_V (1u << 28)

static inline uint64_t
b2lg_ror64(uint64_t x, unsigned n)
{
	return (x >> n) | (x << (64 - n));
}

static inline uint64_t
b2lg_sha512_big0(uint64_t x)
{
	return b2lg_ror64(x, 28) ^ b2lg_ror64(x, 34) ^ b2lg_ror64(x, 39);
}

static inline uint64_t
b2lg_sha512_big1(uint64_t x)
{
	return b2lg_ror64(x, 14) ^ b2lg_ror64(x, 18) ^ b2lg_ror64(x, 41);
}

static inline uint64_t
b2lg_sha512_small0(uint64_t x)
{
	return b2lg_ror64(x, 1) ^ b2lg_ror64(x, 8) ^ (x >> 7);
}

static inline uint64_t
b2lg_sha512_small1(uint64_t x)
{
	return b2lg_ror64(x, 19) ^ b2lg_ror64(x, 61) ^ (x >> 6);
}

/* Integer-only implementation of FRINT{32,64}{Z,X}; keep this trap path general-register-only. */
static uint64_t
b2lg_frintn(uint64_t bits, bool is_double, unsigned intsize, unsigned rounding, uint32_t *fpsr)
{
	unsigned fracbits = is_double ? 52 : 23;
	unsigned expbits = is_double ? 11 : 8;
	int bias = is_double ? 1023 : 127;
	uint64_t fracmask = (1ull << fracbits) - 1;
	uint64_t expmask = (1ull << expbits) - 1;
	bool sign = (bits >> (fracbits + expbits)) != 0;
	uint64_t exp = (bits >> fracbits) & expmask;
	uint64_t frac = bits & fracmask;
	uint64_t q = 0, rem = 0;
	unsigned shift = 0;
	bool inexact = false;
	if (exp == expmask) {
		*fpsr |= 1u;            /* IOC: NaN or infinity */
		goto minint;
	}
	if (exp == 0 && frac == 0) {
		return bits;            /* preserve signed zero */
	}
	int e = (exp ? (int)exp - bias : 1 - bias);
	uint64_t sig = (exp ? (1ull << fracbits) : 0) | frac;
	if (e < 0) {
		q = 0;
		rem = sig;
		shift = (unsigned)(fracbits - e);
	} else if ((unsigned)e >= fracbits) {
		if ((unsigned)e >= intsize) {
			goto minint;
		}
		if ((unsigned)e == intsize - 1 && (!sign || frac != 0)) {
			goto minint;
		}
		q = sig << ((unsigned)e - fracbits);
	} else {
		shift = fracbits - (unsigned)e;
		q = sig >> shift;
		rem = sig & ((1ull << shift) - 1);
	}
	inexact = rem != 0;
	if (inexact) {
		bool increment = false;
		if (rounding == 1) {           /* +infinity */
			increment = !sign;
		} else if (rounding == 2) {    /* -infinity */
			increment = sign;
		} else if (rounding == 0 && shift != 0 && shift < 64) { /* nearest, ties to even */
			uint64_t half = 1ull << (shift - 1);
			increment = rem > half || (rem == half && (q & 1));
		}
		if (increment) {
			q++;
		}
	}
	if (q > (sign ? (1ull << (intsize - 1)) : ((1ull << (intsize - 1)) - 1))) {
		goto minint;
	}
	if (inexact) {
		*fpsr |= 1u << 4;      /* IXC */
	}
	{
		uint64_t mag = q;
		uint64_t minint = sign ? (uint64_t)(0 - mag) : mag;
		if (mag == 0) {
			return sign ? (1ull << (fracbits + expbits)) : 0;
		}
		unsigned top = 63u - (unsigned)__builtin_clzll(mag);
		uint64_t encoded_sig;
		if (top <= fracbits) {
			encoded_sig = mag << (fracbits - top);
		} else {
			unsigned drop = top - fracbits;
			encoded_sig = mag >> drop;
		}
		uint64_t encoded_exp = (uint64_t)(top + bias) << fracbits;
		return (sign ? (1ull << (fracbits + expbits)) : 0) | encoded_exp | (encoded_sig & fracmask);
	}
minint:
	*fpsr |= 1u;
	if (intsize == 32) {
		return is_double ? 0xc1e0000000000000ull : 0xcf000000u; /* -2^31 */
	}
	return is_double ? 0xc3e0000000000000ull : 0xdf000000u; /* -2^63 */
}

/* FHM is absent on SM8150, but the scalar half->single conversion and single FMA are baseline ARMv8 FP ops. */
static inline uint32_t
b2lg_fma_half(uint16_t a, uint16_t b, uint32_t acc, bool subtract, uint32_t fpcr, uint32_t *fpsr)
{
	uint32_t result = acc;
	uint64_t status = 0, host_fpcr = 0, host_fpsr = 0;
	__asm__ volatile("mrs %0, FPCR\n\tmrs %1, FPSR" : "=r"(host_fpcr), "=r"(host_fpsr));
	__asm__ volatile("msr FPCR, %0\n\tmsr FPSR, %1" :: "r"((uint64_t)fpcr), "r"((uint64_t)*fpsr) : "memory");
	if (subtract) {
		__asm__ volatile(
		    "fmov s0, %w2\n\tfcvt s0, h0\n\tfmov s1, %w3\n\tfcvt s1, h1\n\t"
		    "fmov s2, %w0\n\tfmsub s2, s0, s1, s2\n\tfmov %w0, s2\n\tmrs %1, FPSR"
		    : "+r"(result), "=r"(status) : "r"((uint32_t)a), "r"((uint32_t)b)
		    : "v0", "v1", "v2", "memory");
	} else {
		__asm__ volatile(
		    "fmov s0, %w2\n\tfcvt s0, h0\n\tfmov s1, %w3\n\tfcvt s1, h1\n\t"
		    "fmov s2, %w0\n\tfmadd s2, s0, s1, s2\n\tfmov %w0, s2\n\tmrs %1, FPSR"
		    : "+r"(result), "=r"(status) : "r"((uint32_t)a), "r"((uint32_t)b)
		    : "v0", "v1", "v2", "memory");
	}
	__asm__ volatile("msr FPCR, %0\n\tmsr FPSR, %1" :: "r"(host_fpcr), "r"(host_fpsr) : "memory");
	*fpsr = (uint32_t)status;
	return result;
}

static bool
b2lg_emulate_user(arm_saved_state_t *state, arm_neon_saved_state_t *neon, uint32_t instr)
{
	uint32_t cpsr = saved_state64(state)->cpsr;
	arm_neon_saved_state64_t *vstate = (neon != NULL && is_neon_saved_state64(neon)) ? neon_state64(neon) : NULL;
	int emul_kind = 0;

	/* FEAT_SHA3: 128-bit logical operations. The exception context's NEON image is restored by locore on EL0 return. */
	if (vstate != NULL && (instr & 0xffc08000) == 0xce000000) {
		unsigned rd = instr & 31, rn = (instr >> 5) & 31, ra = (instr >> 10) & 31, rm = (instr >> 16) & 31;
		uint64_t *d = (uint64_t *)&vstate->v.q[rd];
		const uint64_t *n = (const uint64_t *)&vstate->v.q[rn];
		const uint64_t *a = (const uint64_t *)&vstate->v.q[ra];
		const uint64_t *m = (const uint64_t *)&vstate->v.q[rm];
		uint64_t lo, hi;
		if (instr & (1u << 21)) { /* BCAX: Vn XOR (Vm AND NOT(Va)). */
			lo = n[0] ^ (m[0] & ~a[0]);
			hi = n[1] ^ (m[1] & ~a[1]);
			b2lg_emul_note("BCAX", state, instr);
			emul_kind = B2LG_EMUL_BCAX;
		} else {
			lo = n[0] ^ m[0] ^ a[0];
			hi = n[1] ^ m[1] ^ a[1];
			b2lg_emul_note("EOR3", state, instr);
			emul_kind = B2LG_EMUL_EOR3;
		}
		d[0] = lo; d[1] = hi;
		goto done;
	}
	if (vstate != NULL && (instr & 0xffe00000) == 0xce800000) { /* XAR */
		unsigned rd = instr & 31, rn = (instr >> 5) & 31, rot = (instr >> 10) & 63, rm = (instr >> 16) & 31;
		uint64_t *d = (uint64_t *)&vstate->v.q[rd];
		const uint64_t *n = (const uint64_t *)&vstate->v.q[rn];
		const uint64_t *m = (const uint64_t *)&vstate->v.q[rm];
		d[0] = rot ? b2lg_ror64(n[0] ^ m[0], rot) : (n[0] ^ m[0]);
		d[1] = rot ? b2lg_ror64(n[1] ^ m[1], rot) : (n[1] ^ m[1]);
		b2lg_emul_note("XAR", state, instr);
		emul_kind = B2LG_EMUL_XAR;
		goto done;
	}
	if (vstate != NULL && (instr & 0xffe0f000) == 0xce608000) { /* SHA512H/H2/SU1; SHA3 RAX1 */
		unsigned rd = instr & 31, rn = (instr >> 5) & 31, op = (instr >> 10) & 3, rm = (instr >> 16) & 31;
		uint64_t *d = (uint64_t *)&vstate->v.q[rd];
		const uint64_t *n = (const uint64_t *)&vstate->v.q[rn];
		const uint64_t *m = (const uint64_t *)&vstate->v.q[rm];
		uint64_t d0 = d[0], d1 = d[1];
		switch (op) {
		case 0: /* SHA512H */
			d1 += b2lg_sha512_big1(m[1]) + ((m[1] & n[0]) ^ (~m[1] & n[1]));
			d0 += b2lg_sha512_big1(d1 + m[0]) + (((d1 + m[0]) & m[1]) ^ (~(d1 + m[0]) & n[0]));
			b2lg_emul_note("SHA512H", state, instr); emul_kind = B2LG_EMUL_SHA512H; break;
		case 1: /* SHA512H2 */
			d1 += b2lg_sha512_big0(m[0]) + ((n[0] & m[1]) | ((n[0] | m[1]) & m[0]));
			d0 += b2lg_sha512_big0(d1) + ((d1 & m[0]) | ((d1 | m[0]) & m[1]));
			b2lg_emul_note("SHA512H2", state, instr); emul_kind = B2LG_EMUL_SHA512H2; break;
		case 2: /* SHA512SU1 */
			d0 += b2lg_sha512_small1(n[0]) + m[0];
			d1 += b2lg_sha512_small1(n[1]) + m[1];
			b2lg_emul_note("SHA512SU1", state, instr); emul_kind = B2LG_EMUL_SHA512SU1; break;
		case 3: /* RAX1 */
			d0 = n[0] + b2lg_ror64(m[0], 1);
			d1 = n[1] + b2lg_ror64(m[1], 1);
			b2lg_emul_note("RAX1", state, instr); emul_kind = B2LG_EMUL_RAX1; break;
		}
		d[0] = d0; d[1] = d1;
		goto done;
	}
	if (vstate != NULL && (instr & 0xfffffc00) == 0xcec08000) { /* SHA512SU0 */
		unsigned rd = instr & 31, rn = (instr >> 5) & 31;
		uint64_t *d = (uint64_t *)&vstate->v.q[rd];
		const uint64_t *n = (const uint64_t *)&vstate->v.q[rn];
		d[0] += b2lg_sha512_small0(d[1]);
		d[1] += b2lg_sha512_small0(n[0]);
		b2lg_emul_note("SHA512SU0", state, instr);
		emul_kind = B2LG_EMUL_SHA512SU0;
		goto done;
	}
	if (vstate != NULL && (instr & 0xff207c00) == 0x1e204000) { /* scalar FRINT32/64 Z/X */
		unsigned op = (instr >> 15) & 0x3f;
		if (op >= 0x10 && op <= 0x13) {
			unsigned rn = (instr >> 5) & 31, rd = instr & 31;
			bool is_double = ((instr >> 22) & 3) == 1;
			bool is32 = op < 0x12;
			bool z = !(op & 1);
			unsigned width = is32 ? 32 : 64;
			uint64_t *src = (uint64_t *)&vstate->v.q[rn];
			uint64_t *dst = (uint64_t *)&vstate->v.q[rd];
			uint64_t in = is_double ? src[0] : (uint32_t)src[0];
			unsigned rmode = z ? 3 : ((vstate->fpcr >> 22) & 3);
			uint64_t out = b2lg_frintn(in, is_double, width, rmode, &vstate->fpsr);
			dst[0] = is_double ? out : (uint32_t)out;
			dst[1] = 0;
			b2lg_emul_note(is32 ? (z ? "FRINT32Z" : "FRINT32X") : (z ? "FRINT64Z" : "FRINT64X"), state, instr);
			emul_kind = is32 ? (z ? B2LG_EMUL_FRINT32Z : B2LG_EMUL_FRINT32X) : (z ? B2LG_EMUL_FRINT64Z : B2LG_EMUL_FRINT64X);
			goto done;
		}
	}
	if (vstate != NULL) {
		uint32_t fixed = instr & 0xbfbffc00; /* ignore Q, Rn, Rd */
		unsigned q = (instr >> 30) & 1;
		unsigned op;
		if (fixed == 0x0e21e800) op = 0;
		else if (fixed == 0x2e21e800) op = 1;
		else if (fixed == 0x0e61f800) op = 2;
		else if (fixed == 0x2e61f800) op = 3;
		else op = 4;
		if (op < 4 && !(((instr >> 22) & 1) && !q)) {
			unsigned rn = (instr >> 5) & 31, rd = instr & 31;
			bool is_double = op >= 2, is32 = op < 2, z = !(op & 1);
			unsigned width = is32 ? 32 : 64;
			unsigned lanes = (q ? 16 : 8) / (is_double ? 8 : 4);
			unsigned rmode = z ? 3 : ((vstate->fpcr >> 22) & 3);
			uint64_t src[2] = { ((uint64_t *)&vstate->v.q[rn])[0], ((uint64_t *)&vstate->v.q[rn])[1] };
			uint64_t out[2] = { 0, 0 };
			for (unsigned lane = 0; lane < lanes; lane++) {
				uint64_t in = is_double ? src[lane] : (uint32_t)(src[lane / 2] >> ((lane & 1) * 32));
				uint64_t value = b2lg_frintn(in, is_double, width, rmode, &vstate->fpsr);
				if (is_double) out[lane] = value;
				else out[lane / 2] |= (uint32_t)value << ((lane & 1) * 32);
			}
			((uint64_t *)&vstate->v.q[rd])[0] = out[0];
			((uint64_t *)&vstate->v.q[rd])[1] = out[1];
			b2lg_emul_note(is32 ? (z ? "FRINT32Z" : "FRINT32X") : (z ? "FRINT64Z" : "FRINT64X"), state, instr);
			emul_kind = is32 ? (z ? B2LG_EMUL_FRINT32Z : B2LG_EMUL_FRINT32X) : (z ? B2LG_EMUL_FRINT64Z : B2LG_EMUL_FRINT64X);
			goto done;
		}
	}
	if (vstate != NULL) {
		/* FMLAL{2}/FMLSL{2}, vector and by-element forms (FEAT_FHM). */
		unsigned rd = instr & 31, rn = (instr >> 5) & 31, rm = (instr >> 16) & 31;
		unsigned q = (instr >> 30) & 1;
		uint32_t encoding = instr & 0xbf80f000;
		bool by_element = false, upper = false, subtract = false;
		if (encoding == 0x0e00e000) { /* FMLAL */ }
		else if (encoding == 0x2e00c000) { upper = true; }
		else if (encoding == 0x0e80e000) { subtract = true; }
		else if (encoding == 0x2e80c000) { upper = true; subtract = true; }
		else if (encoding == 0x0f800000) { by_element = true; }
		else if (encoding == 0x2f808000) { by_element = true; upper = true; }
		else if (encoding == 0x0f804000) { by_element = true; subtract = true; }
		else if (encoding == 0x2f80c000) { by_element = true; upper = true; subtract = true; }
		else goto frint_done;
		{
			uint16_t srcn[8], srcm[8];
			uint32_t out[4];
			const uint16_t *alln = (const uint16_t *)&vstate->v.q[rn];
			const uint16_t *allm = (const uint16_t *)&vstate->v.q[rm];
			unsigned lanes = q ? 4 : 2;
			unsigned part = upper ? (q ? 4 : 2) : 0;
			bcopy(alln + part, srcn, lanes * sizeof(uint16_t));
			if (by_element) {
				unsigned index = ((instr >> 20) & 3) | (((instr >> 11) & 1) << 2);
				uint16_t element = allm[index];
				for (unsigned i = 0; i < lanes; i++) srcm[i] = element;
			} else {
				bcopy(allm + part, srcm, lanes * sizeof(uint16_t));
			}
			uint32_t *dst = (uint32_t *)&vstate->v.q[rd];
			bcopy(dst, out, sizeof(out));
			for (unsigned i = 0; i < lanes; i++) {
				out[i] = b2lg_fma_half(srcn[i], srcm[i], out[i], subtract, vstate->fpcr, &vstate->fpsr);
			}
			bcopy(out, dst, lanes * sizeof(uint32_t));
			if (!q) ((uint64_t *)&vstate->v.q[rd])[1] = 0;
			b2lg_emul_note(subtract ? (upper ? "FMLSL2" : "FMLSL") : (upper ? "FMLAL2" : "FMLAL"), state, instr);
			emul_kind = subtract ? (upper ? B2LG_EMUL_FMLSL2 : B2LG_EMUL_FMLSL) : (upper ? B2LG_EMUL_FMLAL2 : B2LG_EMUL_FMLAL);
			goto done;
		}
	}
frint_done:

	/* LRCPC2: size 011001 opc 0 imm9 00 Rn Rt */
	if ((instr & 0x3f200c00) == 0x19000000) {
		unsigned size = instr >> 30, opc = (instr >> 22) & 3;
		unsigned rn = (instr >> 5) & 31, rt = instr & 31;
		int64_t imm9 = (int64_t)((int32_t)(instr << 11) >> 23);
		user_addr_t addr = (user_addr_t)(b2lg_xreg(state, rn, true) + (uint64_t)imm9);
		unsigned bytes = 1u << size;
		uint64_t v = 0;

		if (opc == 0) {                 /* STLUR */
			v = b2lg_xreg(state, rt, false);
			__builtin_arm_dmb(DMB_ISH);
			if (b2lg_user_store(addr, bytes, v) != 0) {
				return false;
			}
		} else {
			if ((opc == 2 && size == 3) || (opc == 3 && size >= 2)) {
				return false;   /* unallocated */
			}
			if (b2lg_user_load(addr, bytes, &v) != 0) {
				return false;
			}
			__builtin_arm_dmb(DMB_ISH);
			if (opc >= 2) {         /* LDAPURS: sign-extend to 64 (opc 2) or 32 (opc 3) bits */
				unsigned bits = 8u * bytes;
				v = (uint64_t)(((int64_t)(v << (64 - bits))) >> (64 - bits));
				if (opc == 3) {
					v &= 0xffffffffull;
				}
			}
			b2lg_set_xreg(state, rt, v);
		}
		b2lg_emul_note(opc == 0 ? "STLUR" : "LDAPUR", state, instr);
		b2lg_emul_count(opc == 0 ? 2 : 1);
		goto lrcpc_done;
	}
	if (instr == 0xd500401f) {              /* CFINV */
		cpsr ^= B2LG_PSR_C;
		b2lg_emul_note("CFINV", state, instr);
		goto flags;
	}
	if (instr == 0xd500405f || instr == 0xd500403f) {       /* AXFLAG / XAFLAG */
		bool n = cpsr & B2LG_PSR_N, z = cpsr & B2LG_PSR_Z, c = cpsr & B2LG_PSR_C, v = cpsr & B2LG_PSR_V;
		bool nn, nz, nc, nv;
		if (instr == 0xd500405f) {
			nn = false; nz = z || v; nc = c && !v; nv = false;
		} else {
			nn = !c && !z; nz = z && c; nc = c || z; nv = !c && z;
		}
		(void)n;
		cpsr &= ~(B2LG_PSR_N | B2LG_PSR_Z | B2LG_PSR_C | B2LG_PSR_V);
		cpsr |= (nn ? B2LG_PSR_N : 0) | (nz ? B2LG_PSR_Z : 0) | (nc ? B2LG_PSR_C : 0) | (nv ? B2LG_PSR_V : 0);
		b2lg_emul_note(instr == 0xd500405f ? "AXFLAG" : "XAFLAG", state, instr);
		goto flags;
	}
	if ((instr & 0xffe07c10) == 0xba000400) {       /* RMIF Xn, #shift, #mask */
		unsigned shift = (instr >> 15) & 63, rn = (instr >> 5) & 31, mask = instr & 15;
		uint64_t x = b2lg_xreg(state, rn, false);
		uint64_t t = shift ? ((x >> shift) | (x << (64 - shift))) : x;
		static const uint32_t bit[4] = { B2LG_PSR_V, B2LG_PSR_C, B2LG_PSR_Z, B2LG_PSR_N };
		for (unsigned i = 0; i < 4; i++) {
			if (mask & (1u << i)) {
				cpsr = (t & (1ull << i)) ? (cpsr | bit[i]) : (cpsr & ~bit[i]);
			}
		}
		b2lg_emul_note("RMIF", state, instr);
		goto flags;
	}
	if ((instr & 0xffffbc1f) == 0x3a00080d) {       /* SETF8 / SETF16 Wn */
		unsigned rn = (instr >> 5) & 31, msb = (instr & (1u << 14)) ? 15 : 7;
		uint64_t x = b2lg_xreg(state, rn, false);
		bool n = (x >> msb) & 1, z = (x & ((1ull << (msb + 1)) - 1)) == 0, v = (((x >> (msb + 1)) ^ (x >> msb)) & 1) != 0;
		cpsr &= ~(B2LG_PSR_N | B2LG_PSR_Z | B2LG_PSR_V);
		cpsr |= (n ? B2LG_PSR_N : 0) | (z ? B2LG_PSR_Z : 0) | (v ? B2LG_PSR_V : 0);
		b2lg_emul_note(msb == 7 ? "SETF8" : "SETF16", state, instr);
		goto flags;
	}
	if (instr == 0xd50330ff) {              /* SB */
		__builtin_arm_dsb(DSB_SY);
		__builtin_arm_isb(ISB_SY);
		b2lg_emul_note("SB", state, instr);
		goto done;
	}
	if ((instr & 0xfffff0ff) == 0xd503405f) {       /* MSR DIT, #imm */
		b2lg_emul_note("MSR DIT", state, instr);
		goto done;
	}
	if ((instr & 0xffffffe0) == 0xd51b42a0) {       /* MSR DIT, Xt */
		b2lg_emul_note("MSR DIT", state, instr);
		goto done;
	}
	if ((instr & 0xffffffe0) == 0xd53b42a0) {       /* MRS Xt, DIT */
		b2lg_set_xreg(state, instr & 31, 0);
		b2lg_emul_note("MRS DIT", state, instr);
		goto done;
	}

	/*
	 * FEAT_PAuth (v8.3) outside the HINT space: the iOS 27 userland is arm64e-only and JavaScriptCore's JIT emits
	 * these at run time (the lowering only rewrote the code on disk). The A76/A55 have no pointer authentication,
	 * so nothing is ever signed here: PAC* / AUT* / XPAC* leave the register as it is, the authenticated branches
	 * and loads are the plain ones. (PACIASP, AUTIBSP, XPACLRI etc. are HINTs: NOPs on this CPU, no trap.)
	 */
	if ((instr & 0xfe1ff800) == 0xd61f0800) {       /* BRAA(Z)/BRAB(Z), BLRAA(Z)/BLRAB(Z), RETAA/RETAB */
		unsigned z = (instr >> 24) & 1, opc = (instr >> 21) & 7, rn = (instr >> 5) & 31, rm = instr & 31;
		uint64_t pc = saved_state64(state)->pc, target;
		if (opc == 2 && !z && rn == 31 && rm == 31) {
			target = b2lg_xreg(state, 30, false);
			b2lg_emul_note("RETAx", state, instr);
		} else if (opc <= 1 && (z || rm == 31)) {
			target = b2lg_xreg(state, rn, false);
			if (opc == 1) {
				b2lg_set_xreg(state, 30, pc + 4);
			}
			b2lg_emul_note(opc == 1 ? "BLRAx" : "BRAx", state, instr);
		} else {
			goto undef;
		}
		saved_state64(state)->pc = target;
		return true;
	}
	if ((instr & 0xffff8000) == 0xdac10000 && ((instr >> 10) & 0x3f) <= 0x11) {
		/* PACIA..AUTDB, PACIZA..AUTDZB, XPACI/XPACD: Rd keeps its value */
		b2lg_emul_note("PAC/AUT/XPAC", state, instr);
		goto done;
	}
	if ((instr & 0xffe0fc00) == 0x9ac03000) {       /* PACGA Xd, Xn, Xm|SP: a 32-bit code in the top half */
		uint64_t h = b2lg_xreg(state, (instr >> 5) & 31, false) * 0x9e3779b97f4a7c15ull;
		h ^= b2lg_xreg(state, (instr >> 16) & 31, true) + 0x632be59bd9b4e019ull + (h << 6) + (h >> 2);
		h *= 0xbf58476d1ce4e5b9ull;
		b2lg_set_xreg(state, instr & 31, (h ^ (h >> 29)) & 0xffffffff00000000ull);
		b2lg_emul_note("PACGA", state, instr);
		goto done;
	}
	if ((instr & 0xff200400) == 0xf8200400) {       /* LDRAA/LDRAB Xt, [Xn|SP, #simm10*8]{!} */
		unsigned rn = (instr >> 5) & 31, rt = instr & 31, w = (instr >> 11) & 1;
		int64_t off = (int64_t)((((instr >> 22) & 1) << 9) | ((instr >> 12) & 0x1ff));
		off = (off << 54) >> 54;
		user_addr_t addr = (user_addr_t)(b2lg_xreg(state, rn, true) + (uint64_t)(off * 8));
		uint64_t v;
		if (copyin(addr, &v, 8) != 0) {
			return false;
		}
		if (w) {
			if (rn == 31) {
				saved_state64(state)->sp = addr;
			} else {
				b2lg_set_xreg(state, rn, addr);
			}
		}
		b2lg_set_xreg(state, rt, v);
		b2lg_emul_note("LDRAx", state, instr);
		goto done;
	}
	if ((instr & 0xfffffc00) == 0x1e7e0000 && vstate != NULL) {
		/* FJCVTZS Wd, Dn (FEAT_JSCVT): double -> int32 as JavaScript's ToInt32, Z = exact */
		uint64_t bits = ((uint64_t *)&vstate->v.q[(instr >> 5) & 31])[0];
		unsigned exp = (unsigned)((bits >> 52) & 0x7ff);
		uint64_t mant = bits & ((1ull << 52) - 1);
		bool neg = bits >> 63, exact = false;
		uint32_t r = 0;
		if (exp == 0x7ff) {
			r = 0;
		} else if (exp == 0) {
			exact = mant == 0 && !neg;      /* +0 exact; -0 and denormals are not */
		} else {
			mant |= 1ull << 52;
			int sh = (int)exp - 1075;
			uint64_t ip;
			bool frac = false, big = false;
			if (sh >= 0) {
				ip = sh >= 64 ? 0 : mant << sh;
				big = sh > 10;          /* |value| >= 2^63 > int32 */
			} else if (sh <= -64) {
				ip = 0; frac = true;
			} else {
				ip = mant >> -sh; frac = (mant & ((1ull << -sh) - 1)) != 0;
			}
			r = (uint32_t)ip;
			if (neg) {
				r = (uint32_t)-r;
			}
			exact = !frac && !big && (neg ? ip <= 0x80000000ull : ip <= 0x7fffffffull) && !(neg && ip == 0);
		}
		b2lg_set_xreg(state, instr & 31, r);
		cpsr &= ~(B2LG_PSR_N | B2LG_PSR_Z | B2LG_PSR_C | B2LG_PSR_V);
		cpsr |= exact ? B2LG_PSR_Z : 0;
		b2lg_emul_note("FJCVTZS", state, instr);
		goto flags;
	}

undef:
	if (b2lg_undef_logged < 64) {
		b2lg_undef_logged++;
		char name[32];
		proc_selfname(name, sizeof(name));
		printf("B2L UNDEF: %s pc 0x%llx instr 0x%08x (not emulated)\n", name,
		    (uint64_t)saved_state64(state)->pc, instr);
	}
	return false;

flags:
	saved_state64(state)->cpsr = cpsr;
done:
	b2lg_emul_count(emul_kind);
lrcpc_done:
	saved_state64(state)->pc += 4;
	return true;
}
#endif /* ARM64_BOARD_CONFIG_B2L && XNU_TARGET_OS_OSX */
