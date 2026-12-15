/* The key path's fixes of stock's bugs (docs/fixes/keys.md), built with the fixes on: for
 * each, the faulty input's new result and a well-formed neighbour that keeps stock's.
 */
#include "lumi_chord.h"
#include "lumi_keys.h"
#include "lumi_midi_out.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* ---- the key engine ---- */

static lumi_keys engine;
static lumi_sensor_pair pairs[24];

static void start(const lumi_keys_config *config)
{
    const float reference[3] = {0, 0, 0};

    memset(pairs, 0, sizeof pairs);
    assert(lumi_keys_init(&engine, config, reference) == LUMI_KEYS_OK);
}

/* Notes only: a fixed velocity, no pressure, no glide. */
static void start_notes(lumi_keys_config *config)
{
    lumi_keys_config_defaults(config);
    config->fixed_velocity = 1;
    config->fixed_velocity_value = 80;
    config->lift_sensitivity = 0;
    config->pressure = config->glide = 0;
    start(config);
}

static lumi_keys_result step(void)
{
    lumi_keys_result result;

    assert(lumi_keys_step_pairs(&engine, pairs, 0, &result) == LUMI_KEYS_OK);
    return result;
}

/* The first event of the kind for the key in the result, or NULL. */
static const lumi_keys_event *find(const lumi_keys_result *result, unsigned int key, int kind)
{
    unsigned int i;

    for (i = 0; i < result->count; ++i)
        if (result->event[i].key == key && result->event[i].kind == kind)
            return &result->event[i];
    return NULL;
}

static unsigned int bend_of(const lumi_keys_event *event)
{
    return event->midi[1] | (unsigned int)event->midi[2] << 7;
}

/* Presses the key until it is held; returns the frame of its strike. */
static lumi_keys_result strike(unsigned int index)
{
    lumi_keys_result result;

    pairs[index].side[0] = pairs[index].side[1] = 1000;
    do
        result = step();
    while (engine.key[index].state != LUMI_KEYS_HELD);
    return result;
}

static void through_holdoff(unsigned int index)
{
    while (engine.key[index].held_ticks < 0)
        (void)step();
}

/* Lifts the key; returns the frame in which it became idle. */
static lumi_keys_result release(unsigned int index)
{
    lumi_keys_result result;

    pairs[index].side[0] = pairs[index].side[1] = 0;
    do
        result = step();
    while (engine.key[index].state != LUMI_KEYS_IDLE);
    return result;
}

static void slide(unsigned int index)
{
    pairs[index].side[0] = 1600 - 450;
    pairs[index].side[1] = 1600 + 450;
}

static void test_v1_velocity_clamped(void)
{
    lumi_stock_velocity curve;
    lumi_stock_velocity_result result;

    /* Stock: a mapped 256.4 is velocity 1. */
    assert(lumi_stock_velocity_init(&curve, 1));
    assert(lumi_stock_velocity_map(&curve, 267.8f, 27, &result));
    assert(result.mapped > 256.0f && result.mapped < 257.0f && result.byte == 127);
    /* Within the range: the mapped value's whole part, as before. */
    assert(lumi_stock_velocity_init(&curve, 1));
    assert(lumi_stock_velocity_map(&curve, 100.0f, 64, &result));
    assert(result.mapped >= 1.0f && result.mapped < 128.0f && result.byte == (uint8_t)result.mapped);
}

