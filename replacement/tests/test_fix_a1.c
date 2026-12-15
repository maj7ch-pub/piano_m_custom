/* The second stage's batch a1 (docs/fixes/a1.md), built with the fixes on: for each fix,
 * the faulty input's new result and a well-formed neighbour that keeps stock's.
 */
#include "lumi_chord.h"
#include "lumi_keys.h"
#include "lumi_midi_out.h"
#include "lumi_periodic.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* ---- T29: the sides' stream ---- */

static uint8_t sent[LUMI_PERIODIC_SIDES_LENGTH];
static unsigned int sends;

static int send(void *context, const uint8_t *message, uint16_t length)
{
    (void)context;
    assert(length == sizeof sent);
    memcpy(sent, message, length);
    ++sends;
    return LUMI_KEYS_OK;
}

static int usb_active(void *context, uint8_t *value)
{
    (void)context;
    *value = 0;
    return LUMI_KEYS_OK;
}

static void test_t29_first_byte_masked(void)
{
    static const float values[][3] = {
        /* side, then the two bytes */
        {16384.0f, 0x00, 0x00}, /* stock: 80 00 */
        {40000.0f, 0x38, 0x40}, /* bit 15 was lost already */
        {1e10f, 0x7F, 0x7F},    /* stock: FF 7F */
        {INFINITY, 0x7F, 0x7F},
        /* What the decoder gives, 0 to 4095, and all below 16384: stock's bytes. */
        {0.0f, 0x00, 0x00},     {1.9f, 0x00, 0x01},     {127.0f, 0x00, 0x7F},
        {128.0f, 0x01, 0x00},   {4095.0f, 0x1F, 0x7F},  {16383.99f, 0x7F, 0x7F},
    };
    static const lumi_periodic_hooks hooks = {NULL, send, usb_active};
    static lumi_sensor_pair pairs[LUMI_SENSOR_KEYS];
    uint8_t state71 = 1;
    const lumi_periodic_env env = {&state71, pairs, NULL, &hooks};
    unsigned int i, n = sizeof values / sizeof values[0];

    for (i = 0; i < n; ++i)
        pairs[i / 2].side[i % 2] = values[i][0];
    assert(lumi_periodic_sides(&env) == LUMI_KEYS_OK && sends == 1);
    for (i = 0; i < n; ++i)
        assert(sent[7 + 2 * i] == (uint8_t)values[i][1] && sent[8 + 2 * i] == (uint8_t)values[i][2]);
    /* Between F0 and F7, data bytes only. */
    assert(sent[0] == 0xF0 && sent[sizeof sent - 1] == 0xF7);
    for (i = 1; i + 1 < sizeof sent; ++i)
        assert(sent[i] < 0x80);
}

/* ---- the key engine: a key whose state is no longer finite ---- */

static lumi_keys engine;
static lumi_sensor_pair pairs[LUMI_SENSOR_KEYS];
static lumi_keys_result result;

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

/* A frame. Stock: LUMI_KEYS_NUMERIC for a key that is not finite, and the application stops. */
static void step(void)
{
    assert(lumi_keys_step_pairs(&engine, pairs, 0, &result) == LUMI_KEYS_OK);
}

static const lumi_keys_event *find(unsigned int key, int kind)
{
    unsigned int i;

    for (i = 0; i < result.count; ++i)
        if (result.event[i].key == key && result.event[i].kind == kind)
            return &result.event[i];
    return NULL;
}

static unsigned int events_of(unsigned int key)
{
    unsigned int i, n = 0;

    for (i = 0; i < result.count; ++i)
        n += result.event[i].key == key;
    return n;
}

static void strike(unsigned int index)
{
    pairs[index].side[0] = pairs[index].side[1] = 1000;
    do
        step();
    while (engine.key[index].state != LUMI_KEYS_HELD);
}

static void release(unsigned int index)
{
    pairs[index].side[0] = pairs[index].side[1] = 0;
    do
        step();
    while (engine.key[index].state != LUMI_KEYS_IDLE);
}

static unsigned int channels_taken(void)
{
    unsigned int i, n = 0;

    for (i = 0; i < 16; ++i)
        n += engine.channels.count[i];
    return n;
}

/* The key as lumi_keys_init leaves it. */
static void assert_reset(unsigned int index)
{
    static lumi_keys fresh;
    const float reference[3] = {0, 0, 0};

    assert(lumi_keys_init(&fresh, &engine.config, reference) == LUMI_KEYS_OK);
    assert(memcmp(&engine.key[index], &fresh.key[index], sizeof fresh.key[index]) == 0);
}

