#include "lumi_keys.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void init(lumi_keys *engine, int fixed)
{
    lumi_keys_config config;
    const float reference[3] = {0, 0, 0};
    lumi_keys_config_defaults(&config);
    config.fixed_velocity = (uint8_t)fixed;
    config.fixed_velocity_value = 80;
    config.lift_sensitivity = 0;
    config.pressure = config.glide = 0; /* note-path tests: no bend or pressure output */
    assert(lumi_keys_init(engine, &config, reference) == LUMI_KEYS_OK);
}

static void init_defaults(lumi_keys *engine)
{
    lumi_keys_config config;
    const float reference[3] = {0, 0, 0};
    lumi_keys_config_defaults(&config);
    assert(lumi_keys_init(engine, &config, reference) == LUMI_KEYS_OK);
}

static unsigned int bend_of(const lumi_keys_event *event)
{
    return event->midi[1] | (unsigned int)event->midi[2] << 7;
}

static lumi_keys_result step(lumi_keys *engine, const lumi_sensor_pair *pairs)
{
    lumi_keys_result result;
    assert(lumi_keys_step_pairs(engine, pairs, 0, &result) == LUMI_KEYS_OK);
    assert(result.frame == engine->frame);
    return result;
}

static void attack(lumi_keys *engine, const lumi_sensor_pair *pairs, unsigned int count)
{
    unsigned int i;
    for (i = 0; i < 5; ++i)
        assert(step(engine, pairs).count == 0);
    assert(step(engine, pairs).count == count);
}

static void test_stock_curve(void)
{
    lumi_stock_velocity curve, saved;
    lumi_stock_velocity_result result;
    unsigned int key, sensitivity;
    int slope;

    assert(lumi_stock_velocity_init(&curve, 1));
    assert(lumi_stock_velocity_map(&curve, 267.8f, 27, &result));
    assert(result.mapped > 256.0f && result.mapped < 257.0f && result.byte == 1);
    assert(fabsf(result.trimmed_minimum - 19.34f) < 0.001f);
    assert(fabsf(result.trimmed_maximum - 283.2f) < 0.001f);
    for (key = 0; key < 24; ++key)
        for (sensitivity = 48; sensitivity <= 127; ++sensitivity)
            for (slope = -10; slope <= 1000; slope += 10) {
                assert(lumi_stock_velocity_init(&curve, key));
                assert(lumi_stock_velocity_map(&curve, (float)slope,
                                                (uint8_t)sensitivity, &result));
                assert(isfinite(result.mapped) && result.byte >= 1 && result.byte <= 127);
            }
    saved = curve;
    assert(!lumi_stock_velocity_map(&curve, NAN, 48, &result));
    assert(memcmp(&curve, &saved, sizeof curve) == 0);
    assert(!lumi_stock_velocity_map(&curve, 50, 128, &result));
    assert(!lumi_stock_velocity_init(&curve, 24));
}

static void test_attack_window_and_release(void)
{
    lumi_keys engine;
    lumi_keys_result result;
    lumi_sensor_pair pairs[24] = {{{0}}};
    unsigned int i;

    init(&engine, 1);
    pairs[1].side[0] = pairs[1].side[1] = 500;
    result = step(&engine, pairs);
    assert(result.count == 0 && engine.key[1].state == LUMI_KEYS_ATTACK);
    assert(engine.key[1].attack_count == 0 && engine.key[1].filter.estimate == 0);
    for (i = 0; i < 4; ++i) {
        result = step(&engine, pairs);
        assert(result.count == 0 && engine.key[1].attack_count == i + 1);
    }
    result = step(&engine, pairs);
    assert(result.count == 1 && engine.key[1].state == LUMI_KEYS_HELD);
    assert(fabsf(engine.key[1].first - 200) < 0.001f);
    assert(fabsf(engine.key[1].last - 5000.0f / 9) < 0.001f);
    assert(result.event[0].key == 1 && result.event[0].kind == LUMI_KEYS_NOTE_ON);
    assert(result.event[0].midi[0] == 0x90 && result.event[0].midi[1] == 49 &&
           result.event[0].midi[2] == 80);
    /* Even fixed-velocity strikes call the adaptive mapper at sensitivity 100. */
    assert(engine.key[1].held_ticks < 0);
    for (i = 0; i < 100; ++i)
        assert(step(&engine, pairs).count == 0);
    memset(pairs, 0, sizeof pairs);
    for (i = 1; i <= 48; ++i) {
        assert(step(&engine, pairs).count == 0);
        assert(engine.key[1].state == LUMI_KEYS_HELD && engine.key[1].quiet_count == i);
    }
    assert(step(&engine, pairs).count == 0);
    assert(engine.key[1].state == LUMI_KEYS_RELEASE_PENDING);
    result = step(&engine, pairs);
    assert(result.count == 1 && engine.key[1].state == LUMI_KEYS_IDLE);
    assert(result.event[0].midi[0] == 0x80 && result.event[0].midi[1] == 49 &&
           result.event[0].midi[2] == 0);
    for (i = 0; i < 60; ++i)
        assert(step(&engine, pairs).count == 0);
    init(&engine, 1);
    engine.key[1].curve.maximum = 20;
    pairs[1].side[0] = pairs[1].side[1] = 500;
    attack(&engine, pairs, 1);
    assert(engine.key[1].curve.maximum > 80); /* fixed mode still updates history */
}