static void test_v2_gate_saturates(void)
{
    lumi_sensor_frame frame;
    lumi_sensor_pair out[24];
    uint16_t startup[48];
    float reference[3];
    unsigned int i;

    /* STOCK_QUIRKS V2's case: the compensation denominator just above zero, a reading of
     * about 2.0e9 whose low 16 bits are 0. Stock turns the side off. */
    for (i = 0; i < 48; ++i)
        startup[i] = 2554;
    assert(lumi_sensor_reference(startup, reference));
    memset(&frame, 0, sizeof frame);
    frame.sample[0][0] = frame.sample[0][1] = 1000;
    frame.sample[1][0] = frame.sample[1][1] = 300;
    frame.sample[2][0] = 1124;
    frame.sample[2][1] = 3597;
    /* Key 1: an ordinary press; key 2: below the gate. */
    frame.sample[0][2] = frame.sample[0][3] = 1000;
    frame.sample[1][2] = frame.sample[1][3] = 300;
    frame.sample[2][2] = frame.sample[2][3] = 100;
    frame.sample[0][4] = frame.sample[0][5] = 1000;
    frame.sample[2][4] = frame.sample[2][5] = 20;
    assert(lumi_sensor_decode(&frame, reference, out));
    assert(out[0].side[0] > 0 && out[0].side[1] > 0);
    assert(out[1].side[0] > 0 && out[1].side[1] > 0);
    assert(out[2].side[0] == 0 && out[2].side[1] == 0);
}

static void test_h4_strike_bend_recorded(void)
{
    lumi_keys_config config;
    lumi_keys_result result;
    unsigned int i, bends = 0;

    lumi_keys_config_defaults(&config);
    start(&config);
    result = strike(5);
    assert(result.count == 2 && result.event[0].kind == LUMI_KEYS_PITCH_BEND);
    assert(bend_of(&result.event[0]) == 0x2000 && engine.key[5].bend_sent == 0x2000);
    /* Stock sends the centre again after the holdoff. */
    through_holdoff(5);
    for (i = 0; i < 60; ++i) {
        result = step();
        assert(find(&result, 5, LUMI_KEYS_PITCH_BEND) == NULL);
    }
    /* A real bend is sent as before. */
    slide(5);
    for (i = 0; i < 150; ++i) {
        result = step();
        if (find(&result, 5, LUMI_KEYS_PITCH_BEND) != NULL) {
            assert(bend_of(find(&result, 5, LUMI_KEYS_PITCH_BEND)) == engine.key[5].bend_sent);
            ++bends;
        }
    }
    assert(bends > 0 && engine.key[5].bend_sent > 0x2000);
}

static void test_h5_new_owner_sends_its_bend(void)
{
    lumi_keys_config config;
    lumi_keys_result result;
    const lumi_keys_event *event;
    unsigned int i, sent = 0;

    /* One channel, the latest strike owns its bend: key 9 takes it from key 5. */
    lumi_keys_config_defaults(&config);
    start(&config);
    (void)strike(5);
    through_holdoff(5);
    result = strike(9);
    assert(find(&result, 9, LUMI_KEYS_PITCH_BEND) != NULL);
    through_holdoff(9);
    /* Key 5 slides without owning the bend: nothing is sent, and nothing recorded. */
    slide(5);
    for (i = 0; i < 150; ++i) {
        result = step();
        assert(find(&result, 5, LUMI_KEYS_PITCH_BEND) == NULL);
    }
    assert(engine.key[5].glide > 0 && engine.key[5].bend_sent == 0x2000);
    /* Key 9 lifts: key 5 owns the bend and sends its own. Stock sends nothing. */
    result = release(9);
    for (i = 0; i < 60 && !sent; ++i) {
        if ((event = find(&result, 5, LUMI_KEYS_PITCH_BEND)) != NULL)
            sent = bend_of(event);
        result = step();
    }
    assert(sent > 0x2000 && sent == engine.key[5].bend_sent);

    /* An owner that bent before it lost the bend sends it again when it has it back. */
    start(&config);
    (void)strike(5);
    through_holdoff(5);
    slide(5);
    for (i = 0; i < 150; ++i)
        (void)step();
    assert(engine.key[5].bend_sent > 0x2000);
    (void)strike(9);
    result = release(9);
    for (i = 0, sent = 0; i < 60 && !sent; ++i) {
        if ((event = find(&result, 5, LUMI_KEYS_PITCH_BEND)) != NULL)
            sent = bend_of(event);
        result = step();
    }
    assert(sent > 0x2000);
    /* A lone key that keeps the bend sends nothing more while it does not move. */
    for (i = 0; i < 60; ++i) {
        result = step();
        assert(find(&result, 5, LUMI_KEYS_PITCH_BEND) == NULL ||
               bend_of(find(&result, 5, LUMI_KEYS_PITCH_BEND)) != sent);
        if (find(&result, 5, LUMI_KEYS_PITCH_BEND) != NULL)
            sent = bend_of(find(&result, 5, LUMI_KEYS_PITCH_BEND));
    }
}

