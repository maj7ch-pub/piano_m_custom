/* The owner's velocity and release choices from the raw-1 capture (docs/fixes/v2-1.md), built
 * with the fixes on: V6 one fixed range, V7 the attack's greatest force from both readings of
 * each frame, V8 a sounding note held while phase 2 reads above 10.
 */
#include "lumi_keys.h"
#include "lumi_sensor.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static lumi_keys engine;
static lumi_sensor_pair pairs[24];

static void start_at(uint8_t sensitivity)
{
    const float reference[3] = {0, 0, 0};
    lumi_keys_config config;

    lumi_keys_config_defaults(&config);
    config.fixed_velocity = 0;
    config.velocity_sensitivity = sensitivity;
    config.lift_sensitivity = 0;
    config.pressure = config.glide = 0;
    memset(pairs, 0, sizeof pairs);
    assert(lumi_keys_init(&engine, &config, reference) == LUMI_KEYS_OK);
}

static void start(void)
{
    start_at(48); /* the Block's sensitivity */
}

static lumi_keys_result step(void)
{
    lumi_keys_result result;

    assert(lumi_keys_step_pairs(&engine, pairs, 0, &result) == LUMI_KEYS_OK);
    return result;
}

static const lumi_keys_event *find(const lumi_keys_result *result, unsigned int key, int kind)
{
    unsigned int i;

    for (i = 0; i < result->count; ++i)
        if (result->event[i].key == key && result->event[i].kind == kind)
            return &result->event[i];
    return NULL;
}

static void set(unsigned int key, float side0, float side1, float later)
{
    pairs[key].side[0] = side0;
    pairs[key].side[1] = side1;
    pairs[key].later = later;
}

/* Six frames of attack, c0..c5, each frame's phase 0 sides and phase 2 force; then the
 * velocity of the note-on that the sixth sends. */
static unsigned int attack(unsigned int key, const float side[6], const float later[6])
{
    unsigned int i, velocity = 0;

    assert(engine.key[key].state == LUMI_KEYS_IDLE);
    for (i = 0; i < 6; ++i) {
        lumi_keys_result result;
        const lumi_keys_event *on;

        set(key, side[i], side[i], later[i]);
        result = step();
        on = find(&result, key, LUMI_KEYS_NOTE_ON);
        assert((on != NULL) == (i == 5));
        if (on != NULL)
            velocity = on->midi[2];
    }
    assert(engine.key[key].state == LUMI_KEYS_HELD);
    return velocity;
}

/* Lifts the key, with phase 2 reading `later`; the frames until its note-off. */
static unsigned int lift(unsigned int key, float later)
{
    unsigned int frames = 0;

    set(key, 0, 0, later);
    for (;;) {
        lumi_keys_result result = step();

        ++frames;
        if (find(&result, key, LUMI_KEYS_NOTE_OFF) != NULL)
            break;
        assert(frames < 1000);
    }
    assert(engine.key[key].state == LUMI_KEYS_IDLE);
    return frames;
}

static unsigned int flat(unsigned int key, float force)
{
    const float side[6] = {force, force, force, force, force, force};
    const float later[6] = {force, force, force, force, force, force};

    return attack(key, side, later);
}

