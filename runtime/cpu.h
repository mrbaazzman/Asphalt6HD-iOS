#ifndef ASPHALT6_CPU_H
#define ASPHALT6_CPU_H

#include <math.h>
#include <stdint.h>
#include <string.h>

typedef struct Cpu {
    /* General-purpose ARM registers (r0..r12, sp=r13, lr=r14, pc=r15) */
    uint32_t r0, r1, r2, r3, r4, r5, r6, r7;
    uint32_t r8, r9, r10, r11, r12, sp, lr, pc;

    /* CPSR condition flags and ISA / scratch state matching Ghidra ARM SLEIGH */
    uint8_t NG, ZR, CY, OV;
    uint8_t tmpNG, tmpZR, tmpCY, tmpOV;
    uint8_t shift_carry;
    uint8_t TB;
    uint8_t Q, GE1, GE2, GE3, GE4;

    uint32_t cpsr, spsr;
    uint32_t mult_addr;
    uint8_t mult_dat[16];
    uint32_t fpsid, fpscr, fpexc;

    /* VFP / NEON register file (0x0300..0x03ff): aliases s0..s31, d0..d31, q0..q15 byte-for-byte */
    union {
        uint8_t  u8[256];
        uint32_t u32[64];
        uint64_t u64[32];
        float    f32[64];
        double   f64[32];
    } vfp;

    /* Exclusive monitor state for ldrex / strex */
    uint32_t excl_addr;
    uint8_t  excl_active;
} Cpu;

typedef void (*recomp_fn_t)(Cpu *c, uint8_t *mem);

void call_target(Cpu *c, uint8_t *mem, uint32_t target);
void call_indirect(Cpu *c, uint8_t *mem, uint32_t target);
void call_import(Cpu *c, uint8_t *mem, uint32_t stub_va);
int  dispatch_hook_fn(uint32_t va, recomp_fn_t replacement, recomp_fn_t *out_orig);