static void test_key_l1_no_note_255(void)
{
    lumi_keys_config config;
    lumi_keys_result result;
    unsigned int i;

    /* Struck under the LittleFoot handler, held and lifted under a default one. */
    lumi_keys_config_defaults(&config);
    config.key_handler = LUMI_KEYS_HANDLER_LITTLEFOOT;
    start(&config);
    result = strike(7);
    assert(result.count == 1 && result.event[0].kind == LUMI_KEYS_KEY_STRIKE);
    through_holdoff(7);
    engine.config.key_handler = LUMI_KEYS_HANDLER_DEFAULT;
    pairs[7].side[0] = pairs[7].side[1] = 1600;
    for (i = 0; i < 60; ++i)
        assert(step().count == 0); /* stock: poly pressure for note 127 */
    assert(engine.key[7].pressure > 0);
    assert(release(7).count == 0); /* stock: a note-off for note 127 */
    assert(engine.channels.count[0] == 0 && engine.channels.released[0] == 255);

    /* A note struck under a default handler still ends as a note under LittleFoot's. */
    start_notes(&config);
    assert(strike(7).event[0].kind == LUMI_KEYS_NOTE_ON);
    engine.config.key_handler = LUMI_KEYS_HANDLER_LITTLEFOOT;
    result = release(7);
    assert(result.count == 1 && result.event[0].kind == LUMI_KEYS_NOTE_OFF && result.event[0].midi[1] == 55);
    /* And a LittleFoot key ends as a lift. */
    assert(strike(7).event[0].kind == LUMI_KEYS_KEY_STRIKE);
    result = release(7);
    assert(result.count == 1 && result.event[0].kind == LUMI_KEYS_KEY_LIFT);
}

static void test_key_l2_frame_pressure_on_change(void)
{
    lumi_keys_config config;
    lumi_keys_result result;
    const lumi_keys_event *event;
    unsigned int i, last = 0, events = 0;

    lumi_keys_config_defaults(&config);
    config.key_handler = LUMI_KEYS_HANDLER_APP_DEFAULT;
    config.aftertouch_mode = 2;
    config.channel = 3;
    start(&config);
    /* Once at first, then not again while nothing is pressed. Stock: every frame. */
    result = step();
    assert(result.count == 1 && result.event[0].kind == LUMI_KEYS_CHANNEL_PRESSURE);
    assert(result.event[0].key == LUMI_KEYS_NO_KEY && result.event[0].midi[0] == 0xD2);
    assert(result.event[0].midi[1] == 0);
    for (i = 0; i < 10; ++i)
        assert(step().count == 0);
    /* A held key's pressure, each value once. */
    (void)strike(5);
    through_holdoff(5);
    pairs[5].side[0] = pairs[5].side[1] = 1600;
    for (i = 0; i < 80; ++i) {
        result = step();
        if ((event = find(&result, LUMI_KEYS_NO_KEY, LUMI_KEYS_CHANNEL_PRESSURE)) != NULL) {
            assert(event->midi[1] != last && event->midi[1] == engine.key[5].pressure);
            last = event->midi[1];
            ++events;
        }
    }
    assert(events >= 2 && events < 80 && last > 0 && last == engine.key[5].pressure);
    /* The key lifts: its pressure no longer counts. Stock keeps sending it. */
    result = release(5);
    event = find(&result, LUMI_KEYS_NO_KEY, LUMI_KEYS_CHANNEL_PRESSURE);
    assert(event != NULL && event->midi[1] == 0);
    for (i = 0; i < 10; ++i)
        assert(step().count == 0);
}