static void test_v7_decode_phase_2(void)
{
    lumi_sensor_frame frame;
    lumi_sensor_pair out[24];
    const float reference[3] = {0, 0, 0};

    memset(&frame, 0, sizeof frame);
    /* Key 0: both sides present; phase 2's force is phase 0's, made from phase 2. */
    frame.sample[0][0] = 1000;
    frame.sample[0][1] = 800;
    frame.sample[1][0] = frame.sample[1][1] = 300;
    frame.sample[2][0] = 2000;
    frame.sample[2][1] = 1500;
    /* Key 1: below the gate: no sides, phase 2's larger reading. */
    frame.sample[0][2] = frame.sample[0][3] = 900;
    frame.sample[2][2] = 30;
    frame.sample[2][3] = 20;
    /* Key 2: one side present; the other side's phase 0 is not, its phase 2 is still read. */
    frame.sample[0][4] = frame.sample[0][5] = 900;
    frame.sample[2][4] = 20;
    frame.sample[2][5] = 60;
    assert(lumi_sensor_decode(&frame, reference, out));
    assert(out[0].side[0] == 1000.0f * 4096.0f / (4095.0f - 300.0f));
    assert(out[0].side[1] == 800.0f * 4096.0f / (4095.0f - 300.0f));
    assert(out[0].later == 2000.0f * 4096.0f / (4095.0f - 300.0f));
    assert(out[1].side[0] == 0.0f && out[1].side[1] == 0.0f && out[1].later == 30.0f);
    assert(out[2].side[0] == 0.0f && out[2].side[1] == 900.0f * 4096.0f / 4095.0f);
    assert(out[2].later == 60.0f * 4096.0f / 4095.0f);
    /* Nothing pressed: phase 2's reading, 0. */
    assert(out[3].side[0] == 0.0f && out[3].side[1] == 0.0f && out[3].later == 0.0f);
}

static void test_v7_attack_peak(void)
{
    const float low[6] = {500, 500, 500, 500, 500, 500};
    const float peak_later[6] = {500, 500, 500, 1500, 500, 500};
    const float peak_side[6] = {500, 500, 1500, 500, 500, 500};
    const float peak_first[6] = {1500, 500, 500, 500, 500, 500};
    unsigned int even, from_later, from_side, from_first, quiet;

    start();
    even = flat(2, 1500);
    assert(engine.key[2].velocity_diagnostic.slope == 1500.0f * 0.168f);
    assert(lift(2, 0) > 0);
    /* The greatest force decides, whichever frame and phase it is in. */
    from_later = attack(2, low, peak_later);
    assert(lift(2, 0) > 0);
    from_side = attack(2, peak_side, low);
    assert(lift(2, 0) > 0);
    from_first = attack(2, peak_first, low);
    assert(lift(2, 0) > 0);
    assert(from_later == even && from_side == even && from_first == even);
    /* A force after the strike's frame does not count. */
    quiet = flat(2, 500);
    assert(quiet < even);
    set(2, 3000, 3000, 3000);
    (void)step();
    assert(engine.key[2].velocity == quiet);
    assert(lift(2, 0) > 0);
}

static void test_v6_fixed_range(void)
{
    lumi_stock_velocity before = {0};
    unsigned int fresh, after_hard, s, k;
    int16_t fresh_ticks;

    /* Velocity 1 up to 59.9 counts (V13: 57.9), 127 from 2,102.5 (V11 and V12: 2,684, V13:
     * 2,673) and beyond the range, at every sensitivity. */
    for (s = 0; s <= 127; ++s) {
        start_at((uint8_t)s);
        assert(flat(2, LUMI_FIX_V13 ? 57.8f : 59.8f) == 1);
        assert(lift(2, 0) > 0);
        assert(flat(2, LUMI_FIX_V11 ? 2684.0f : 2102.6f) == 127);
        assert(lift(2, 0) > 0);
        assert(flat(2, 4095) == 127);
        assert(lift(2, 0) > 0);
    }
    /* And on every key, with its own shapes (V11, V12: its curve), at the Block's sensitivity. */
    start();
    for (k = 0; k < 24; ++k) {
        assert(flat(k, 51) == 1);
        assert(lift(k, 0) > 0);
        assert(flat(k, LUMI_FIX_V13 ? 3374.0f : LUMI_FIX_V12 ? 2816.0f :
                         LUMI_FIX_V11 ? 2689.0f : 2102.6f) == 127);
        assert(lift(k, 0) > 0);
    }
    /* Nothing carries over: the same strike, fresh or after the hardest and the softest. */
    start();
    before = engine.key[4].curve;
    fresh = flat(4, 700);
    fresh_ticks = engine.key[4].held_ticks;
    assert(fresh > 1 && fresh < 127);
    assert(lift(4, 0) > 0);
    assert(flat(4, 4000) == 127);
    assert(lift(4, 0) > 0);
    assert(flat(4, 52) == 1);
    assert(lift(4, 0) > 0);
    after_hard = flat(4, 700);
    assert(after_hard == fresh && engine.key[4].held_ticks == fresh_ticks);
    assert(memcmp(&engine.key[4].curve, &before, sizeof before) == 0);
    assert(lift(4, 0) > 0);
    /* Stock's shapes stay: a black key's upper shape puts it higher than a white one (V11: the
     * black keys' curve). */
    assert(flat(1, 700) > fresh);
    assert(lift(1, 0) > 0);
}