static void test_abort_and_recontact(void)
{
    lumi_keys engine;
    lumi_sensor_pair pairs[24] = {{{0}}};
    unsigned int i;

    init(&engine, 0);
    pairs[0].side[0] = 0.02f;
    assert(step(&engine, pairs).count == 0);
    assert(engine.key[0].state == LUMI_KEYS_ATTACK); /* no invented 250-count threshold */
    pairs[0].side[0] = 0.009f;
    assert(step(&engine, pairs).count == 0);
    assert(engine.key[0].state == LUMI_KEYS_IDLE); /* both sides below .01 abort */
    pairs[0].side[0] = pairs[0].side[1] = 500;
    attack(&engine, pairs, 1);
    for (i = 0; i < 49; ++i) {
        lumi_sensor_pair empty[24] = {{{0}}};
        assert(step(&engine, empty).count == 0);
    }
    assert(engine.key[0].state == LUMI_KEYS_RELEASE_PENDING);
    assert(step(&engine, pairs).count == 0); /* pending release is cancelled in pass 1 */
    assert(engine.key[0].state == LUMI_KEYS_HELD && engine.key[0].quiet_count == 0);
    memset(pairs, 0, sizeof pairs);
    for (i = 0; i < 49; ++i)
        assert(step(&engine, pairs).count == 0);
    assert(step(&engine, pairs).count == 1);
    pairs[0].side[0] = pairs[0].side[1] = 500;
    attack(&engine, pairs, 1); /* a true release allows another strike */
}

static void test_order_note_base_and_config_change(void)
{
    lumi_keys engine;
    lumi_keys_result result;
    lumi_sensor_pair pairs[24];
    unsigned int i;

    init(&engine, 1);
    engine.config.channel = 10;
    engine.config.octave = -10;
    for (i = 0; i < 24; ++i)
        pairs[i].side[0] = pairs[i].side[1] = 300;
    for (i = 0; i < 5; ++i)
        assert(step(&engine, pairs).count == 0);
    result = step(&engine, pairs);
    assert(result.count == 24);
    for (i = 0; i < 24; ++i) {
        assert(result.event[i].key == i && result.event[i].midi[0] == 0x99);
        assert(result.event[i].midi[1] == i); /* base clamps to 0 BEFORE key addition */
    }
    engine.config.octave = 10;
    engine.config.channel = 3;
    memset(pairs, 0, sizeof pairs);
    for (i = 0; i < 49; ++i)
        assert(step(&engine, pairs).count == 0);
    result = step(&engine, pairs);
    for (i = 0; i < 24; ++i) {
        assert(result.event[i].midi[0] == 0x89 && result.event[i].midi[1] == i);
        pairs[i].side[0] = pairs[i].side[1] = 300;
    }
    for (i = 0; i < 5; ++i)
        assert(step(&engine, pairs).count == 0);
    result = step(&engine, pairs);
    for (i = 0; i < 24; ++i)
        assert(result.event[i].midi[0] == 0x92 && result.event[i].midi[1] == 127);
}

