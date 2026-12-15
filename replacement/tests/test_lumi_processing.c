#include "lumi_expression.h"
#include "lumi_sensor.h"
#include "lumi_velocity.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static const lumi_expression_config app_config = {1, 127, 1, 127, 0, 8192, 10, 10, 16};

static void near(float actual, double expected)
{
    assert(fabs((double)actual - expected) < 0.01);
}

static void test_reference(void)
{
    uint16_t startup[48];
    float reference[3], saved[3];
    unsigned int i;

    for (i = 0; i < 48; ++i)
        startup[i] = (uint16_t)(1024 + (i % 3) * 512);
    assert(lumi_sensor_reference(startup, reference));
    for (i = 0; i < 3; ++i)
        near(reference[i], 22937.6 / (1024 + i * 512) - 5.6);
    memcpy(saved, reference, sizeof saved);
    startup[47] = 65535; /* ADC-startup sentinel is not a valid measurement */
    assert(!lumi_sensor_reference(startup, reference));
    assert(memcmp(reference, saved, sizeof saved) == 0);
    memset(startup, 0, sizeof startup);
    assert(lumi_sensor_reference(startup, reference));
    assert(reference[0] == 0 && reference[1] == 0 && reference[2] == 0);
    assert(!lumi_sensor_reference(NULL, reference));
}

static double compensate_reference(double a, double b, double r)
{
    double d = 5.6 * (a - b), result;
    if (r == 0)
        return a;
    result = (d + r * a) * 4096 / (d + r * 4096);
    return result < 0 ? 0 : result;
}

static void test_sensor_frames(void)
{
    static const uint16_t wrap[][4] = {
        /* key, phase-2 side 0, phase-2 side 1, side 0 present */
        {0, 16, 3860, 1},   /* at least 2^32: saturates, low bits 0xFFFF */
        {1, 206, 4035, 0},  /* 2^31..2^32, low bits 0 (unsigned, not signed) */
        {4, 0, 3829, 1},    /* 2^31..2^32, low bits 48128 */
        {2, 1124, 3597, 0}, /* below 2^31, low bits 0 */
        {5, 916, 3389, 1},  /* below 2^31, low bits 17408 */
    };
    lumi_sensor_frame frame;
    lumi_sensor_pair out[24], saved[24];
    float reference[3] = {1, 2, 3};
    uint16_t startup[48];
    unsigned int key, side, phase, slot, i;
    double a, b, expected;

    for (key = 0; key < 24; ++key) {
        slot = key * 2;
        frame.sample[0][slot] = (uint16_t)(500 + key * 20);
        frame.sample[0][slot + 1] = (uint16_t)(400 + key * 20);
        frame.sample[1][slot] = 300;
        frame.sample[1][slot + 1] = 200;
        frame.sample[2][slot] = frame.sample[2][slot + 1] = 100;
    }
    assert(lumi_sensor_decode(&frame, reference, out));
    for (key = 0; key < 24; ++key)
        for (side = 0; side < 2; ++side) {
            slot = key * 2;
            a = compensate_reference(frame.sample[0][slot + side],
                                     frame.sample[0][slot + (1 - side)], reference[key % 3]);
            b = compensate_reference(frame.sample[1][slot + side],
                                     frame.sample[1][slot + (1 - side)], reference[key % 3]);
            expected = a * 4096 / (4095 - b);
            near(out[key].side[side], expected);
        }
    /* Zero references bypass compensation; gate is per side, <=50 is off. */
    reference[0] = reference[1] = reference[2] = 0;
    frame.sample[2][0] = 50;
    frame.sample[2][1] = 51;
    frame.sample[1][2] = 4095; /* zero/negative normalization denominator */
    assert(lumi_sensor_decode(&frame, reference, out));
    assert(out[0].side[0] == 0 && out[0].side[1] > 0 && out[1].side[0] == 0);
    /* Saturation and silence, all 24 pairs. */
    for (phase = 0; phase < 3; ++phase)
        for (slot = 0; slot < 48; ++slot)
            frame.sample[phase][slot] = phase == 1 ? 4000 : 1000;
    assert(lumi_sensor_decode(&frame, reference, out));
    for (key = 0; key < 24; ++key)
        assert(out[key].side[0] == 4095 && out[key].side[1] == 4095);
    memset(&frame, 0, sizeof frame);
    assert(lumi_sensor_decode(&frame, reference, out));
    for (key = 0; key < 24; ++key)
        assert(out[key].side[0] == 0 && out[key].side[1] == 0);
    memcpy(saved, out, sizeof saved);
    frame.sample[2][47] = 4096;
    assert(!lumi_sensor_decode(&frame, reference, out));
    assert(memcmp(saved, out, sizeof saved) == 0);
    frame.sample[2][47] = 0;
    reference[1] = NAN;
    assert(!lumi_sensor_decode(&frame, reference, out));
    reference[1] = INFINITY;
    assert(!lumi_sensor_decode(&frame, reference, out));
    reference[1] = -1;
    assert(!lumi_sensor_decode(&frame, reference, out));
    /* Gate-off skips otherwise unsupported arithmetic in the other phases,
     * matching the binary's evaluation order. This is a synthetic boundary
     * fixture, not a physically acquired electrical reference.
     */
    reference[0] = reference[1] = reference[2] = 1.0e38f;
    for (slot = 0; slot < 48; ++slot)
        frame.sample[0][slot] = 4000;
    assert(lumi_sensor_decode(&frame, reference, out));
    for (key = 0; key < 24; ++key)
        assert(out[key].side[0] == 0 && out[key].side[1] == 0);
    /* Lane averages 2113, 2117 and 2554 put the phase-2 denominator just below
     * zero. Stock keeps the low 16 bits of the saturated unsigned reading, so
     * a huge reading can still turn its side off; the other side stays on.
     */
    for (i = 0; i < 48; ++i)
        startup[i] = (uint16_t)(i % 3 == 0 ? 2113 : i % 3 == 1 ? 2117 : 2554);
    assert(lumi_sensor_reference(startup, reference));
    memset(&frame, 0, sizeof frame);
    for (i = 0; i < sizeof wrap / sizeof wrap[0]; ++i) {
        slot = wrap[i][0] * 2u;
        frame.sample[0][slot] = frame.sample[0][slot + 1] = 1000;
        frame.sample[2][slot] = wrap[i][1];
        frame.sample[2][slot + 1] = wrap[i][2];
    }
    assert(lumi_sensor_decode(&frame, reference, out));
    for (i = 0; i < sizeof wrap / sizeof wrap[0]; ++i) {
        key = wrap[i][0];
        assert((out[key].side[0] > 0) == (wrap[i][3] != 0) && out[key].side[1] > 0);
    }
}