#if LUMI_FIX_V11
/* Where velocity 2 to 127 start, as lumi_keys.c's tables have them: white, black. */
#if LUMI_FIX_V12
/* V12: at the black keys' 4 and 25, as their 2 and 23 share a count with the next. */
static const float v11_white[] = {63, 85, 107, 176, 1662, 2306, 2684};
static const unsigned int v11_white_at[] = {2, 23, 40, 60, 90, 110, 127};
static const float v11_black[] = {60, 78, 89, 127, 899, 2108, 2816};
static const unsigned int v11_black_at[] = {4, 25, 40, 60, 90, 110, 127};
/* The velocities skipped at whole counts: black keys (key 1), white keys (key 2). */
static const unsigned int v11_skipped[] = {9, 1};
#elif LUMI_FIX_V13
/* V13: V11's from 23 to 110, the owner's ends. */
static const float v11_white[] = {58, 120, 251, 533, 1973, 2191, 2673};
static const unsigned int v11_white_at[] = {2, 23, 40, 60, 90, 110, 127};
static const float v11_black[] = {75, 118, 209, 351, 1605, 1878, 3373};
#define v11_black_at v11_white_at
static const unsigned int v11_skipped[] = {0, 0};
#else
static const float v11_white[] = {63, 120, 251, 533, 1973, 2191, 2684};
static const unsigned int v11_white_at[] = {2, 23, 40, 60, 90, 110, 127};
static const float v11_black[] = {72, 118, 209, 351, 1605, 1878, 2689};
#define v11_black_at v11_white_at
static const unsigned int v11_skipped[] = {0, 0};
#endif