static inline float u32_to_f32(uint32_t u) {
    float f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

static inline uint32_t f32_to_u32(float f) {
    uint32_t u;
    memcpy(&u, &f, sizeof(u));
    return u;
}

static inline double u64_to_f64(uint64_t u) {
    double d;
    memcpy(&d, &u, sizeof(d));
    return d;
}

static inline uint64_t f64_to_u64(double d) {
    uint64_t u;
    memcpy(&u, &d, sizeof(u));
    return u;
}

static inline uint64_t vec_f32_mul(uint64_t a, uint64_t b) {
    uint32_t a0 = (uint32_t)a, a1 = (uint32_t)(a >> 32);
    uint32_t b0 = (uint32_t)b, b1 = (uint32_t)(b >> 32);
    uint32_t o0 = f32_to_u32(u32_to_f32(a0) * u32_to_f32(b0));
    uint32_t o1 = f32_to_u32(u32_to_f32(a1) * u32_to_f32(b1));
    return ((uint64_t)o1 << 32) | o0;
}

static inline uint64_t vec_f32_add(uint64_t a, uint64_t b) {
    uint32_t a0 = (uint32_t)a, a1 = (uint32_t)(a >> 32);
    uint32_t b0 = (uint32_t)b, b1 = (uint32_t)(b >> 32);
    uint32_t o0 = f32_to_u32(u32_to_f32(a0) + u32_to_f32(b0));
    uint32_t o1 = f32_to_u32(u32_to_f32(a1) + u32_to_f32(b1));
    return ((uint64_t)o1 << 32) | o0;
}

static inline uint64_t vec_f32_sub(uint64_t a, uint64_t b) {
    uint32_t a0 = (uint32_t)a, a1 = (uint32_t)(a >> 32);
    uint32_t b0 = (uint32_t)b, b1 = (uint32_t)(b >> 32);
    uint32_t o0 = f32_to_u32(u32_to_f32(a0) - u32_to_f32(b0));
    uint32_t o1 = f32_to_u32(u32_to_f32(a1) - u32_to_f32(b1));
    return ((uint64_t)o1 << 32) | o0;
}

static inline uint64_t vec_f32_neg(uint64_t a) {
    return a ^ 0x8000000080000000ULL;
}

static inline uint64_t vec_f32_abs(uint64_t a) {
    return a & 0x7FFFFFFF7FFFFFFFULL;
}

static inline uint64_t vec_f32_max(uint64_t a, uint64_t b) {
    float a0 = u32_to_f32((uint32_t)a), a1 = u32_to_f32((uint32_t)(a >> 32));
    float b0 = u32_to_f32((uint32_t)b), b1 = u32_to_f32((uint32_t)(b >> 32));
    uint32_t o0 = f32_to_u32((isnan(a0) || isnan(b0)) ? NAN : (a0 > b0 ? a0 : b0));
    uint32_t o1 = f32_to_u32((isnan(a1) || isnan(b1)) ? NAN : (a1 > b1 ? a1 : b1));
    return ((uint64_t)o1 << 32) | o0;
}

static inline uint64_t vec_f32_min(uint64_t a, uint64_t b) {
    float a0 = u32_to_f32((uint32_t)a), a1 = u32_to_f32((uint32_t)(a >> 32));
    float b0 = u32_to_f32((uint32_t)b), b1 = u32_to_f32((uint32_t)(b >> 32));
    uint32_t o0 = f32_to_u32((isnan(a0) || isnan(b0)) ? NAN : (a0 < b0 ? a0 : b0));
    uint32_t o1 = f32_to_u32((isnan(a1) || isnan(b1)) ? NAN : (a1 < b1 ? a1 : b1));
    return ((uint64_t)o1 << 32) | o0;
}

static inline uint32_t f32_to_s32_sat(float f) {
    if (isnan(f)) return 0;
    if (f >= 2147483648.0f) return 0x7FFFFFFFu;
    if (f <= -2147483648.0f) return 0x80000000u;
    return (uint32_t)(int32_t)f;
}

static inline uint32_t f32_to_u32_sat(float f) {
    if (isnan(f) || f <= 0.0f) return 0;
    if (f >= 4294967296.0f) return 0xFFFFFFFFu;
    return (uint32_t)f;
}

static inline uint32_t f64_to_s32_sat(double d) {
    if (isnan(d)) return 0;
    if (d >= 2147483648.0) return 0x7FFFFFFFu;
    if (d <= -2147483648.0) return 0x80000000u;
    return (uint32_t)(int32_t)d;
}

static inline uint32_t f64_to_u32_sat(double d) {
    if (isnan(d) || d <= 0.0) return 0;
    if (d >= 4294967296.0) return 0xFFFFFFFFu;
    return (uint32_t)d;
}

static inline uint64_t vec_fp_to_fixed(uint64_t a, int fbits, int is_unsigned) {
    float scale = (fbits > 0) ? ldexpf(1.0f, fbits) : 1.0f;
    float a0 = u32_to_f32((uint32_t)a) * scale;
    float a1 = u32_to_f32((uint32_t)(a >> 32)) * scale;
    uint32_t o0 = is_unsigned ? f32_to_u32_sat(a0) : f32_to_s32_sat(a0);
    uint32_t o1 = is_unsigned ? f32_to_u32_sat(a1) : f32_to_s32_sat(a1);
    return ((uint64_t)o1 << 32) | o0;
}

static inline uint64_t vec_fixed_to_fp(uint64_t a, int fbits, int is_unsigned) {
    float scale = (fbits > 0) ? ldexpf(1.0f, -fbits) : 1.0f;
    uint32_t u0 = (uint32_t)a, u1 = (uint32_t)(a >> 32);
    float f0 = (is_unsigned ? (float)u0 : (float)(int32_t)u0) * scale;
    float f1 = (is_unsigned ? (float)u1 : (float)(int32_t)u1) * scale;
    return ((uint64_t)f32_to_u32(f1) << 32) | f32_to_u32(f0);
}

static inline uint32_t p_shl32(uint32_t a, uint32_t s) { return s >= 32u ? 0u : (a << s); }
static inline uint32_t p_shr32(uint32_t a, uint32_t s) { return s >= 32u ? 0u : (a >> s); }
static inline uint32_t p_sar32(uint32_t a, uint32_t s) { return s >= 32u ? ((int32_t)a < 0 ? 0xFFFFFFFFu : 0u) : (uint32_t)((int32_t)a >> s); }
static inline uint64_t p_shl64(uint64_t a, uint32_t s) { return s >= 64u ? 0ULL : (a << s); }
static inline uint64_t p_shr64(uint64_t a, uint32_t s) { return s >= 64u ? 0ULL : (a >> s); }
static inline uint64_t p_sar64(uint64_t a, uint32_t s) { return s >= 64u ? ((int64_t)a < 0 ? 0xFFFFFFFFFFFFFFFFULL : 0ULL) : (uint64_t)((int64_t)a >> s); }

static inline uint8_t p_carry32(uint32_t a, uint32_t b) { return (a > (0xFFFFFFFFu - b)) ? 1u : 0u; }
static inline uint8_t p_lt32(uint32_t a, uint32_t b) { return a < b ? 1u : 0u; }
static inline uint8_t p_le32(uint32_t a, uint32_t b) { return a <= b ? 1u : 0u; }
static inline uint8_t p_lt64(uint64_t a, uint64_t b) { return a < b ? 1u : 0u; }
static inline uint8_t p_le64(uint64_t a, uint64_t b) { return a <= b ? 1u : 0u; }
static inline uint8_t p_scarry32(uint32_t a, uint32_t b) {
    uint32_t s = a + b;
    return (uint8_t)(((~(a ^ b) & (s ^ a)) >> 31) & 1u);
}
static inline uint8_t p_sborrow32(uint32_t a, uint32_t b) {
    uint32_t d = a - b;
    return (uint8_t)((((a ^ b) & (d ^ a)) >> 31) & 1u);
}
static inline uint8_t p_f32_nan(uint32_t a) { float f = u32_to_f32(a); return isnan(f) ? 1u : 0u; }
static inline uint8_t p_f64_nan(uint64_t a) { double d = u64_to_f64(a); return isnan(d) ? 1u : 0u; }

#endif /* ASPHALT6_CPU_H */
