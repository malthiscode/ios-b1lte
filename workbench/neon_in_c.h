/*
 * The NEON intrinsics the camera's code uses, in plain C, so that its tests run on any host (this one's slow; the
 * phone's compiler has its own arm_neon.h). Include it before the code under test; it defines HAKIOS_TEST_NEON.
 */
#ifndef __ARM_NEON
#define HAKIOS_TEST_NEON
#include <stdint.h>
#include <string.h>

#define V(name, type, n) typedef struct { type v[n]; } name
V(uint8x8_t, uint8_t, 8); V(uint8x16_t, uint8_t, 16); V(uint16x8_t, uint16_t, 8); V(uint16x4_t, uint16_t, 4);
V(int16x8_t, int16_t, 8); V(int16x4_t, int16_t, 4); V(int32x4_t, int32_t, 4); V(uint32x4_t, uint32_t, 4);
V(uint32x2_t, uint32_t, 2); V(float32x4_t, float, 4);
V(uint8x8x2_t, uint8x8_t, 2); V(uint8x16x2_t, uint8x16_t, 2); V(uint16x4x2_t, uint16x4_t, 2); V(uint32x2x2_t, uint32x2_t, 2);
#undef V
#define val v

#define EACH(n) for (int i = 0; i < (n); i++)
/* (R name(args): r made element by element) */
#define F(R, name, args, n, e) static inline __attribute__((unused)) R name args { R r; EACH(n) r.v[i] = e; return r; }
#define LOAD(R, name, T) static inline __attribute__((unused)) R name(const T *p) { R r; memcpy(&r, p, sizeof(r)); return r; }
#define STORE(R, name, T) static inline __attribute__((unused)) void name(T *p, R r) { memcpy(p, &r, sizeof(r)); }
#define CAST(R, name, A) static inline __attribute__((unused)) R name(A a) { R r; memcpy(&r, &a, sizeof(r)); return r; }
LOAD(uint8x8_t, vld1_u8, uint8_t) LOAD(uint8x16_t, vld1q_u8, uint8_t) LOAD(int16x8_t, vld1q_s16, int16_t) LOAD(float32x4_t, vld1q_f32, float)
STORE(uint8x8_t, vst1_u8, uint8_t) STORE(uint8x16_t, vst1q_u8, uint8_t) STORE(uint16x4_t, vst1_u16, uint16_t)
CAST(int16x8_t, vreinterpretq_s16_u8, uint8x16_t) CAST(int16x8_t, vreinterpretq_s16_u16, uint16x8_t)
CAST(uint32x4_t, vreinterpretq_u32_s32, int32x4_t) CAST(int32x4_t, vreinterpretq_s32_u32, uint32x4_t)
CAST(uint16x4_t, vreinterpret_u16_u8, uint8x8_t) CAST(uint32x2_t, vreinterpret_u32_u16, uint16x4_t) CAST(uint8x8_t, vreinterpret_u8_u32, uint32x2_t)
F(uint8x8_t, vdup_n_u8, (uint8_t a), 8, a) F(uint16x8_t, vdupq_n_u16, (uint16_t a), 8, a) F(int16x8_t, vdupq_n_s16, (int16_t a), 8, a)
F(int32x4_t, vdupq_n_s32, (int32_t a), 4, a) F(float32x4_t, vdupq_n_f32, (float a), 4, a)
F(uint8x8_t, vqtbl1_u8, (uint8x16_t t, uint8x8_t a), 8, a.v[i] < 16 ? t.v[a.v[i]] : 0)
F(uint16x8_t, vmull_u8, (uint8x8_t a, uint8x8_t b), 8, (uint16_t)(a.v[i] * b.v[i]))
F(uint16x8_t, vmlal_u8, (uint16x8_t s, uint8x8_t a, uint8x8_t b), 8, (uint16_t)(s.v[i] + a.v[i] * b.v[i]))
F(uint8x8_t, vrshrn_n_u16, (uint16x8_t a, int n), 8, (uint8_t)((a.v[i] + (1 << (n - 1))) >> n))
F(uint16x8_t, vshll_n_u8, (uint8x8_t a, int n), 8, (uint16_t)(a.v[i] << n))
F(uint16x8_t, vmovl_u8, (uint8x8_t a), 8, a.v[i])
F(uint16x8_t, vshlq_u16, (uint16x8_t a, int16x8_t s), 8, (uint16_t)(s.v[i] < 0 ? a.v[i] >> -s.v[i] : a.v[i] << s.v[i]))
F(uint16x8_t, vandq_u16, (uint16x8_t a, uint16x8_t b), 8, a.v[i] & b.v[i]) F(uint16x8_t, vorrq_u16, (uint16x8_t a, uint16x8_t b), 8, a.v[i] | b.v[i])
F(int16x8_t, vsubq_s16, (int16x8_t a, int16x8_t b), 8, (int16_t)(a.v[i] - b.v[i])) F(int16x8_t, vmaxq_s16, (int16x8_t a, int16x8_t b), 8, a.v[i] > b.v[i] ? a.v[i] : b.v[i])
F(int16x8_t, vuzp1q_s16, (int16x8_t a, int16x8_t b), 8, i < 4 ? a.v[2 * i] : b.v[2 * i - 8]) F(int16x8_t, vuzp2q_s16, (int16x8_t a, int16x8_t b), 8, i < 4 ? a.v[2 * i + 1] : b.v[2 * i - 7])
F(int16x4_t, vget_low_s16, (int16x8_t a), 4, a.v[i]) F(uint16x4_t, vget_low_u16, (uint16x8_t a), 4, a.v[i])
F(uint8x8_t, vget_low_u8, (uint8x16_t a), 8, a.v[i]) F(uint8x8_t, vget_high_u8, (uint8x16_t a), 8, a.v[i + 8])
F(int32x4_t, vmovl_s16, (int16x4_t a), 4, a.v[i]) F(uint32x4_t, vmovl_u16, (uint16x4_t a), 4, a.v[i]) F(uint32x4_t, vmovl_high_u16, (uint16x8_t a), 4, a.v[i + 4])
F(int32x4_t, vaddl_s16, (int16x4_t a, int16x4_t b), 4, a.v[i] + b.v[i])
F(uint16x4_t, vmovn_u32, (uint32x4_t a), 4, (uint16_t)a.v[i])
F(float32x4_t, vcvtq_f32_s32, (int32x4_t a), 4, (float)a.v[i]) F(int32x4_t, vcvtq_s32_f32, (float32x4_t a), 4, (int32_t)a.v[i])
F(float32x4_t, vaddq_f32, (float32x4_t a, float32x4_t b), 4, a.v[i] + b.v[i]) F(float32x4_t, vmulq_f32, (float32x4_t a, float32x4_t b), 4, a.v[i] * b.v[i])
F(float32x4_t, vmulq_n_f32, (float32x4_t a, float b), 4, a.v[i] * b) F(float32x4_t, vfmaq_n_f32, (float32x4_t s, float32x4_t a, float b), 4, s.v[i] + a.v[i] * b)
F(int32x4_t, vminq_s32, (int32x4_t a, int32x4_t b), 4, a.v[i] < b.v[i] ? a.v[i] : b.v[i]) F(int32x4_t, vmaxq_s32, (int32x4_t a, int32x4_t b), 4, a.v[i] > b.v[i] ? a.v[i] : b.v[i])
F(int32x4_t, vmlaq_n_s32, (int32x4_t s, int32x4_t a, int32_t b), 4, s.v[i] + a.v[i] * b)
F(uint16x4_t, vqshrun_n_s32, (int32x4_t a, int n), 4, (uint16_t)(a.v[i] >> n < 0 ? 0 : a.v[i] >> n > 65535 ? 65535 : a.v[i] >> n))
F(uint8x8_t, vqmovn_u16, (uint16x8_t a), 8, (uint8_t)(a.v[i] > 255 ? 255 : a.v[i]))
F(uint16x8_t, vcombine_u16, (uint16x4_t a, uint16x4_t b), 8, i < 4 ? a.v[i] : b.v[i - 4]) F(uint8x16_t, vcombine_u8, (uint8x8_t a, uint8x8_t b), 16, i < 8 ? a.v[i] : b.v[i - 8])
#define TRN(T, name, n) static inline __attribute__((unused)) T##x2_t name(T a, T b) { T##x2_t r; \
	for (int i = 0; i < (n); i += 2) { r.v[0].v[i] = a.v[i]; r.v[0].v[i + 1] = b.v[i]; r.v[1].v[i] = a.v[i + 1]; r.v[1].v[i + 1] = b.v[i + 1]; } return r; }
typedef uint8x8x2_t uint8x8_tx2_t; typedef uint16x4x2_t uint16x4_tx2_t; typedef uint32x2x2_t uint32x2_tx2_t;
TRN(uint8x8_t, vtrn_u8, 8) TRN(uint16x4_t, vtrn_u16, 4) TRN(uint32x2_t, vtrn_u32, 2)
static inline __attribute__((unused)) uint8x8x2_t vld2_u8(const uint8_t *p) { uint8x8x2_t r; EACH(16) r.v[i & 1].v[i / 2] = p[i]; return r; }
static inline __attribute__((unused)) void vst2_u8(uint8_t *p, uint8x8x2_t r) { EACH(16) p[i] = r.v[i & 1].v[i / 2]; }
#undef F
#undef LOAD
#undef STORE
#undef CAST
#undef TRN
#undef EACH
#endif