static void test_app_maps(void)
{
    lumi_expression mapping;
    lumi_expression_config config = app_config;
    unsigned int input, lower, upper, previous;

    assert(lumi_expression_init(&mapping, &config));
    assert(lumi_expression_velocity(&mapping, 1) == 1);
    assert(lumi_expression_velocity(&mapping, 127) == 127);
    assert(lumi_expression_pressure(&mapping, 1) == 0);
    assert(lumi_expression_pressure(&mapping, 127) == 126); /* app reciprocal truncation */
    assert(lumi_expression_bend(&mapping, 8192) == 8192);
    assert(lumi_expression_bend(&mapping, 7680) == 0);
    assert(lumi_expression_bend(&mapping, 8704) == 16383);
    for (lower = 0; lower < 127; ++lower)
        for (upper = lower + 1; upper <= 127; ++upper) {
            config.velocity_min = config.pressure_min = (uint16_t)lower;
            config.velocity_max = config.pressure_max = (uint16_t)upper;
            assert(lumi_expression_init(&mapping, &config));
            previous = 0;
            for (input = 0; input < 128; ++input) {
                unsigned int velocity = lumi_expression_velocity(&mapping, (uint8_t)input);
                unsigned int pressure = lumi_expression_pressure(&mapping, (uint8_t)input);
                assert(velocity >= previous && velocity >= 1 && velocity <= 127);
                assert(pressure <= 127);
                previous = velocity;
            }
        }
    /* A one-unit pitch range must not overflow a 32-bit intermediate. */
    config = app_config;
    config.bend_min = 100;
    config.bend_max = 101;
    assert(lumi_expression_init(&mapping, &config));
    previous = 0;
    for (input = 0; input < 16384; ++input) {
        unsigned int bend = lumi_expression_bend(&mapping, (uint16_t)input);
        assert(bend >= previous && bend <= 16383);
        previous = bend;
    }
    config.pressure_min = config.pressure_max;
    assert(!lumi_expression_init(&mapping, &config));
    assert(mapping.config.bend_max == 101); /* failed init left mapping alone */
    config = app_config;
    config.pressure_throttle = 0;
    assert(!lumi_expression_init(&mapping, &config));
    config.pressure_throttle = 25;
    assert(!lumi_expression_init(&mapping, &config));
    config = app_config;
    config.pitch_range = 97;
    assert(!lumi_expression_init(&mapping, &config));
}