static void test_enabled_lift_and_atomic_failures(void)
{
    lumi_keys engine, saved;
    lumi_keys_result result, saved_result;
    lumi_sensor_pair pairs[24] = {{{0}}};
    const float refs[3] = {0, 0, 0};
    unsigned int i;

    init(&engine, 1);
    engine.config.lift_sensitivity = 127;
    engine.key[0].state = LUMI_KEYS_RELEASE_PENDING;
    engine.key[0].note = 60;
    engine.key[0].release_baseline = 0;
    result = step(&engine, pairs);
    assert(result.count == 1 && result.event[0].midi[2] == 1);
    engine.key[0].state = LUMI_KEYS_RELEASE_PENDING;
    engine.key[0].note = 60;
    engine.key[0].release_baseline = 1;
    result = step(&engine, pairs);
    assert(result.count == 1 && result.event[0].midi[2] == 127);
    for (i = 0; i < 3; ++i) {
        lumi_keys_config config = engine.config;
        config.midi_mode = (uint8_t)i; /* channel range, MPE zone, single channel */
        assert(lumi_keys_init(&saved, &config, refs) == LUMI_KEYS_OK);
    }
    memset(&result, 0x5a, sizeof result);
    saved_result = result;
    saved = engine;
    pairs[23].side[0] = NAN;
    assert(lumi_keys_step_pairs(&engine, pairs, 5, &result) == LUMI_KEYS_INVALID);
    assert(memcmp(&saved, &engine, sizeof saved) == 0);
    assert(memcmp(&saved_result, &result, sizeof result) == 0);
    pairs[23].side[0] = 0;
    engine.config.chord = 15; /* past stock's chord table */
    assert(lumi_keys_step_pairs(&engine, pairs, 5, &result) == LUMI_KEYS_UNSUPPORTED);
    engine.config.chord = 0;
    /* An error at key 23 must not commit a note produced earlier at key 0. */
    init(&engine, 0);
    pairs[0].side[0] = pairs[23].side[0] = 500;
    for (i = 0; i < 5; ++i)
        assert(step(&engine, pairs).count == 0);
    engine.key[23].curve.minimum = NAN;
    saved = engine;
    result = saved_result;
    assert(lumi_keys_step_pairs(&engine, pairs, 10, &result) == LUMI_KEYS_NUMERIC);
    assert(memcmp(&saved, &engine, sizeof saved) == 0);
    assert(memcmp(&saved_result, &result, sizeof result) == 0);
}

static void test_edge_holdoff_release_lpf_and_domain(void)
{
    lumi_keys engine;
    lumi_keys_config config;
    lumi_keys_result result;
    lumi_sensor_pair pairs[24] = {{{0}}};
    const float refs[3] = {0, 0, 0};
    unsigned int variant, i;

    for (variant = 7; variant <= 11; variant += 4) {
        init(&engine, 0);
        engine.config.board_variant = (uint8_t)variant;
        engine.key[0].release_baseline = 5;
        pairs[0].side[0] = pairs[0].side[1] = pairs[1].side[0] = pairs[1].side[1] = 4000;
        attack(&engine, pairs, 2);
        /* Stock clears +0xB8, not the +0xBC release LPF, when an attack starts. */
        assert(engine.key[0].release_baseline == 5);
        assert(engine.key[0].pressure_signal > 1800 && engine.key[1].held_ticks < 0);
        if (variant == 7) {
            assert(engine.key[0].held_ticks == 20);
            assert(engine.key[0].onset_pressure == engine.key[0].pressure_signal);
            assert(step(&engine, pairs).count == 0 && engine.key[0].held_ticks == 21);
        } else {
            assert(engine.key[0].held_ticks < 0 && engine.key[0].onset_pressure == 0);
        }
        memset(pairs, 0, sizeof pairs);
        for (i = 0; i < 49; ++i)
            assert(step(&engine, pairs).count == 0);
        result = step(&engine, pairs);
        assert(result.count == 2 && engine.key[0].onset_pressure == 0);
    }
    lumi_keys_config_defaults(&config);
    config.fixed_velocity_value = 0;
    assert(lumi_keys_init(&engine, &config, refs) == LUMI_KEYS_INVALID);
    lumi_keys_config_defaults(&config);
    config.board_variant = 8;
    assert(lumi_keys_init(&engine, &config, refs) == LUMI_KEYS_INVALID);
}

/* Strikes one key at 1500 and returns the strike frame's result. */
static lumi_keys_result strike_key(lumi_keys *engine, lumi_sensor_pair *pairs, unsigned int index)
{
    unsigned int i;
    pairs[index].side[0] = pairs[index].side[1] = 1500;
    for (i = 0; i < 5; ++i)
        assert(step(engine, pairs).count == 0); /* the other keys are still in holdoff */
    return step(engine, pairs);
}