static void test_v11_curves(void)
{
    unsigned int i, k, v, previous, louder, softer, s, skipped;

    start();
    /* Each curve's starts, from both sides, and on which keys: 0 and 23 take the white keys'. */
    for (i = 0; i < sizeof v11_white / sizeof v11_white[0]; ++i)
        for (k = 0; k < 24; ++k) {
            const int black = (0x54Au >> (k % 12)) & 1u;
            const float at = black ? v11_black[i] : v11_white[i];
            const unsigned int velocity = black ? v11_black_at[i] : v11_white_at[i];

            assert(flat(k, at) == velocity);
            assert(lift(k, 0) > 0);
            assert(flat(k, at - 0.25f) == velocity - 1);
            assert(lift(k, 0) > 0);
        }
    /* Every velocity is reached, one step at a time, on both curves; V12 skips one where two
     * starts share a count, and only there. */
    for (k = 1; k <= 2; ++k) {
        previous = 1;
        skipped = 0;
        for (i = 51; i <= 3400; ++i) {
            v = flat(k, (float)i);
            assert(v == previous || v == previous + 1 || (LUMI_FIX_V12 && v == previous + 2));
            skipped += v == previous + 2;
            previous = v;
            assert(lift(k, 0) > 0);
        }
        assert(previous == 127 && skipped == v11_skipped[k - 1]);
    }
#if LUMI_FIX_V13
    /* The owner's end strikes (v2-3-raw-block-extremes-1.txt): the loudest C and C sharp give
     * 127, the softest 1. */
    assert(flat(12, 2673.96f) == 127 && lift(12, 0) > 0);
    assert(flat(12, 57.04f) == 1 && lift(12, 0) > 0);
    assert(flat(13, 3373.65f) == 127 && lift(13, 0) > 0);
    assert(flat(1, 74.04f) == 1 && lift(1, 0) > 0);
#endif
    /* The fixed velocity setting still decides alone. */
    engine.config.fixed_velocity = 1;
    engine.config.fixed_velocity_value = 77;
    assert(flat(3, 300) == 77);
    assert(lift(3, 0) > 0);
    /* Another sensitivity bends the curve as stock bends its map: louder above 48, softer
     * below, the ends kept, and the order of the velocities. */
    for (s = 0; s <= 127; s += 127) {
        start_at((uint8_t)s);
        previous = 1;
        for (i = 51; i <= 3400; i += 7) {
            v = flat(2, (float)i);
            assert(v >= previous);
            previous = v;
            assert(lift(2, 0) > 0);
        }
        assert(previous == 127);
    }
    start_at(127);
    louder = flat(2, v11_white[3]); /* 60 at 48 */
    assert(lift(2, 0) > 0);
    start_at(0);
    softer = flat(2, v11_white[3]);
    assert(lift(2, 0) > 0);
    assert(softer < 60 && louder > 60);
}
#endif

#if LUMI_FIX_V14
/* The curve as real numbers: two quadratics, 0 -> 0, mark -> 64, 127 -> 127, slope 1 at the mark. */
static double v14_real(double v, double m)
{
    double u = 127.0 - v, n = 127.0 - m;

    if (v < m)
        return v * (128.0 - m) / m + v * v * (m - 64.0) / (m * m);
    return 127.0 - (u * (126.0 - n) / n + u * u * (n - 63.0) / (n * n));
}

static void test_v14_curve(void)
{
    unsigned int m, v, previous, out, k, strike, on_curve;
    lumi_keys_result result;
    const lumi_keys_event *event;

    /* Every mark and velocity: outside 1..126 and at 64 the velocity itself; else 1..127,
     * rising, 64 at the mark and 127 at 127, the real curve rounded to the nearest (1 below),
     * and on one side of the straight line: softer with the mark above 64, louder below. */
    for (m = 0; m <= 255; ++m) {
        previous = 1;
        for (v = 1; v <= 127; ++v) {
            out = lumi_keys_velocity_curve((uint8_t)v, (uint8_t)m);
            if (m < 1 || m > 126 || m == 64) {
                assert(out == v);
                continue;
            }
            assert(out >= 1 && out <= 127 && out >= previous);
            assert(v != m || out == 64);
            assert(v != 127 || out == 127);
            {
                const double real = v14_real((double)v, (double)m), off = (double)out - real;

                assert(out == 1 ? real < 1.5 : off <= 0.5 + 1e-9 && off >= -0.5 - 1e-9);
            }
            assert(m > 64 ? out <= v : out >= v);
            previous = out;
        }
    }
    /* The extreme marks the program sets, from its keys 1 and 22, and a soft and a loud one. */
    assert(lumi_keys_velocity_curve(5, 5) == 64 && lumi_keys_velocity_curve(121, 121) == 64);
    assert(lumi_keys_velocity_curve(1, 121) == 1 && lumi_keys_velocity_curve(126, 5) == 127);
    assert(lumi_keys_velocity_curve(64, 80) < 64 && lumi_keys_velocity_curve(64, 48) > 64);

    /* In the engine: the note-on and the program's strike carry the bent velocity, the
     * diagnostic V13's; the fixed velocity is not bent. */
    start();
    strike = flat(2, v11_white[3]);
    assert(strike == 60 && lift(2, 0) > 0);
    for (m = 0; m <= 127; ++m) {
        engine.config.velocity_mark = (uint8_t)m;
        on_curve = lumi_keys_velocity_curve(60, (uint8_t)m);
        assert(flat(2, v11_white[3]) == on_curve);
        assert(engine.key[2].velocity == on_curve && engine.key[2].velocity_diagnostic.mapped == 60.0f);
        assert(lift(2, 0) > 0);
    }
    engine.config.velocity_mark = 100;
    for (k = 0; k < 24; ++k) {
        assert(flat(k, 51) == 1 && lift(k, 0) > 0);
        assert(flat(k, 3374.0f) == 127 && lift(k, 0) > 0);
    }
    engine.config.key_handler = LUMI_KEYS_HANDLER_LITTLEFOOT;
    set(2, v11_white[3], v11_white[3], v11_white[3]);
    for (k = 0, event = NULL; k < 6 && event == NULL; ++k) {
        result = step();
        event = find(&result, 2, LUMI_KEYS_KEY_STRIKE);
    }
    assert(event != NULL && event->value[1] == lumi_keys_velocity_curve(60, 100));
    assert(event->mapped_velocity == 60.0f);
    engine.config.key_handler = LUMI_KEYS_HANDLER_DEFAULT;
    start();
    engine.config.velocity_mark = 100;
    engine.config.fixed_velocity = 1;
    engine.config.fixed_velocity_value = 77;
    assert(flat(3, 300) == 77 && lift(3, 0) > 0);
}
#endif

