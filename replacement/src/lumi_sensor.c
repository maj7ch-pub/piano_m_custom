#include "lumi_sensor.h"
#include "lumi_checks.h"
#include "lumi_f32.h"
#include "lumi_fix.h"

#include <float.h>
#include <stddef.h>

static int nonnegative_finite(float value)
{
    return value >= 0.0f && value <= FLT_MAX;
}

int lumi_sensor_reference_update(const uint16_t samples[LUMI_SENSOR_SAMPLES], float reference[3])
{
    float average[3], result[3];
    unsigned int i, lane;

    LUMI_REQUIRE(samples != NULL && reference != NULL, 0);
#ifndef LUMI_DEVICE
    for (i = 0; i < LUMI_SENSOR_SAMPLES; ++i)
        if (samples[i] > 4095) /* a 12-bit conversion: not on the device */
            return 0;
#endif
    for (lane = 0; lane < 3; ++lane)
        average[lane] = reference[lane];
#pragma clang loop unroll(full)
    for (i = 0; i < LUMI_SENSOR_SAMPLES; ++i) {
        lane = i % 3;
        average[lane] = average[lane] == 0.0f ? (float)samples[i] :
                        lumi_fma((float)samples[i], 0.5f, 0.5f * average[lane]);
    }
#pragma clang loop unroll(full)
    for (lane = 0; lane < 3; ++lane)
        result[lane] = average[lane] < 16.0f ? 0.0f :
                       22937.6f / average[lane] - 5.6f;
    for (lane = 0; lane < 3; ++lane)
        reference[lane] = result[lane];
    return 1;
}

int lumi_sensor_reference(const uint16_t samples[LUMI_SENSOR_SAMPLES], float out[3])
{
    float reference[3] = {0.0f, 0.0f, 0.0f};
    unsigned int lane;

    if (out == NULL || !lumi_sensor_reference_update(samples, reference))
        return 0;
    for (lane = 0; lane < 3; ++lane)
        out[lane] = reference[lane];
    return 1;
}

/* Compensate one side of a pair using the opposite sample and reference. */
static inline __attribute__((always_inline)) int compensate(float sample, float opposite, float reference, float *out)
{
    float difference, denominator, result;

    result = sample;
    if (reference != 0.0f) {
        difference = (sample - opposite) * 5.6f;
        denominator = lumi_fma(reference, 4096.0f, difference);
        result = denominator == 0.0f ? 0.0f :
                 lumi_fma(reference, sample, difference) * 4096.0f / denominator;
        if (result < 0.0f)
            result = 0.0f;
    }
    if (!nonnegative_finite(result))
        return 0;
    *out = result;
    return 1;
}

static float normalize(float signal, float correction)
{
    float denominator = 4095.0f - correction, result;

    if (denominator <= 0.0f)
        return 0.0f;
    result = signal * 4096.0f / denominator;
    if (result > 4095.0f)
        return 4095.0f;
    return result < 0.0f ? 0.0f : result;
}

/* Stock converts phase 2 with a saturating unsigned VCVT, then keeps the low
 * 16 bits; a side is present when those bits exceed 50.
 */
static uint16_t gate_bits(float value)
{
    if (!(value > 0.0f))
        return 0;
    /* One comparison either way: a reading of 65536 or more stays above the threshold. */
    if (LUMI_FIX_V2)
        return value >= 65536.0f ? 0xFFFFu : (uint16_t)(uint32_t)value;
    return value >= 4294967296.0f ? 0xFFFFu : (uint16_t)(uint32_t)value;
}

int lumi_sensor_decode(const lumi_sensor_frame *frame, const float reference[3],
                       lumi_sensor_pair out[LUMI_SENSOR_KEYS])
{
    lumi_sensor_pair result[LUMI_SENSOR_KEYS];
    float corrected[3][2], ref;
    uint16_t gate[2];
    unsigned int key, phase, side, slot;

    LUMI_REQUIRE(frame != NULL && reference != NULL && out != NULL, 0);
    for (phase = 0; phase < 3; ++phase) {
        if (!nonnegative_finite(reference[phase]))
            return 0;
#ifndef LUMI_DEVICE
        for (slot = 0; slot < LUMI_SENSOR_SAMPLES; ++slot)
            if (frame->sample[phase][slot] > 4095) /* a 12-bit conversion: not on the device */
                return 0;
#endif
    }
    for (key = 0; key < LUMI_SENSOR_KEYS; ++key) {
        slot = key * 2;
        ref = reference[key % 3]; /* observed ADC-channel group order 0,1,2 */
        /* Stock evaluates the gate phase first and skips both other phases
         * when neither side is present. Preserve that evaluation boundary.
         */
        for (side = 0; side < 2; ++side) {
            if (!compensate((float)frame->sample[2][slot + side],
                            (float)frame->sample[2][slot + (1 - side)],
                            ref, &corrected[2][side]))
                return 0;
            gate[side] = gate_bits(corrected[2][side]);
        }
#if LUMI_FIX_V7_V8_STATE
        result[key].later = (float)(gate[0] > gate[1] ? gate[0] : gate[1]);
#endif
        if (gate[0] <= 50 && gate[1] <= 50) {
            result[key].side[0] = result[key].side[1] = 0.0f;
            continue;
        }
        for (phase = 0; phase < 2; ++phase)
            for (side = 0; side < 2; ++side)
                if (!compensate((float)frame->sample[phase][slot + side],
                                (float)frame->sample[phase][slot + (1 - side)],
                                ref, &corrected[phase][side]))
                    return 0;
        for (side = 0; side < 2; ++side)
            result[key].side[side] = gate[side] <= 50 ? 0.0f :
                                     normalize(corrected[0][side], corrected[1][side]);
#if LUMI_FIX_V7_V8_STATE
        /* V7: the same force at phase 2, both sides, as phase 0's is made. */
        if (LUMI_FIX_V7) {
            float a = normalize(corrected[2][0], corrected[1][0]);
            float b = normalize(corrected[2][1], corrected[1][1]);

            result[key].later = a > b ? a : b;
        }
#endif
    }
    for (key = 0; key < LUMI_SENSOR_KEYS; ++key)
        out[key] = result[key];
    return 1;
}