static void test_strike_bend_owner_and_sounding_table(void)
{
    lumi_keys engine;
    lumi_keys_result result;
    lumi_sensor_pair pairs[24] = {{{0}}};
    const uint8_t order[4] = {5, 2, 20, 21};
    unsigned int i, j;

    init_defaults(&engine);
    assert(engine.sounding_count == 0 && engine.key[5].bend_sent == 0xFFFF);
    for (i = 0; i < 24; ++i)
        assert(engine.sounding_key[i] == 255 && engine.sounding_channel[i] == 255);
    assert(engine.key[1].pressure_calibration == 3500 && engine.key[2].pressure_calibration == 2400);
    result = strike_key(&engine, pairs, 5);
    /* The strike centres the channel's bend first, without recording it as sent. */
    assert(result.count == 2 && result.event[0].kind == LUMI_KEYS_PITCH_BEND);
    assert(result.event[0].midi[0] == 0xE0 && bend_of(&result.event[0]) == 0x2000);
    assert(result.event[1].kind == LUMI_KEYS_NOTE_ON && engine.key[5].bend_sent == 0xFFFF);
    assert(engine.sounding_count == 1 && engine.sounding_key[0] == 5 && engine.sounding_channel[0] == 0);
    engine.config.bend_owner = 4; /* never */
    assert(strike_key(&engine, pairs, 9).count == 1);
    engine.config.bend_owner = 3; /* lowest key on the channel */
    assert(strike_key(&engine, pairs, 2).count == 2);
    assert(strike_key(&engine, pairs, 20).count == 1);
    engine.config.bend_owner = 2; /* highest key on the channel */
    assert(strike_key(&engine, pairs, 21).count == 2);
    assert(engine.sounding_count == 5 && engine.sounding_key[1] == 9 && engine.sounding_key[4] == 21);
    /* A note leaving the middle of the table shifts the later entries down. */
    pairs[9].side[0] = pairs[9].side[1] = 0;
    for (i = 0; i < 60; ++i) {
        result = step(&engine, pairs);
        for (j = 0; j < result.count && result.event[j].kind != LUMI_KEYS_NOTE_OFF; ++j)
            ;
        if (j < result.count)
            break;
    }
    assert(i < 60 && result.event[j].key == 9 && engine.sounding_count == 4);
    for (i = 0; i < 4; ++i)
        assert(engine.sounding_key[i] == order[i] && engine.sounding_channel[i] == 0);
    assert(engine.sounding_key[4] == 255 && engine.sounding_channel[4] == 255);
    assert(engine.key[9].glide_window == 800 && engine.key[9].recentre_count == 100);
    assert(engine.key[9].glide_state == 0 && engine.key[9].contact == 0);
}

static void test_pressure_and_glide_output(void)
{
    lumi_keys engine;
    lumi_keys_result result;
    lumi_sensor_pair pairs[24] = {{{0}}};
    const lumi_key_state *key = &engine.key[5];
    unsigned int i, j, pressure_events = 0, bend_events = 0, last_pressure = 0, last_bend = 0;

    init_defaults(&engine);
    pairs[5].side[0] = pairs[5].side[1] = 1000;
    for (i = 0; i < 6; ++i)
        step(&engine, pairs);
    /* No pressure or bend output during the post-strike holdoff. */
    assert(key->state == LUMI_KEYS_HELD && key->held_ticks < 0);
    while (key->held_ticks < 0)
        assert(step(&engine, pairs).count == 0);
    assert(key->glide_state == 2 && key->recentre_count < 0);
    assert(key->onset_pressure > 1200 && key->pressure_reference == key->onset_pressure);
    /* Pressing harder raises poly pressure, sent at most every 3n+7+1 frames. */
    pairs[5].side[0] = pairs[5].side[1] = 1600;
    for (i = 0; i < 44; ++i) {
        result = step(&engine, pairs);
        for (j = 0; j < result.count; ++j) {
            const lumi_keys_event *event = &result.event[j];
            if (event->kind == LUMI_KEYS_POLY_PRESSURE) {
                assert(event->midi[0] == 0xA0 && event->midi[1] == key->note);
                last_pressure = event->midi[2];
                ++pressure_events;
            } else {
                assert(event->kind == LUMI_KEYS_PITCH_BEND && bend_of(event) == 0x2000);
            }
        }
    }
    assert(pressure_events >= 2 && pressure_events <= 4);
    assert(last_pressure > 64 && last_pressure == key->pressure_sent && key->bend_sent == 0x2000);
    /* Sliding across the key bends upward on the owner's channel. */
    pairs[5].side[0] = 1600 - 450;
    pairs[5].side[1] = 1600 + 450;
    for (i = 0; i < 150; ++i) {
        result = step(&engine, pairs);
        for (j = 0; j < result.count; ++j)
            if (result.event[j].kind == LUMI_KEYS_PITCH_BEND) {
                last_bend = bend_of(&result.event[j]);
                ++bend_events;
            }
    }
    assert(bend_events > 0 && last_bend > 0x2000 && last_bend == key->bend_sent && key->glide > 0);
    /* Channel-pressure modes send nothing in midi_mode 2 but track the sent value. */
    engine.config.aftertouch_mode = 1;
    pairs[5].side[0] = pairs[5].side[1] = 1100;
    for (i = 0; i < 44; ++i) {
        result = step(&engine, pairs);
        for (j = 0; j < result.count; ++j)
            assert(result.event[j].kind != LUMI_KEYS_POLY_PRESSURE);
    }
    assert(key->pressure < last_pressure && key->pressure_sent == key->pressure);
}

