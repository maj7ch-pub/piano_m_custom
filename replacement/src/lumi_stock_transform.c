#include "lumi_stock_transform.h"
#include "lumi_f32.h"

#include <stddef.h>

/* An original implementation of the observed binary32 equations. All fused
 * and separately rounded operations are explicit; no firmware tables, runtime
 * code or host expf are required. Hexadecimal literals specify mathematical
 * coefficients without decimal-to-binary ambiguity.
 */
static float fused(float add, float a, float b, int subtract)
{
#if defined(__arm__) && defined(__ARM_FP) && (__ARM_FP & 4) && !defined(__SOFTFP__)
    if (subtract)
        __asm__ volatile("vfms.f32 %0, %1, %2" : "+t"(add) : "t"(a), "t"(b));
    else
        __asm__ volatile("vfma.f32 %0, %1, %2" : "+t"(add) : "t"(a), "t"(b));
    return add;
#else
    float nan;
    /* This boundary has at most one distinct NaN operand: the signal's NaN
     * is already quiet after its initial divide, and exp's NaN exits early.
     * Do not negate that NaN for the multiply-subtract operation.
     */
    if (lumi_vfp_nan(add, a, &nan) || lumi_vfp_nan(b, b, &nan))
        return nan;
    return lumi_vfp_made(lumi_fma(subtract ? -a : a, b, add));
#endif
}

/* Rational correction to exp on a reduced interval. The nested polynomial is
 * in r^2; the r - r^2 P(r^2) subtraction is fused too.
 */
static float correction(float r)
{
    float square = lumi_vfp_mul(r, r);
    float p = fused(-0x1.bbd41cp-20f, square, 0x1.637698p-25f, 0);
    p = fused(0x1.1566aap-14f, p, square, 0);
    p = fused(-0x1.6c16c2p-9f, p, square, 0);
    p = fused(0x1.555556p-3f, p, square, 0);
    return fused(r, p, square, 1);
}

float lumi_stock_expf(float value, int *range_error)
{
    uint32_t bits = lumi_vfp_bits(value), magnitude = bits & 0x7FFFFFFFu;
    int negative = (int)(bits >> 31), power = 0;
    float high, low, reduced, c, fraction, result;

    if (range_error != NULL)
        *range_error = 0;
    if (magnitude > 0x7F800000u)
        return lumi_vfp_add(value, value);
    if (magnitude == 0x7F800000u)
        return negative ? 0.0f : value;
    /* The stock wrapper's positive limit is slightly below the kernel's.
     * Its explicit result/errno takes precedence over the computed kernel.
     */
    if (value > 0x1.62e300p+6f || value < -0x1.9fe36ap+6f) {
        if (range_error != NULL)
            *range_error = 34;
        return negative ? 0.0f : lumi_vfp_float(0x7F800000u);
    }
    if (magnitude < 0x34000000u)
        return lumi_vfp_add(value, 1.0f);

    if (magnitude > 0x3EB17218u) {
        if (magnitude <= 0x3F851591u) {
            high = lumi_vfp_sub(value, negative ? -0x1.62e300p-1f : 0x1.62e300p-1f);
            low = negative ? -0x1.2fefa2p-17f : 0x1.2fefa2p-17f;
            power = negative ? -1 : 1;
        } else {
            float rounded = fused(negative ? -0.5f : 0.5f, value, 0x1.715476p+0f, 0);
            power = lumi_vfp_i32(rounded);
            high = fused(value, (float)power, 0x1.62e300p-1f, 1);
            low = lumi_vfp_mul((float)power, 0x1.2fefa2p-17f);
        }
        reduced = lumi_vfp_sub(high, low);
    } else {
        high = reduced = value;
        low = 0.0f;
    }
    c = correction(reduced);
    fraction = lumi_vfp_mul(reduced, c);
    if (power == 0) {
        fraction = lumi_vfp_div(fraction, lumi_vfp_sub(c, 2.0f));
        return lumi_vfp_sub(1.0f, lumi_vfp_sub(fraction, reduced));
    }
    fraction = lumi_vfp_div(fraction, lumi_vfp_sub(2.0f, c));
    result = lumi_vfp_sub(1.0f, lumi_vfp_sub(lumi_vfp_sub(low, fraction), high));
    /* Unsigned exponent arithmetic avoids signed shifts/overflow. The second
     * path moves subnormal scaling into a final, correctly rounded multiply.
     */
    if (power < -125) {
        result = lumi_vfp_float(lumi_vfp_bits(result) + (uint32_t)(power + 100) * 0x00800000u);
        return lumi_vfp_mul(result, 0x1p-100f);
    }
    return lumi_vfp_float(lumi_vfp_bits(result) + (uint32_t)power * 0x00800000u);
}

float lumi_stock_transform(float signal, int black, int *range_error)
{
    float x = lumi_vfp_div(signal, 4095.0f), scale = 0.03f, result;
    if (black) {
        float denominator = fused(3.89f, x, -15.9f, 0);
        float term = lumi_vfp_mul(x, 26.9f);
        denominator = fused(denominator, x, term, 0);
        term = lumi_vfp_mul(lumi_vfp_mul(x, -13.9f), x);
        denominator = fused(denominator, x, term, 0);
        scale = lumi_vfp_mul(lumi_vfp_div(1.0f, denominator), scale);
    }
    scale = lumi_vfp_mul(lumi_vfp_mul(scale, 4095.0f), x);
    result = lumi_vfp_mul(scale, lumi_stock_expf(lumi_vfp_mul(x, 4.5f), range_error));
    return result < 0.0f ? 0.0f : result > 4095.0f ? 4095.0f : result;
}