/* The filter of a sounding key (pass_zero fails): its note ends, its neighbour's goes on. */
static void test_numeric_sounding_key(void)
{
    lumi_keys_config config;
    const lumi_keys_event *event;
    uint8_t note, channel, count;
    uint32_t frame;

    start_notes(&config);
    strike(5);
    strike(7);
    note = engine.key[5].note;
    channel = engine.key[5].channel;
    count = engine.channels.count[channel];
    assert(note != 255 && engine.sounding_count == 2 && channels_taken() == 2);
    /* A well-formed frame: no event, both keys held. */
    step();
    assert(result.count == 0);
    frame = engine.frame;
    engine.key[5].filter.variance = NAN;
    step();
    event = find(5, LUMI_KEYS_NOTE_OFF);
    assert(event != NULL && result.count == 1 && engine.frame == frame + 1);
    assert(event->midi[0] == (0x80u | channel) && event->midi[1] == note);
    assert_reset(5);
    assert(engine.sounding_count == 1 && channels_taken() == 1 &&
           engine.channels.count[channel] == count - 1);
    assert(engine.key[7].state == LUMI_KEYS_HELD && engine.key[7].note != 255);
    /* The finger is still down: the key strikes again, as a key newly pressed does. */
    strike(5);
    assert(find(5, LUMI_KEYS_NOTE_ON) != NULL && engine.sounding_count == 2);
    release(5);
    assert(find(5, LUMI_KEYS_NOTE_OFF) != NULL);
    release(7);
    assert(find(7, LUMI_KEYS_NOTE_OFF) != NULL);
    assert(engine.sounding_count == 0 && channels_taken() == 0);
}

/* The expression state of a held key (held_frame fails), every other key held too. */
static void test_numeric_expression(void)
{
    lumi_keys_config config;
    unsigned int i, offs = 0;

    lumi_keys_config_defaults(&config);
    start(&config);
    for (i = 0; i < LUMI_SENSOR_KEYS; ++i)
        strike(i);
    assert(engine.sounding_count == LUMI_SENSOR_KEYS);
    engine.key[3].position = INFINITY;
    engine.key[20].glide_gain[1] = NAN;
    /* One key a frame: the frame ends at the key it reset. */
    step();
    assert(find(3, LUMI_KEYS_NOTE_OFF) != NULL && events_of(20) == 0);
    assert_reset(3);
    step();
    assert(find(20, LUMI_KEYS_NOTE_OFF) != NULL && events_of(3) == 0);
    assert_reset(20);
    assert(engine.sounding_count == LUMI_SENSOR_KEYS - 2 && channels_taken() == LUMI_SENSOR_KEYS - 2);
    pairs[3].side[0] = pairs[3].side[1] = pairs[20].side[0] = pairs[20].side[1] = 0;
    step();
    for (i = 0; i < LUMI_SENSOR_KEYS; ++i) {
        if (i == 3 || i == 20)
            continue;
        assert(engine.key[i].state == LUMI_KEYS_HELD);
        release(i);
        assert(find(i, LUMI_KEYS_NOTE_OFF) != NULL);
        ++offs;
    }
    assert(offs == LUMI_SENSOR_KEYS - 2 && engine.sounding_count == 0 && channels_taken() == 0);
}

/* A key that is not struck yet has nothing to end. */
static void test_numeric_attack(void)
{
    lumi_keys_config config;

    start_notes(&config);
    strike(7);
    pairs[5].side[0] = pairs[5].side[1] = 1000;
    step();
    assert(engine.key[5].state == LUMI_KEYS_ATTACK);
    engine.key[5].filter.estimate = -1.0f;
    step();
    assert(result.count == 0 && channels_taken() == 1);
    assert_reset(5);
    strike(5);
    assert(find(5, LUMI_KEYS_NOTE_ON) != NULL);
    release(5);
    release(7);
    assert(engine.sounding_count == 0 && channels_taken() == 0);
}

/* Under the LittleFoot handler the key ends as there: keyLift, and no note. */
static void test_numeric_littlefoot(void)
{
    lumi_keys_config config;

    start_notes(&config);
    config.key_handler = LUMI_KEYS_HANDLER_LITTLEFOOT;
    start(&config);
    strike(5);
    assert(find(5, LUMI_KEYS_KEY_STRIKE) != NULL && engine.key[5].note == 255);
    engine.key[5].pressure_signal = NAN;
    step();
    assert(find(5, LUMI_KEYS_KEY_LIFT) != NULL && result.count == 1);
    assert_reset(5);
    assert(channels_taken() == 0);

    /* A key whose note another key's took (M1), struck under the default handler: nothing
     * for the program, which never saw it struck. */
    start_notes(&config);
    engine.config.midi_mode = 1;
    engine.config.mpe_members = 2;
    strike(0);
    strike(1);
    strike(2);
    assert(find(0, LUMI_KEYS_NOTE_OFF) != NULL && engine.key[0].note == 255);
    engine.config.key_handler = LUMI_KEYS_HANDLER_LITTLEFOOT;
    engine.key[0].pressure_signal = NAN;
    step();
    assert(result.count == 0);
    assert_reset(0);
    assert(channels_taken() == 2);
}