static void test_expression_capacity_and_domain(void)
{
    lumi_keys engine;
    lumi_keys_config config;
    lumi_keys_result result;
    lumi_sensor_pair pairs[24];
    const float refs[3] = {0, 0, 0};
    unsigned int i;

    init_defaults(&engine);
    for (i = 0; i < 24; ++i)
        pairs[i].side[0] = pairs[i].side[1] = 300;
    for (i = 0; i < 5; ++i)
        assert(step(&engine, pairs).count == 0);
    /* Each strike is the latest on the channel, so each centres the bend. */
    result = step(&engine, pairs);
    assert(result.count == 48 && result.count <= LUMI_KEYS_MAX_EVENTS);
    for (i = 0; i < 24; ++i) {
        assert(result.event[2 * i].kind == LUMI_KEYS_PITCH_BEND && result.event[2 * i].key == i);
        assert(result.event[2 * i + 1].kind == LUMI_KEYS_NOTE_ON);
        assert(engine.sounding_key[i] == i);
    }
    assert(engine.sounding_count == 24);
    for (i = 0; i < 14; ++i) {
        lumi_keys_config_defaults(&config);
        switch (i) {
        case 0: config.pressure = 2; break;
        case 1: config.glide = 2; break;
        case 2: config.pressure_sensitivity = 128; break;
        case 3: config.aftertouch_mode = 6; break;
        case 4: config.bend_range = 97; break;
        case 5: config.glide_semitones = 0; break;
        case 6: config.glide_semitones = 13; break;
        case 7: config.bend_owner = 5; break;
        case 8: config.midi_mode = 3; break;
        case 9: config.channel_end = 0; break;
        case 10: config.channel_end = 17; break;
        case 11: config.mpe_members = 0; break;
        case 12: config.mpe_members = 16; break;
        default: config.mpe_zone = 2; break;
        }
        assert(lumi_keys_init(&engine, &config, refs) == LUMI_KEYS_INVALID);
    }
    lumi_keys_config_defaults(&config);
    config.bend_range = 0; /* stock treats a zero range as 1 */
    assert(lumi_keys_init(&engine, &config, refs) == LUMI_KEYS_OK);
}

/* Lifts one key and runs frames until it is idle; returns the final frame's result. */
static lumi_keys_result release_key(lumi_keys *engine, lumi_sensor_pair *pairs, unsigned int index)
{
    lumi_keys_result result = {0};
    unsigned int i;
    pairs[index].side[0] = pairs[index].side[1] = 0;
    for (i = 0; i < 60 && engine->key[index].state != LUMI_KEYS_IDLE; ++i)
        result = step(engine, pairs);
    assert(engine->key[index].state == LUMI_KEYS_IDLE);
    return result;
}

/* Presses at 1000 through the holdoff, then harder, so that the pressure byte rises. */
static void press_harder(lumi_keys *engine, lumi_sensor_pair *pairs, unsigned int index, unsigned int frames)
{
    unsigned int i;
    pairs[index].side[0] = pairs[index].side[1] = 1000;
    while (engine->key[index].state != LUMI_KEYS_HELD || engine->key[index].held_ticks < 0)
        step(engine, pairs);
    pairs[index].side[0] = pairs[index].side[1] = 1600;
    for (i = 0; i < frames; ++i)
        step(engine, pairs);
}