static void test_key_l3_key_0_pressure_byte(void)
{
    lumi_keys_config config;
    unsigned int i;

    lumi_keys_config_defaults(&config);
    start(&config);
    (void)strike(0);
    (void)strike(5);
    through_holdoff(0);
    through_holdoff(5);
    pairs[0].side[0] = pairs[0].side[1] = pairs[5].side[0] = pairs[5].side[1] = 1600;
    for (i = 0; i < 40; ++i)
        (void)step();
    assert(engine.key[0].pressure > 0 && engine.littlefoot_pressure[0] == engine.key[0].pressure);
    assert(engine.key[5].pressure > 0 && engine.littlefoot_pressure[5] == engine.key[5].pressure);
}

static void test_m1_stolen_channel_note_off(void)
{
    lumi_keys_config config;
    lumi_keys_result result;

    /* An MPE zone of two channels and three keys: the third takes the first one's. */
    start_notes(&config);
    engine.config.midi_mode = 1;
    engine.config.mpe_members = 2;
    assert(strike(0).event[0].midi[0] == 0x91 && strike(1).event[0].midi[0] == 0x92);
    result = strike(2);
    assert(result.count == 2);
    assert(result.event[0].kind == LUMI_KEYS_NOTE_OFF && result.event[0].key == 0);
    assert(result.event[0].midi[0] == 0x81 && result.event[0].midi[1] == 48 && result.event[0].midi[2] == 0);
    assert(result.event[1].kind == LUMI_KEYS_NOTE_ON && result.event[1].key == 2);
    assert(result.event[1].midi[0] == 0x91 && result.event[1].midi[1] == 50);
    assert(engine.channels.count[1] == 1 && engine.channels.released[1] == 48);
    assert(engine.sounding_count == 2 && engine.sounding_key[0] == 1 && engine.sounding_key[1] == 2);
    /* The key whose note ended lifts without another note-off. */
    assert(release(0).count == 0 && engine.channels.count[1] == 1);
    result = release(2);
    assert(result.count == 1 && result.event[0].kind == LUMI_KEYS_NOTE_OFF && result.event[0].midi[1] == 50);
    assert(engine.channels.count[1] == 0);

    /* A key whose note ended lifts silently under a LittleFoot handler too: the program
     * never saw it struck, so it gets no keyLift. */
    start_notes(&config);
    engine.config.midi_mode = 1;
    engine.config.mpe_members = 2;
    (void)strike(0);
    (void)strike(1);
    assert(strike(2).event[0].kind == LUMI_KEYS_NOTE_OFF);
    engine.config.key_handler = LUMI_KEYS_HANDLER_LITTLEFOOT;
    assert(release(0).count == 0);
    result = release(1);
    assert(result.count == 1 && result.event[0].kind == LUMI_KEYS_NOTE_OFF && result.event[0].midi[1] == 49);
    /* The key struck again, now under the program's handler, ends as a lift. */
    assert(strike(0).event[0].kind == LUMI_KEYS_KEY_STRIKE);
    result = release(0);
    assert(result.count == 1 && result.event[0].kind == LUMI_KEYS_KEY_LIFT);

    /* The single channel is shared, not taken: no note ends. */
    start_notes(&config);
    assert(strike(0).count == 1 && strike(1).count == 1);
    result = strike(2);
    assert(result.count == 1 && result.event[0].kind == LUMI_KEYS_NOTE_ON && engine.sounding_count == 3);
}

/* Keys 0, 1 and 2 held in a mode that leaves them one channel: they share it, as stock's (the
 * owner, 2026-11-26): each strike a note-on there and nothing else, each lift its own note-off. */
static void one_channel(uint8_t mode, uint8_t channel, uint8_t end, uint8_t members, uint8_t zone,
                        uint8_t on)
{
    lumi_keys_config config;
    lumi_keys_result result;
    unsigned int i;

    start_notes(&config);
    engine.config.midi_mode = mode;
    engine.config.channel = channel;
    engine.config.channel_end = end;
    engine.config.mpe_members = members;
    engine.config.mpe_zone = zone;
    for (i = 0; i < 3; ++i) {
        result = strike(i);
        assert(result.count == 1 && result.event[0].kind == LUMI_KEYS_NOTE_ON);
        assert(result.event[0].midi[0] == on && result.event[0].midi[1] == 48 + i);
    }
    assert(engine.sounding_count == 3 && engine.channels.count[on & 15] == 3);
    for (i = 0; i < 3; ++i) {
        result = release(i);
        assert(result.count == 1 && result.event[0].kind == LUMI_KEYS_NOTE_OFF);
        assert(result.event[0].midi[0] == (on ^ 0x10) && result.event[0].midi[1] == 48 + i);
    }
    assert(engine.channels.count[on & 15] == 0);
}