/* The device's entry, which sends as it goes. */
static unsigned int emitted, note_offs;

static void emit(void *context, const lumi_keys_event *event)
{
    (void)context;
    ++emitted;
    note_offs += event->kind == LUMI_KEYS_NOTE_OFF && event->key == 5;
}

static void test_numeric_run(void)
{
    const lumi_keys_sink sink = {NULL, emit};
    lumi_keys_config config;

    start_notes(&config);
    strike(5);
    assert(lumi_keys_run_pairs(&engine, pairs, NULL, &sink) == LUMI_KEYS_OK && emitted == 0);
    engine.key[5].release_baseline = -INFINITY;
    assert(lumi_keys_run_pairs(&engine, pairs, NULL, &sink) == LUMI_KEYS_OK);
    assert(emitted == 1 && note_offs == 1 && channels_taken() == 0 && engine.sounding_count == 0);
    assert_reset(5);
}

/* ---- O9: the router ---- */

static uint8_t usb_storage[256], nordic_storage[256];
static lumi_queue usb, nordic;
static lumi_chord out_chord;
static lumi_midi_out out;
static lumi_midi_out_config route;

static void out_setup(void)
{
    lumi_queue_init(&usb, usb_storage, sizeof usb_storage);
    lumi_queue_init(&nordic, nordic_storage, sizeof nordic_storage);
    lumi_chord_init(&out_chord);
    lumi_midi_out_init(&out, &usb, &nordic, &out_chord);
    lumi_midi_out_config_defaults(&route);
    route.usb_active = route.master = 1;
}

/* Everything queued since the last check is exactly these bytes. */
static void expect(lumi_queue *queue, const void *bytes, uint32_t length)
{
    uint8_t data[256];

    assert(lumi_queue_used(queue) == length);
    lumi_queue_read(queue, data, length);
    assert(memcmp(data, bytes, length) == 0);
}

static void test_o9_no_status_dropped(void)
{
    uint8_t message[8];
    unsigned int length;

    out_setup();
    out.keys_changed = 0;
    /* Stock queues them on both links as events with code 0-7: 04 45 10 20, 07 7F 10 20,
     * and with zeros for the bytes a shorter one lacks. */
    for (length = 1; length <= 3; ++length) {
        memcpy(message, "\x45\x10\x20", 3);
        assert(lumi_midi_out_route(&out, &route, message, (uint16_t)length) == LUMI_KEYS_OK);
        memcpy(message, "\x7f\x10\x20", 3);
        assert(lumi_midi_out_raw(&out, &route, message, length) == LUMI_KEYS_OK);
        expect(&usb, "", 0);
        expect(&nordic, "", 0);
    }
    /* Nor does it light or clear a key. */
    assert(out.keys_changed == 0);
    /* Stock queues F0 F0 F7 for the USB. */
    message[0] = 0xF0;
    assert(lumi_midi_out_route(&out, &route, message, 1) == LUMI_KEYS_OK);
    expect(&usb, "", 0);
    expect(&nordic, "", 0);
    /* The lowest status, and a SysEx of two bytes: as before. */
    memcpy(message, "\x80\x3c\x40", 3);
    assert(lumi_midi_out_route(&out, &route, message, 3) == LUMI_KEYS_OK);
    expect(&usb, "\x08\x80\x3c\x40", 4);
    expect(&nordic, "\x08\x80\x3c\x40", 4);
    memcpy(message, "\xf0\xf7", 2);
    assert(lumi_midi_out_route(&out, &route, message, 2) == LUMI_KEYS_OK);
    expect(&usb, "\x06\xf0\xf7\x00", 4);
    expect(&nordic, "", 0);
    /* A collected SysEx whose content is a status and its data is sent as that message,
     * as before; one whose content is no status is not (stock: 01 10 3C 40). */
    memcpy(message, "\xf0\x90\x3c\x40\xf7", 5);
    assert(lumi_midi_out_raw(&out, &route, message, 5) == LUMI_KEYS_OK);
    expect(&usb, "\x09\x90\x3c\x40", 4);
    expect(&nordic, "\x09\x90\x3c\x40", 4);
    memcpy(message, "\xf0\x10\x3c\x40\xf7", 5);
    assert(lumi_midi_out_raw(&out, &route, message, 5) == LUMI_KEYS_OK);
    expect(&usb, "", 0);
    expect(&nordic, "", 0);
}

int main(void)
{
    test_t29_first_byte_masked();
    test_numeric_sounding_key();
    test_numeric_expression();
    test_numeric_attack();
    test_numeric_littlefoot();
    test_numeric_run();
    test_o9_no_status_dropped();
    puts("fix_a1: T29, the key that is not finite, O9 pass");
    return 0;
}