/* Strikes a key with pressure and glide off; returns the zero-based channel of its note-on. */
static unsigned int strike_channel(lumi_keys *engine, lumi_sensor_pair *pairs, unsigned int index)
{
    lumi_keys_result result = strike_key(engine, pairs, index);
    assert(result.count == 1 && result.event[0].kind == LUMI_KEYS_NOTE_ON && result.event[0].key == index);
    assert(engine->key[index].channel == (result.event[0].midi[0] & 15u));
    return result.event[0].midi[0] & 15u;
}

static void test_channel_allocation(void)
{
    lumi_keys engine;
    lumi_sensor_pair pairs[24] = {{{0}}};
    unsigned int i;
    uint8_t note;

    /* Boot state, then an MPE lower zone of 15: the next free channel after the last. */
    init(&engine, 1);
    assert(engine.channels.lo == 1 && engine.channels.hi == 15 && engine.channels.last == 15);
    assert(engine.channels.released[0] == 255 && engine.channels.released[1] == 0);
    engine.config.midi_mode = 1;
    for (i = 0; i < 3; ++i)
        assert(strike_channel(&engine, pairs, i) == 1 + i);
    /* A free channel that released this note is preferred over the next one. */
    note = engine.key[1].note;
    release_key(&engine, pairs, 1);
    assert(engine.channels.count[2] == 0 && engine.channels.released[2] == note);
    for (i = 0; i < 100; ++i)
        assert(step(&engine, pairs).count == 0);
    assert(strike_channel(&engine, pairs, 1) == 2 && strike_channel(&engine, pairs, 4) == 4);

    /* Two channels: steal the first with the fewest notes, less one for a nearby
     * released note, plus five for having released this note.
     */
    memset(pairs, 0, sizeof pairs);
    init(&engine, 1);
    engine.config.midi_mode = 1;
    engine.config.mpe_members = 2;
    assert(strike_channel(&engine, pairs, 0) == 1 && strike_channel(&engine, pairs, 1) == 2);
    assert(strike_channel(&engine, pairs, 2) == 1 && strike_channel(&engine, pairs, 3) == 2);
    note = engine.key[0].note;
    engine.channels.released[2] = (uint8_t)(note + 7); /* key 4 is 3 below it */
    assert(strike_channel(&engine, pairs, 4) == 2 && engine.channels.count[2] == 3);
    engine.channels.released[1] = (uint8_t)(note + 5); /* key 5's own note */
    assert(strike_channel(&engine, pairs, 5) == 2 && engine.channels.count[1] == 2);

    /* Upper zone of 5: zero-based channels 10..14. */
    memset(pairs, 0, sizeof pairs);
    init(&engine, 1);
    engine.config.midi_mode = 1;
    engine.config.mpe_zone = 1;
    engine.config.mpe_members = 5;
    assert(strike_channel(&engine, pairs, 0) == 10 && strike_channel(&engine, pairs, 1) == 11);
    assert(engine.channels.lo == 10 && engine.channels.hi == 14);

    /* Mode 0 over channels 3..6, round robin, then the first of the fewest. */
    memset(pairs, 0, sizeof pairs);
    init(&engine, 1);
    engine.config.midi_mode = 0;
    engine.config.channel = 3;
    engine.config.channel_end = 6;
    for (i = 0; i < 5; ++i)
        assert(strike_channel(&engine, pairs, i) == 2 + i % 4);

    /* A range ending below its start: every note on the start channel, counted. */
    memset(pairs, 0, sizeof pairs);
    init(&engine, 1);
    engine.config.midi_mode = 0;
    engine.config.channel = 9;
    engine.config.channel_end = 4;
    assert(strike_channel(&engine, pairs, 0) == 8 && strike_channel(&engine, pairs, 1) == 8);
    assert(engine.channels.count[8] == 2 && engine.channels.lo == 8 && engine.channels.hi == 3);

    /* Mode 2: the single channel, still counted. */
    memset(pairs, 0, sizeof pairs);
    init(&engine, 1);
    assert(strike_channel(&engine, pairs, 0) == 0);
    assert(engine.channels.count[0] == 1 && engine.channels.last == 0);
}