static void test_m1_one_channel_shared(void)
{
    one_channel(0, 3, 3, 15, 0, 0x92); /* a channel range of one */
    one_channel(0, 6, 2, 15, 0, 0x95); /* a reversed range: its start (M3) */
    one_channel(1, 1, 16, 1, 0, 0x91); /* MPE with one member channel, the lower zone */
    one_channel(1, 1, 16, 1, 1, 0x9E); /* and the upper */
}

/* The neighbour of a range of one, a range of two: the third key takes the first one's
 * channel, whose note ends first. */
static void test_m1_two_channels_taken(void)
{
    lumi_keys_config config;
    lumi_keys_result result;

    start_notes(&config);
    engine.config.midi_mode = 0;
    engine.config.channel = 3;
    engine.config.channel_end = 4;
    assert(strike(0).event[0].midi[0] == 0x92 && strike(1).event[0].midi[0] == 0x93);
    result = strike(2);
    assert(result.count == 2 && result.event[0].kind == LUMI_KEYS_NOTE_OFF && result.event[0].key == 0);
    assert(result.event[0].midi[0] == 0x82 && result.event[0].midi[1] == 48 && result.event[0].midi[2] == 0);
    assert(result.event[1].kind == LUMI_KEYS_NOTE_ON && result.event[1].key == 2);
    assert(result.event[1].midi[0] == 0x92 && result.event[1].midi[1] == 50);
    assert(engine.channels.count[2] == 1 && engine.sounding_count == 2);
}

static void test_config_clamped(void)
{
    lumi_keys_config config;
    lumi_keys_result result;

    /* A setting outside its range no longer stops the frame; a chord id is not the key
     * engine's to refuse (C5). */
    start_notes(&config);
    engine.config.channel = 0;
    engine.config.bend_owner = 9;
    engine.config.transpose = 40;
    engine.config.chord = 200;
    engine.config.board_variant = 3;
    assert(lumi_keys_step_pairs(&engine, pairs, 0, &result) == LUMI_KEYS_OK);
    assert(engine.config.channel == 1 && engine.config.bend_owner == 4 && engine.config.transpose == 11);
    assert(engine.config.chord == 200 && engine.config.board_variant == 3);
    result = strike(0);
    assert(result.count == 1 && result.event[0].midi[0] == 0x90 && result.event[0].midi[1] == 59);
    /* A setting inside its range is left alone. */
    engine.config.channel = 16;
    engine.config.transpose = -11;
    (void)step();
    assert(engine.config.channel == 16 && engine.config.transpose == -11);
}

/* ---- the chord router ---- */

static lumi_chord router;
static lumi_chord_config chords;

static void chord_reset(int chord, int scale, int key, int transpose)
{
    lumi_chord_init(&router);
    lumi_chord_config_defaults(&chords);
    chords.chord = chord;
    chords.scale = scale;
    chords.key = key;
    chords.transpose = transpose;
}

/* Sends one note and checks the notes that come out against the text, if one is given. */
static void chord_send(unsigned int status, unsigned int channel, unsigned int note, const char *expected)
{
    lumi_chord_output out;
    char text[64] = "";
    size_t used = 0;
    unsigned int i;

    assert(lumi_chord_note(&router, &chords, (uint8_t)status, (uint8_t)channel, (uint8_t)note, 100, &out) ==
           LUMI_KEYS_OK);
    for (i = 0; i < out.count; ++i)
        if (out.midi[i][0] == (status | channel))
            used += (size_t)snprintf(text + used, sizeof text - used, used ? " %u" : "%u", out.midi[i][1]);
    if (expected != NULL && strcmp(text, expected) != 0) {
        fprintf(stderr, "sent \"%s\", expected \"%s\"\n", text, expected);
        assert(0);
    }
}

