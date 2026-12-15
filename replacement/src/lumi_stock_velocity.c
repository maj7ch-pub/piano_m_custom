#include "lumi_stock_velocity.h"
#include "lumi_f32.h"
#include "lumi_fix.h"

#include <stddef.h>

static float bend(float value, float amount)
{
    float magnitude, coefficient, numerator, denominator;
    int negative;

    if (amount == 0.0f)
        return value;
    negative = value < 0.0f;
    if (negative)
        value = -value;
    magnitude = amount < 0.0f ? -amount : amount;
    coefficient = (magnitude * -1.9f) / (magnitude + 1.0f);
    if (amount < 0.0f)
        value = 1.0f - value;
    numerator = lumi_fma(value, coefficient, value);
    denominator = lumi_fma(value, coefficient, 1.0f);
    value = numerator / denominator;
    if (amount < 0.0f)
        value = 1.0f - value;
    return negative ? -value : value;
}

int lumi_stock_velocity_init(lumi_stock_velocity *curve, unsigned int key)
{
    unsigned int pc;
    int black;

    if (curve == NULL || key >= 24)
        return 0;
    pc = key % 12;
    black = pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
    curve->minimum = black ? 16.0f : key == 0 || key == 23 ? 15.0f : 18.0f;
    curve->maximum = key == 0 ? 250.0f : key == 23 ? 280.0f : 350.0f;
    curve->lower_shape = key == 0 || key == 23 ? 0.5f : 0.0f;
    curve->upper_shape = black ? 0.5f : key == 0 || key == 23 ? 0.1f : 0.0f;
    return 1;
}

int lumi_stock_velocity_map(lumi_stock_velocity *curve, float slope, uint8_t sensitivity,
                            lumi_stock_velocity_result *out)
{
    lumi_stock_velocity next;
    lumi_stock_velocity_result result;
    float percent, lower, upper, span, clipped, first, shape_lower, shape_upper;
    float extent, remapped, unit, amount, mapped;
    uint32_t byte;

    if (curve == NULL || out == NULL || sensitivity > 127 || !lumi_finite(slope) ||
        !lumi_finite(curve->minimum) || !lumi_finite(curve->maximum) ||
        curve->minimum > curve->maximum ||
        !(curve->lower_shape >= 0.0f && curve->lower_shape <= 0.5f) ||
        !(curve->upper_shape >= 0.0f && curve->upper_shape <= 0.5f))
        return 0;
    next = *curve;
    if (slope < next.minimum)
        next.minimum = slope;
    if (slope > next.maximum)
        next.maximum = slope;
    percent = (next.maximum - next.minimum) / 100.0f;
    lower = next.minimum + percent;
    upper = lumi_fma(-percent, 20.0f, next.maximum);
    span = upper - lower;
    clipped = slope < lower ? lower : slope > upper ? upper : slope;
    shape_lower = next.lower_shape - 1.0f;
    shape_upper = 1.0f - next.upper_shape;
    first = shape_lower - next.lower_shape;
    if (span != 0.0f) {
        float full_upper = next.upper_shape + shape_upper;
        float numerator = (full_upper - first) * (clipped - lower);
        first = first + numerator / span;
    }
    first = bend(first, 0.4f);
    extent = shape_upper - shape_lower;
    if (extent != 0.0f)
        first -= shape_lower;
    remapped = span == 0.0f ? lower : (first * span) / extent;
    if (span != 0.0f)
        remapped += lower;
    unit = span == 0.0f ? 0.0f : (remapped - lower) / span;
    amount = (float)(127 - sensitivity);
    amount = (amount + amount) / 127.0f - 1.0f;
    mapped = bend(unit, amount);
    if (span == 0.0f) {
        mapped = 1.0f;
    } else {
        /* Do not cancel these operations: the stock code rounds between them. */
        remapped = lumi_fma(mapped, span, lower);
        remapped = (remapped - lower) * 126.0f;
        mapped = remapped / span + 1.0f;
    }
    if (!lumi_finite(mapped) || !lumi_finite(unit) || !lumi_finite(span))
        return 0;
    byte = lumi_vcvt_u32(mapped);
    if (!LUMI_FIX_V1)
        byte &= 255u; /* stock narrows before it clamps: 256 and above wrap */
    result.slope = slope;
    result.trimmed_minimum = lower;
    result.trimmed_maximum = upper;
    result.second_input = unit;
    result.mapped = mapped;
    result.byte = (uint8_t)(byte < 1 ? 1 : byte > 127 ? 127 : byte);
    *curve = next;
    *out = result;
    return 1;
}