/* Keys 2 and 7 on one channel, pressed harder: the keys (bit per key) that sent
 * their channel's pressure.
 */
static unsigned int channel_pressure_keys(unsigned int midi_mode, unsigned int rule)
{
    lumi_keys engine;
    lumi_keys_result result;
    lumi_sensor_pair pairs[24] = {{{0}}};
    unsigned int i, j, senders = 0;

    init_defaults(&engine);
    engine.config.midi_mode = (uint8_t)midi_mode;
    engine.config.channel_end = 1;
    engine.config.aftertouch_mode = (uint8_t)rule;
    pairs[2].side[0] = pairs[2].side[1] = pairs[7].side[0] = pairs[7].side[1] = 1000;
    while (engine.key[2].state != LUMI_KEYS_HELD || engine.key[2].held_ticks < 0 ||
           engine.key[7].held_ticks < 0)
        step(&engine, pairs);
    pairs[2].side[0] = pairs[2].side[1] = pairs[7].side[0] = pairs[7].side[1] = 1600;
    for (i = 0; i < 44; ++i) {
        result = step(&engine, pairs);
        for (j = 0; j < result.count; ++j) {
            const lumi_keys_event *event = &result.event[j];
            assert(event->kind != LUMI_KEYS_POLY_PRESSURE);
            if (event->kind == LUMI_KEYS_CHANNEL_PRESSURE && event->key < 24) {
                assert(event->midi[0] == 0xD0 && event->midi[1] == engine.key[event->key].pressure_sent);
                senders |= 1u << event->key;
            }
        }
    }
    assert(engine.key[2].pressure_sent == engine.key[2].pressure);
    assert(engine.key[7].pressure_sent == engine.key[7].pressure);
    return senders;
}

static void test_held_channel_pressure(void)
{
    assert(channel_pressure_keys(0, 1) == 1u << 7); /* the latest struck */
    assert(channel_pressure_keys(0, 2) == 1u << 7); /* the highest key */
    assert(channel_pressure_keys(0, 3) == 1u << 2); /* the lowest key */
    assert(channel_pressure_keys(0, 4) == 0);
    assert(channel_pressure_keys(2, 1) == 0); /* single channel: the frame's pressure instead */
}