static void test_v8_hold(void)
{
    unsigned int stock, at_10, i;
    lumi_keys_result result;

    start();
    (void)flat(5, 800);
    stock = lift(5, 0);
    assert(stock == 50); /* 49 quiet frames, then the pending frame */
    /* 10 is quiet, as 0 is. */
    (void)flat(5, 800);
    at_10 = lift(5, 10.0f);
    assert(at_10 == stock);
    /* Above 10 the note holds, and sends nothing. */
    (void)flat(5, 800);
    set(5, 0, 0, 10.5f);
    for (i = 0; i < 500; ++i) {
        result = step();
        assert(result.count == 0);
    }
    assert(engine.key[5].state == LUMI_KEYS_HELD && engine.key[5].quiet_count == 0);
    assert(lift(5, 0) == stock);
    /* A reading above 10 within the 49 frames starts the count again, also when pending. */
    (void)flat(5, 800);
    set(5, 0, 0, 0);
    for (i = 0; i < 49; ++i)
        assert(step().count == 0);
    assert(engine.key[5].state == LUMI_KEYS_RELEASE_PENDING);
    set(5, 0, 0, 25);
    assert(step().count == 0);
    assert(engine.key[5].state == LUMI_KEYS_HELD && engine.key[5].quiet_count == 0);
    assert(lift(5, 0) == stock);
    /* A key that is not sounding: phase 2 alone strikes nothing. */
    set(6, 0, 0, 50);
    for (i = 0; i < 100; ++i)
        assert(step().count == 0);
    assert(engine.key[6].state == LUMI_KEYS_IDLE);
}

int main(void)
{
    test_v7_decode_phase_2();
    test_v7_attack_peak();
    test_v6_fixed_range();
    test_v8_hold();
#if LUMI_FIX_V12
    test_v11_curves();
    puts("fix_velocity: V6 V7 V8 V11 V12 pass");
#elif LUMI_FIX_V14
    test_v11_curves();
    test_v14_curve();
    puts("fix_velocity: V6 V7 V8 V11 V13 V14 pass");
#elif LUMI_FIX_V13
    test_v11_curves();
    puts("fix_velocity: V6 V7 V8 V11 V13 pass");
#elif LUMI_FIX_V11
    test_v11_curves();
    puts("fix_velocity: V6 V7 V8 V11 pass");
#else
    puts("fix_velocity: V6 V7 V8 pass");
#endif
    return 0;
}