static void test_c1_c2_note_off_ends_what_sounds(void)
{
    /* C1. Stock ends 28 32 37. */
    chord_reset(3, 3, 3, 0);
    chord_send(0x90, 0, 28, "28 32 36");
    chord_send(0x80, 0, 28, "28 32 36");
    assert(router.slot[0].channel == 255 && router.slot[0].note == 255);
    /* C2: a transpose change while held. Stock ends 62 65 68 72. */
    chord_reset(7, 0, 0, 0);
    chord_send(0x90, 0, 62, "62 65 69 72");
    chords.transpose = 1;
    chords.scale = 18;
    chord_send(0x80, 0, 62, "62 65 69 72");
    /* Where stock's note-off was right it is unchanged. */
    chord_reset(3, 0, 0, 0);
    chord_send(0x90, 0, 62, "62 65 69");
    chord_send(0x80, 0, 62, "62 65 69");
    chord_reset(1, 0, 0, 0);
    chord_send(0x90, 0, 120, "120");
    chord_send(0x80, 0, 120, "120");
}

static void test_c3_repeated_note_on(void)
{
    unsigned int i;

    /* One slot for both note-ons; the note-off ends it. Stock takes a second slot. */
    chord_reset(0, 0, 0, 0);
    chord_send(0x90, 4, 70, "70");
    chord_send(0x90, 4, 70, "70");
    assert(router.slot[0].channel == 4 && router.slot[0].note == 70 && router.slot[1].channel == 255);
    chord_send(0x80, 4, 70, "70");
    assert(router.slot[0].channel == 255);
    /* Repeated with another chord: the note-off ends the tones of both. */
    chord_reset(3, 18, 0, 0);
    chord_send(0x90, 0, 60, "60 64 67");
    chords.chord = 4;
    chord_send(0x90, 0, 60, "60 63 67");
    chord_send(0x80, 0, 60, "60 63 64 67");
    /* With all 24 slots in use a repeated note-on still sounds; a 25th note is dropped whole,
     * as in stock. */
    chord_reset(0, 0, 0, 0);
    for (i = 0; i < LUMI_CHORD_SLOTS; ++i)
        chord_send(0x90, i % 16, 40 + i, NULL);
    chord_send(0x90, 0, 40, "40");
    chord_send(0x90, 0, 100, "");
}

static void test_c4_note_off_without_slot(void)
{
    /* Stock sends nothing. */
    chord_reset(3, 0, 0, 0);
    chord_send(0x80, 0, 60, "60");
    /* With a slot: the chord, as before. */
    chord_send(0x90, 0, 60, "60 64 67");
    chord_send(0x80, 0, 60, "60 64 67");
}

static void test_c5_ids_past_the_tables(void)
{
    lumi_keys_config config;
    static const int32_t ids[] = {15, 255, -1, 0x7FFFFFFF, (int32_t)0x80000000u};
    unsigned int i;

    /* A chord id past the table: the note alone. Stock reads unrelated flash. */
    for (i = 0; i < sizeof ids / sizeof ids[0]; ++i) {
        chord_reset(ids[i], 0, 0, 0);
        chord_send(0x90, 0, 60, "60");
        chord_send(0x80, 0, 60, "60");
    }
    /* A scale id past the table: chromatic, so the chord sounds unmoved. */
    for (i = 0; i < sizeof ids / sizeof ids[0]; ++i) {
        chord_reset(3, i == 0 ? 19 : ids[i], 0, 0);
        chord_send(0x90, 0, 62, "62 66 69");
    }
    /* The last ids of both tables are stock's. */
    chord_reset(14, 18, 0, 0);
    chord_send(0x90, 0, 60, "60 63 66 70");
    chord_reset(3, 17, 0, 0);
    chord_send(0x90, 0, 60, "60 64 68");
    /* The key engine refuses no chord or arpeggiator setting. */
    lumi_keys_config_defaults(&config);
    config.chord = 15;
    config.arpeggiator = 1;
    start(&config);
    assert(step().count == 0);
}

/* ---- the MIDI output ---- */