static void test_key_handlers(void)
{
    lumi_keys engine;
    lumi_keys_config config;
    lumi_keys_result result;
    lumi_sensor_pair pairs[24] = {{{0}}};
    const float refs[3] = {0, 0, 0};
    const lumi_key_state *key = &engine.key[5];
    unsigned int i, presses = 0;

    /* LittleFoot: a strike callback instead of the note, with no note, channel
     * or sounding entry.
     */
    lumi_keys_config_defaults(&config);
    config.key_handler = LUMI_KEYS_HANDLER_LITTLEFOOT;
    assert(lumi_keys_init(&engine, &config, refs) == LUMI_KEYS_OK);
    result = strike_key(&engine, pairs, 5);
    assert(result.count == 1 && result.event[0].kind == LUMI_KEYS_KEY_STRIKE && result.event[0].key == 5);
    assert(result.event[0].value[0] == 0 && result.event[0].value[1] == key->velocity);
    assert(result.event[0].midi[0] == 0 && key->note == 255 && engine.sounding_count == 0);
    /* After the holdoff, a press and a move callback every 20 held frames. */
    while (key->held_ticks < 0)
        assert(step(&engine, pairs).count == 0);
    for (i = 0; i < 100; ++i) {
        result = step(&engine, pairs);
        assert(result.count == 0 || result.count == 2);
        if (result.count == 0)
            continue;
        assert(result.event[0].kind == LUMI_KEYS_KEY_PRESS && result.event[1].kind == LUMI_KEYS_KEY_MOVE);
        assert(result.event[0].value[0] == key->pressure && result.event[0].value[1] == key->velocity);
        assert(result.event[1].value[0] == 0x2000 && result.event[1].value[1] == key->pressure);
        assert(key->held_ticks == 0);
        ++presses;
    }
    assert(presses == 5 && engine.littlefoot_pressure[5] == key->pressure);
    result = release_key(&engine, pairs, 5);
    assert(result.count == 1 && result.event[0].kind == LUMI_KEYS_KEY_LIFT);
    assert(result.event[0].value[0] == 0 && result.event[0].value[1] >= 1);
    /* Key 0's pressure byte is never written for LittleFoot. */
    press_harder(&engine, pairs, 0, 40);
    assert(engine.key[0].pressure > 0 && engine.littlefoot_pressure[0] == 0);
    release_key(&engine, pairs, 0);

    /* Handler changes between frames: a note struck under a default handler
     * still ends as a note-off; a key struck under LittleFoot ends as a
     * note-off for note 255 & 127 on its last channel.
     */
    init(&engine, 1);
    assert(strike_key(&engine, pairs, 7).event[0].kind == LUMI_KEYS_NOTE_ON);
    engine.config.key_handler = LUMI_KEYS_HANDLER_LITTLEFOOT;
    result = release_key(&engine, pairs, 7);
    assert(result.count == 1 && result.event[0].kind == LUMI_KEYS_NOTE_OFF && result.event[0].midi[1] == 55);
    assert(strike_key(&engine, pairs, 7).event[0].kind == LUMI_KEYS_KEY_STRIKE);
    engine.config.key_handler = LUMI_KEYS_HANDLER_APP_DEFAULT;
    result = release_key(&engine, pairs, 7);
    assert(result.count == 1 && result.event[0].kind == LUMI_KEYS_NOTE_OFF);
    assert(result.event[0].midi[0] == 0x80 && result.event[0].midi[1] == 127);

    /* The app-chosen default adds the highest pressure byte as channel pressure
     * every frame, in aftertouch modes other than 0 and 4.
     */
    lumi_keys_config_defaults(&config);
    config.key_handler = LUMI_KEYS_HANDLER_APP_DEFAULT;
    config.aftertouch_mode = 2;
    config.channel = 3;
    assert(lumi_keys_init(&engine, &config, refs) == LUMI_KEYS_OK);
    result = step(&engine, pairs);
    assert(result.count == 1 && result.event[0].kind == LUMI_KEYS_CHANNEL_PRESSURE);
    assert(result.event[0].key == LUMI_KEYS_NO_KEY && result.event[0].midi[0] == 0xD2);
    assert(result.event[0].midi[1] == 0 && result.event[0].midi[2] == 0);
    press_harder(&engine, pairs, 5, 40);
    result = step(&engine, pairs);
    assert(result.count >= 1 && result.event[result.count - 1].kind == LUMI_KEYS_CHANNEL_PRESSURE);
    assert(key->pressure > 0 && result.event[result.count - 1].midi[1] == key->pressure);
    engine.config.aftertouch_mode = 4;
    result = step(&engine, pairs);
    for (i = 0; i < result.count; ++i)
        assert(result.event[i].kind != LUMI_KEYS_CHANNEL_PRESSURE);
    config.key_handler = 3;
    assert(lumi_keys_init(&engine, &config, refs) == LUMI_KEYS_INVALID);
}

static void test_raw_frame_path(void)
{
    lumi_keys engine;
    lumi_keys_result result;
    lumi_sensor_frame frame = {{{0}}};
    unsigned int i;

    init(&engine, 1);
    frame.sample[0][2] = frame.sample[0][3] = 500;
    frame.sample[2][2] = frame.sample[2][3] = 100;
    for (i = 0; i < 6; ++i) {
        assert(lumi_keys_step(&engine, &frame, 1234 + i, &result) == LUMI_KEYS_OK);
        assert(result.count == (i == 5 ? 1u : 0u));
        assert(result.timestamp_us == 1234 + i);
    }
    assert(result.event[0].midi[1] == 49 && result.event[0].midi[2] == 80);
    frame.sample[1][47] = 4096;
    assert(lumi_keys_step(&engine, &frame, 0, &result) == LUMI_KEYS_INVALID);
    assert(engine.frame == 6);
}

int main(void)
{
    test_stock_curve();
    test_attack_window_and_release();
    test_abort_and_recontact();
    test_order_note_base_and_config_change();
    test_enabled_lift_and_atomic_failures();
    test_edge_holdoff_release_lpf_and_domain();
    test_strike_bend_owner_and_sounding_table();
    test_pressure_and_glide_output();
    test_expression_capacity_and_domain();
    test_channel_allocation();
    test_held_channel_pressure();
    test_key_handlers();
    test_raw_frame_path();
    puts("lumi_keys: connected raw-frame notes, stock curve, attack/release, rollback, "
         "held-key expression, channel allocation and key handlers passed");
    return 0;
}
