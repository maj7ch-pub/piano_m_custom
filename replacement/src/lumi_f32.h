/* Private numeric operations for the binary-derived processing boundary.
 * No target addresses, target code or external firmware data.
 */
#ifndef LUMI_F32_H
#define LUMI_F32_H

#include <float.h>
#include <stdint.h>

_Static_assert(sizeof(float) == 4 && FLT_RADIX == 2 && FLT_MANT_DIG == 24,
               "stock processing requires IEEE binary32");

static inline int lumi_finite(float value)
{
    return value >= -FLT_MAX && value <= FLT_MAX;
}

static inline float lumi_fma(float a, float b, float addend)
{
#if defined(__arm__) && defined(__ARM_FP) && (__ARM_FP & 4) && !defined(__SOFTFP__)
    /* Explicit VFMA, as observed in stock. Avoid a freestanding compiler
     * lowering fmaf to an unavailable libm call under strict FP flags.
     */
    __asm__ volatile("vfma.f32 %0, %1, %2" : "+t"(addend) : "t"(a), "t"(b));
    return addend;
#else
    return __builtin_fmaf(a, b, addend);
#endif
}

static inline float lumi_abs(float value)
{
    return __builtin_fabsf(value); /* VABS; no libm call when freestanding */
}

static inline uint32_t lumi_vcvt_u32(float value)
{
    if (!(value > 0.0f))
        return 0;
    if (value >= 4294967296.0f)
        return UINT32_MAX;
    return (uint32_t)value;
}

static inline int32_t lumi_vcvt_i32(float value)
{
    if (value >= 2147483648.0f)
        return INT32_MAX;
    if (value <= -2147483648.0f)
        return INT32_MIN;
    return (int32_t)value; /* callers reject nonfinite values */
}

/* VFP arithmetic as the stock FPU does it, whatever the compiler and host: the
 * first operand stays first, and with the FPSCR at its reset value a NaN
 * operand comes back quiet (the first signalling one, else the first quiet one)
 * and a NaN the operation makes is the default NaN. Rounding is to nearest
 * without flushing subnormals, as on any IEEE host.
 */
#define LUMI_VFP_DEFAULT_NAN 0x7FC00000u
#define LUMI_VFP_QUIET 0x00400000u

#if defined(__arm__) && defined(__ARM_FP) && (__ARM_FP & 4) && !defined(__SOFTFP__)
#define LUMI_VFP_INSN(insn, a, b) __asm__ volatile(insn " %0, %0, %1" : "+t"(a) : "t"(b))
#endif

static inline uint32_t lumi_vfp_bits(float value)
{
    union { float f; uint32_t u; } cast = {value};
    return cast.u;
}

static inline float lumi_vfp_float(uint32_t bits)
{
    union { uint32_t u; float f; } cast = {bits};
    return cast.f;
}

static inline int lumi_vfp_is_nan(uint32_t bits)
{
    return (bits & 0x7FFFFFFFu) > 0x7F800000u;
}

/* The NaN operand a two-operand operation returns, made quiet; 0 if none. */
static inline int lumi_vfp_nan(float a, float b, float *result)
{
    uint32_t x = lumi_vfp_bits(a), y = lumi_vfp_bits(b), pick;

    if (lumi_vfp_is_nan(x) && !(x & LUMI_VFP_QUIET))
        pick = x;
    else if (lumi_vfp_is_nan(y) && !(y & LUMI_VFP_QUIET))
        pick = y;
    else if (lumi_vfp_is_nan(x))
        pick = x;
    else if (lumi_vfp_is_nan(y))
        pick = y;
    else
        return 0;
    *result = lumi_vfp_float(pick | LUMI_VFP_QUIET);
    return 1;
}

/* A result from operands that are not NaN: any NaN in it is the default one. */
static inline float lumi_vfp_made(float value)
{
    return value != value ? lumi_vfp_float(LUMI_VFP_DEFAULT_NAN) : value;
}

static inline float lumi_vfp_add(float a, float b)
{
#ifdef LUMI_VFP_INSN
    LUMI_VFP_INSN("vadd.f32", a, b);
    return a;
#else
    float nan;
    return lumi_vfp_nan(a, b, &nan) ? nan : lumi_vfp_made(a + b);
#endif
}

static inline float lumi_vfp_sub(float a, float b)
{
#ifdef LUMI_VFP_INSN
    LUMI_VFP_INSN("vsub.f32", a, b);
    return a;
#else
    float nan;
    return lumi_vfp_nan(a, b, &nan) ? nan : lumi_vfp_made(a - b);
#endif
}

static inline float lumi_vfp_mul(float a, float b)
{
#ifdef LUMI_VFP_INSN
    LUMI_VFP_INSN("vmul.f32", a, b);
    return a;
#else
    float nan;
    return lumi_vfp_nan(a, b, &nan) ? nan : lumi_vfp_made(a * b);
#endif
}

static inline float lumi_vfp_div(float a, float b)
{
#ifdef LUMI_VFP_INSN
    LUMI_VFP_INSN("vdiv.f32", a, b);
    return a;
#else
    float nan;
    return lumi_vfp_nan(a, b, &nan) ? nan : lumi_vfp_made(a / b);
#endif
}

static inline float lumi_vfp_sqrt(float a)
{
#ifdef LUMI_VFP_INSN
    __asm__ volatile("vsqrt.f32 %0, %0" : "+t"(a));
    return a;
#else
    float nan;
    if (lumi_vfp_nan(a, a, &nan))
        return nan;
    return a < 0.0f ? lumi_vfp_float(LUMI_VFP_DEFAULT_NAN) : __builtin_sqrtf(a);
#endif
}

/* VCVT.S32.F32: toward zero, saturating, NaN to 0. */
static inline int32_t lumi_vfp_i32(float value)
{
    return value != value ? 0 : lumi_vcvt_i32(value);
}

static inline int16_t lumi_wrap_i16(int64_t value)
{
    uint16_t bits = (uint16_t)(uint64_t)value;
    return bits <= INT16_MAX ? (int16_t)bits : (int16_t)(-1 - (int32_t)(UINT16_MAX - bits));
}

#endif