static uint8_t usb_storage[256], nordic_storage[256];
static lumi_queue usb, nordic;
static lumi_chord out_chord;
static lumi_midi_out out;
static lumi_midi_out_config route;

static void out_setup(uint8_t usb_master)
{
    lumi_queue_init(&usb, usb_storage, sizeof usb_storage);
    lumi_queue_init(&nordic, nordic_storage, sizeof nordic_storage);
    lumi_chord_init(&out_chord);
    lumi_midi_out_init(&out, &usb, &nordic, &out_chord);
    lumi_midi_out_config_defaults(&route);
    route.usb_active = route.master = usb_master;
}

/* Everything queued since the last check is exactly these bytes. */
static void expect(lumi_queue *queue, const void *bytes, uint32_t length)
{
    uint8_t data[256];

    assert(lumi_queue_used(queue) == length);
    lumi_queue_read(queue, data, length);
    assert(memcmp(data, bytes, length) == 0);
}

static void test_m6_filter_past_24_pairs(void)
{
    unsigned int i;

    out_setup(0);
    for (i = 0; i < 24; ++i) {
        assert(lumi_midi_out_poly_pressure(&out, &route, 0, (uint8_t)i, 5) == LUMI_KEYS_OK);
        expect(&nordic, (uint8_t[]){0x0A, 0xA0, (uint8_t)i, 5}, 4);
    }
    /* The 25th pair is remembered too: its repeat is dropped. Stock passes every repeat. */
    assert(lumi_midi_out_poly_pressure(&out, &route, 1, 30, 5) == LUMI_KEYS_OK);
    expect(&nordic, "\x0a\xa1\x1e\x05", 4);
    assert(lumi_midi_out_poly_pressure(&out, &route, 1, 30, 5) == LUMI_KEYS_OK);
    expect(&nordic, "", 0);
    assert(lumi_midi_out_poly_pressure(&out, &route, 1, 30, 6) == LUMI_KEYS_OK);
    expect(&nordic, "\x0a\xa1\x1e\x06", 4);
    /* It took the oldest pair's place; the others are still remembered. */
    assert(lumi_midi_out_poly_pressure(&out, &route, 0, 23, 5) == LUMI_KEYS_OK);
    assert(lumi_midi_out_poly_pressure(&out, &route, 0, 1, 5) == LUMI_KEYS_OK);
    expect(&nordic, "", 0);
    assert(lumi_midi_out_poly_pressure(&out, &route, 0, 0, 5) == LUMI_KEYS_OK);
    expect(&nordic, "\x0a\xa0\x00\x05", 4);
}

static void test_o1_empty_sysex_dropped(void)
{
    uint8_t message[8];

    /* Stock passes F0 F7 on with a length of -1 and does not return. */
    out_setup(1);
    memcpy(message, "\xf0\xf7", 2);
    assert(lumi_midi_out_raw(&out, &route, message, 2) == LUMI_KEYS_OK);
    assert(lumi_midi_out_send_two(&out, &route, 0xF0, 0xF7) == LUMI_KEYS_OK);
    assert(out.sysex_length == 0);
    expect(&usb, "", 0);
    expect(&nordic, "", 0);
    /* After a full SysEx in the same call: that one passes, the empty one is dropped. */
    memcpy(message, "\xf0\x90\x3c\x40\xf7\xf0\xf7", 7);
    assert(lumi_midi_out_raw(&out, &route, message, 7) == LUMI_KEYS_OK);
    assert(out.sysex_length == 0);
    expect(&usb, "\x09\x90\x3c\x40", 4);
    expect(&nordic, "\x09\x90\x3c\x40", 4);
    /* A SysEx with one byte in it is collected and passed as before. */
    memcpy(message, "\xf0\x90\x3c\x00\xf7", 5);
    assert(lumi_midi_out_raw(&out, &route, message, 5) == LUMI_KEYS_OK);
    expect(&usb, "\x09\x90\x3c\x00", 4);
    expect(&nordic, "\x09\x90\x3c\x00", 4);
}