static void test_slew(void)
{
    lumi_expression mapping;
    lumi_expression_config config = app_config;
    uint32_t pressure = 0, bend = 8192u << 8, previous_pressure_rate = UINT32_MAX;
    uint32_t previous_bend_rate = UINT32_MAX, i;

    for (i = 1; i <= 24; ++i) {
        config.pressure_throttle = config.bend_throttle = (uint16_t)i;
        assert(lumi_expression_init(&mapping, &config));
        assert(mapping.pressure_rate_q8 <= previous_pressure_rate);
        assert(mapping.bend_rate_q8 <= previous_bend_rate);
        previous_pressure_rate = mapping.pressure_rate_q8;
        previous_bend_rate = mapping.bend_rate_q8;
    }
    config = app_config;
    assert(lumi_expression_init(&mapping, &config));
    assert(lumi_expression_slew_q8(0, 127, mapping.pressure_rate_q8, 0) == 0);
    for (i = 0; i < 50; ++i) {
        pressure = lumi_expression_slew_q8(pressure, 127, mapping.pressure_rate_q8, 1);
        bend = lumi_expression_slew_q8(bend, 0, mapping.bend_rate_q8, 1);
    }
    assert(pressure == lumi_expression_slew_q8(0, 127, mapping.pressure_rate_q8, 50));
    assert(bend == lumi_expression_slew_q8(8192u << 8, 0, mapping.bend_rate_q8, 50));
    assert(lumi_expression_slew_q8(0, 127, UINT32_MAX, UINT32_MAX) == 127u << 8);
    assert(lumi_expression_slew_q8(127u << 8, 0, UINT32_MAX, UINT32_MAX) == 0);
    assert(lumi_expression_slew_q8(UINT32_MAX, UINT16_MAX, UINT32_MAX, 1) == 16383u << 8);
}

static void test_pre_curve_velocity(void)
{
    lumi_velocity_filter filter;
    lumi_velocity_features features;
    lumi_sensor_pair pair = {{500.0f, 100.0f}};
    float signal, first = 0, last = 0;
    unsigned int i;

    lumi_velocity_filter_reset(&filter);
    for (i = 0; i < 5; ++i) {
        assert(lumi_velocity_filter_step(&filter, &pair, &signal));
        /* Constant measurement 1000, prior variance 2 / noise 8. */
        near(signal, 1000.0 * (i + 1) / (i + 5));
        if (i == 0)
            first = signal;
        last = signal;
    }
    assert(lumi_velocity_measure(first, last, 4, 0, &features));
    near(features.delta, last - first);
    near(features.units_per_frame, (last - first) / 4);
    assert(features.elapsed_us == 0 && features.units_per_second == 0);
    assert(lumi_velocity_measure(first, last, 4, 2000, &features));
    near(features.units_per_second / 1000, (last - first) / 2);
    assert(lumi_velocity_measure(last, first, 4, 2000, &features));
    assert(features.delta < 0); /* keep the sign; no premature clipping */
    assert(!lumi_velocity_measure(0, 100, 0, 0, &features));
    assert(!lumi_velocity_measure(NAN, 100, 4, 0, &features));
    signal = -1;
    pair.side[1] = INFINITY;
    assert(!lumi_velocity_filter_step(&filter, &pair, &signal));
    assert(signal == -1 && filter.estimate == last);
}

int main(void)
{
    test_reference();
    test_sensor_frames();
    test_app_maps();
    test_slew();
    test_pre_curve_velocity();
    puts("sensor / expression / velocity: frames, mappings, slew and pre-curve features passed");
    return 0;
}