static void test_o4_full_sysex_dropped(void)
{
    static const uint8_t ping[] = {0xF0, 0x00, 0x21, 0x10, 0x48, 0x01, 0xF7};
    uint8_t message[8];
    unsigned int i;

    out_setup(0);
    message[0] = 0xF0;
    assert(lumi_midi_out_raw(&out, &route, message, 1) == LUMI_KEYS_OK);
    for (i = 1; i < 127; ++i) {
        message[0] = 0x01;
        assert(lumi_midi_out_raw(&out, &route, message, 1) == LUMI_KEYS_OK);
    }
    assert(out.sysex_length == 127);
    /* The 128th byte without an F7: dropped. Stock keeps the collector full for good. */
    assert(lumi_midi_out_raw(&out, &route, message, 1) == LUMI_KEYS_OK);
    assert(out.sysex_length == 0);
    expect(&nordic, "", 0);
    /* The next SysEx is collected again, and a note passes. */
    memcpy(message, ping, sizeof ping);
    assert(lumi_midi_out_raw(&out, &route, message, sizeof ping) == LUMI_KEYS_OK);
    assert(out.sysex_length == 0 && memcmp(out.sysex, ping, sizeof ping) == 0);
    expect(&nordic, "", 0);
    assert(lumi_midi_out_send(&out, &route, 0x90, 60, 100) == LUMI_KEYS_OK);
    expect(&nordic, "\x09\x90\x3c\x64", 4);
    /* A SysEx that ends on its 128th byte is whole. */
    out_setup(0);
    message[0] = 0xF0;
    assert(lumi_midi_out_raw(&out, &route, message, 1) == LUMI_KEYS_OK);
    for (i = 1; i < 126; ++i) {
        message[0] = 0x01;
        assert(lumi_midi_out_raw(&out, &route, message, 1) == LUMI_KEYS_OK);
    }
    memcpy(message, "\x01\xf7", 2);
    assert(lumi_midi_out_raw(&out, &route, message, 2) == LUMI_KEYS_OK);
    assert(out.sysex_length == 0 && out.sysex[127] == 0xF7);
}

static void test_o10_channel_above_15(void)
{
    lumi_midi_out before;

    out_setup(0);
    memcpy(&before, &out, sizeof out);
    assert(lumi_midi_out_pitch_bend(&out, &route, 16, 0x1234) == LUMI_KEYS_OK);
    assert(lumi_midi_out_pitch_bend(&out, &route, 255, 0x1234) == LUMI_KEYS_OK);
    assert(lumi_midi_out_reset_channel(&out, 16) == LUMI_KEYS_OK);
    assert(memcmp(&before, &out, sizeof out) == 0);
    expect(&nordic, "", 0);
    /* Channel 16, zero-based 15, is the last. */
    assert(lumi_midi_out_pitch_bend(&out, &route, 15, 0x1234) == LUMI_KEYS_OK);
    expect(&nordic, "\x0e\xef\x34\x24", 4);
    assert(out.bend[15].current == 0x1234 && out.last_bend[15] != 0xFFFF);
    assert(lumi_midi_out_reset_channel(&out, 15) == LUMI_KEYS_OK);
    assert(out.last_bend[15] == 0xFFFF);
}

int main(void)
{
    test_v1_velocity_clamped();
    test_v2_gate_saturates();
    test_h4_strike_bend_recorded();
    test_h5_new_owner_sends_its_bend();
    test_key_l1_no_note_255();
    test_key_l2_frame_pressure_on_change();
    test_key_l3_key_0_pressure_byte();
    test_m1_stolen_channel_note_off();
    test_m1_one_channel_shared();
    test_m1_two_channels_taken();
    test_config_clamped();
    test_c1_c2_note_off_ends_what_sounds();
    test_c3_repeated_note_on();
    test_c4_note_off_without_slot();
    test_c5_ids_past_the_tables();
    test_m6_filter_past_24_pairs();
    test_o1_empty_sysex_dropped();
    test_o4_full_sysex_dropped();
    test_o10_channel_above_15();
    puts("fix_keys: V1 V2 H4 H5 KEY_L1-L3 M1 M6 C1-C5 O1 O4 O10 and the settings clamp pass");
    return 0;
}
