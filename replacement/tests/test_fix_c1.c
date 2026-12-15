/* The second stage's batch c1 (docs/fixes/c1.md), built with the fixes on: for each fix,
 * the faulty input's new result and a well-formed neighbour that keeps stock's. The key
 * engine and the MIDI output are driven as in tests/test_fix_keys.c, the lighting as in
 * tests/test_fix_usb.c, MIDI input as in tests/test_fix_midi_in.c.
 */
#include "lumi_chord.h"
#include "lumi_config.h"
#include "lumi_fix.h"
#include "lumi_keys.h"
#include "lumi_lighting.h"
#include "lumi_midi_in.h"
#include "lumi_midi_out.h"
#include "lumi_packet.h"
#include "lumi_topology.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ---- the key engine ---- */

static lumi_keys engine;
static lumi_sensor_pair pairs[24];
static lumi_packet_large report_packet;
static uint16_t report_frames;
static uint8_t report_send, report_api, report_suppress;
static const lumi_keys_report report = {&report_packet, &report_frames, &report_send, &report_api,
                                        &report_suppress};

static void store32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static void start(const lumi_keys_config *config)
{
    const float reference[3] = {0, 0, 0};

    memset(pairs, 0, sizeof pairs);
    assert(lumi_keys_init(&engine, config, reference) == LUMI_KEYS_OK);
}

static lumi_keys_result step(void)
{
    lumi_keys_result result;

    memset(&report_packet, 0, sizeof report_packet);
    assert(lumi_keys_step_pairs_report(&engine, pairs, 0, &result, &report) == LUMI_KEYS_OK);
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

static lumi_keys_result release(unsigned int index)
{
    lumi_keys_result result;

    pairs[index].side[0] = pairs[index].side[1] = 0;
    do
        result = step();
    while (engine.key[index].state != LUMI_KEYS_IDLE);
    return result;
}

/* Whether a held key's frame writes its pressure record at this frame count; the count
 * after the strike in *after. */
static int pressure_reported(uint16_t frames, uint16_t *after)
{
    lumi_keys_config config;

    lumi_keys_config_defaults(&config);
    start(&config);
    report_api = 1;
    report_suppress = 0;
    report_frames = frames;
    (void)strike(5);
    *after = report_frames;
    through_holdoff(5);
    report_frames = frames;
    report_send = 0;
    (void)step();
    report_api = 0;
    return report_send;
}

/* D2: a frame count from 0x8000 on is a count, above every limit. Stock reads it as
 * negative: the pressure records stop and a strike sets the count to 0. */
static void test_d2_frame_count_unsigned(void)
{
    uint16_t after;

    assert(LUMI_FIX_D2);
    assert(pressure_reported(0x8000, &after) && after == 0x8000);
    assert(pressure_reported(0xFFFF, &after) && after == 0xFFFF);
    /* The neighbours, stock's: 48 is past the limit, 47 is not and a strike restarts it. */
    assert(pressure_reported(48, &after) && after == 48);
    assert(!pressure_reported(47, &after) && after == 0);
    assert(pressure_reported(0x7FFF, &after) && after == 0x7FFF);
}

/* Two keys held on one channel that is not the single channel's mode: both struck in mode 2,
 * the mode then changed (a full zone does the same on the device). */
static void two_on_a_channel(uint8_t aftertouch)
{
    lumi_keys_config config;

    lumi_keys_config_defaults(&config);
    config.aftertouch_mode = aftertouch;
    start(&config);
    (void)strike(5);
    (void)strike(9);
    through_holdoff(5);
    through_holdoff(9);
    assert(engine.key[5].channel == engine.key[9].channel);
    engine.config.midi_mode = 0;
}

/* H7: with the latest key sending the channel's pressure, the earlier key's is not recorded
 * as sent, and it is sent once that key is the one left. Stock records it and sends nothing
 * until the pressure changes. */
static void test_h7_new_owner_sends_its_pressure(void)
{
    lumi_keys_result result;
    const lumi_keys_event *event;
    unsigned int i, sent;

    assert(LUMI_FIX_H7);
    two_on_a_channel(1);
    pairs[5].side[0] = pairs[5].side[1] = 1600;
    for (i = 0; i < 200; ++i) {
        result = step();
        assert(find(&result, 5, LUMI_KEYS_CHANNEL_PRESSURE) == NULL);
    }
    assert(engine.key[5].pressure > 0 && engine.key[5].pressure_sent != engine.key[5].pressure);
    /* The key that sends records what it sent, as ever. */
    assert(engine.key[9].pressure_sent == engine.key[9].pressure);
    result = release(9);
    for (i = 0, sent = 256; i < 60 && sent == 256; ++i) {
        if ((event = find(&result, 5, LUMI_KEYS_CHANNEL_PRESSURE)) != NULL)
            sent = event->midi[1];
        result = step();
    }
    assert(sent == engine.key[5].pressure && engine.key[5].pressure_sent == sent);

    /* A key that had sent this very pressure before it lost the channel sends it again. */
    two_on_a_channel(1);
    engine.key[5].pressure_sent = engine.key[5].pressure;
    result = release(9);
    for (i = 0, sent = 256; i < 60 && sent == 256; ++i) {
        if ((event = find(&result, 5, LUMI_KEYS_CHANNEL_PRESSURE)) != NULL)
            sent = event->midi[1];
        result = step();
    }
    assert(sent == engine.key[5].pressure);

    /* The neighbours, stock's. Mode 4 has no key that sends: the record is kept. */
    two_on_a_channel(4);
    pairs[5].side[0] = pairs[5].side[1] = 1600;
    for (i = 0; i < 200; ++i)
        assert(step().count == 0);
    assert(engine.key[5].pressure > 0 && engine.key[5].pressure_sent == engine.key[5].pressure);
    /* Poly pressure is each key's own. */
    two_on_a_channel(0);
    pairs[5].side[0] = pairs[5].side[1] = 1600;
    for (i = 0, sent = 0; i < 200; ++i) {
        result = step();
        sent += find(&result, 5, LUMI_KEYS_POLY_PRESSURE) != NULL;
    }
    assert(sent > 0 && engine.key[5].pressure_sent == engine.key[5].pressure);
    /* The single channel's mode: the frame sends the pressure, the key records as stock. */
    two_on_a_channel(1);
    engine.config.midi_mode = 2;
    pairs[5].side[0] = pairs[5].side[1] = 1600;
    for (i = 0; i < 200; ++i)
        assert(step().count == 0);
    assert(engine.key[5].pressure > 0 && engine.key[5].pressure_sent == engine.key[5].pressure);
}

/* ---- the MIDI output ---- */

static uint8_t usb_storage[1024], nordic_storage[1024];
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
    uint8_t data[1024];

    assert(lumi_queue_used(queue) == length);
    lumi_queue_read(queue, data, length);
    assert(memcmp(data, bytes, length) == 0);
}

static int filter(uint8_t status, uint8_t note, uint8_t velocity, uint8_t *passed)
{
    uint8_t message[3] = {status, note, velocity};
    int result = lumi_midi_out_port_filter(&out, message, 3, 1);

    assert(message[1] == note && message[2] == velocity);
    *passed = message[0];
    return result;
}

/* O7: a note-on with velocity 0 ends its note in the port filter's count and its sounding
 * table, and goes on as it came. Stock counts it as a second note: after 16 such pairs the
 * 32 sounding entries are taken and every note-on of the port is dropped. */
static void test_o7_velocity_0_is_the_note_off(void)
{
    lumi_midi_out before;
    uint8_t status, off;
    unsigned int i;

    assert(LUMI_FIX_O7);
    out_setup(1);
    lumi_midi_out_set_range(&out, &route, 1, 1, 4);
    memcpy(&before, &out, sizeof out);
    for (i = 0; i < 100; ++i) {
        assert(filter(0x92, (uint8_t)(40 + i % 50), 100, &status) && (status & 0xF0) == 0x90);
        assert(filter(0x92, (uint8_t)(40 + i % 50), 0, &off) && off == status);
        /* Nothing is left of the pair: the slot and the entry are free again. */
        assert(memcmp(&before, &out, sizeof out) == 0);
    }
    /* The neighbour, stock's: a note-off does the same. */
    for (i = 0; i < 100; ++i) {
        assert(filter(0x92, (uint8_t)(40 + i % 50), 100, &status) && (status & 0xF0) == 0x90);
        assert(filter(0x82, (uint8_t)(40 + i % 50), 64, &off) && off == (status ^ 0x10));
        assert(memcmp(&before, &out, sizeof out) == 0);
    }
    /* A note-on that sounds is counted: the 33rd finds no entry. */
    for (i = 0; i < 32; ++i)
        assert(filter(0x92, (uint8_t)(40 + i), 1, &status));
    assert(!filter(0x92, 90, 1, &status));
    /* A port without a range passes everything untouched. */
    out_setup(1);
    memcpy(&before, &out, sizeof out);
    assert(filter(0x92, 60, 0, &status) && status == 0x92 && memcmp(&before, &out, sizeof out) == 0);
}

static int lit(uint8_t note)
{
    unsigned int i;

    for (i = 0; i < LUMI_MIDI_OUT_LED_KEYS; ++i)
        if (out.key_note[i] == note)
            return 1;
    return 0;
}

static int on(uint8_t note)
{
    return (out.notes[note >> 5] >> (note & 0x1F) & 1u) != 0;
}

/* O8: a note-on with velocity 0 switches its key's light off; stock lights the key and it
 * stays lit. A note-on without its velocity byte lights nothing; stock lights data 1's key. */
static void test_o8_velocity_0_unlights(void)
{
    uint8_t message[3];

    assert(LUMI_FIX_O8);
    out_setup(0);
    lumi_midi_out_track_keys(&out, &route, 0x90, 60, 100, 0);
    assert(lit(60) && on(60) && out.key_note[12] == 60);
    lumi_midi_out_track_keys(&out, &route, 0x90, 60, 0, 0);
    assert(!lit(60) && !on(60));
    /* A key never lit: a velocity of 0 lights none. */
    lumi_midi_out_track_keys(&out, &route, 0x93, 64, 0, 0);
    assert(!lit(64) && !on(64));
    /* The neighbours, stock's: velocity 1 lights, a note-off unlights. */
    lumi_midi_out_track_keys(&out, &route, 0x90, 62, 1, 0);
    assert(lit(62) && on(62));
    lumi_midi_out_track_keys(&out, &route, 0x80, 62, 0, 0);
    assert(!lit(62) && !on(62));
    /* Through the sender: the whole note-on lights, the short ones do not. */
    memcpy(message, "\x90\x3e\x40", 3);
    assert(lumi_midi_out_raw(&out, &route, message, 3) == LUMI_KEYS_OK);
    assert(lit(62) && on(62));
    memcpy(message, "\x90\x40\x00", 3);
    assert(lumi_midi_out_route(&out, &route, message, 2) == LUMI_KEYS_OK);
    assert(!lit(64) && !on(64));
    message[0] = 0x90;
    assert(lumi_midi_out_route(&out, &route, message, 1) == LUMI_KEYS_OK);
    assert(!lit(0) && !on(0) && lit(62));
    /* A short note-off still ends its key's light, as in stock. */
    memcpy(message, "\x80\x3e\x00", 3);
    assert(lumi_midi_out_route(&out, &route, message, 2) == LUMI_KEYS_OK);
    assert(!lit(62) && !on(62));
}

/* O3: a channel message sent while a SysEx is being collected goes out at once, and the
 * SysEx goes out whole, as if nothing had come between. Stock collects the message's bytes
 * into the SysEx. */
static void test_o3_channel_message_passes_an_open_sysex(void)
{
    static const uint8_t ping[] = {0xF0, 0x00, 0x21, 0x10, 0x48, 0x01, 0xF7};
    uint8_t sysex[2][64], note[2][8], message[4];
    uint32_t sysex_length[2], note_length[2];
    unsigned int master, q;

    assert(LUMI_FIX_O3);
    for (master = 0; master < 2; ++master) {
        lumi_queue *queue[2] = {&usb, &nordic};

        /* What the SysEx alone puts in the two queues, and the note-on alone. */
        out_setup((uint8_t)master);
        memcpy(message, ping, 3);
        assert(lumi_midi_out_raw(&out, &route, message, 3) == LUMI_KEYS_OK);
        memcpy(message, ping + 3, 2);
        assert(lumi_midi_out_raw(&out, &route, message, 2) == LUMI_KEYS_OK);
        memcpy(message, ping + 5, 2);
        assert(lumi_midi_out_raw(&out, &route, message, 2) == LUMI_KEYS_OK);
        assert(out.sysex_length == 0 && memcmp(out.sysex, ping, sizeof ping) == 0);
        for (q = 0; q < 2; ++q) {
            sysex_length[q] = lumi_queue_used(queue[q]);
            assert(sysex_length[q] <= sizeof sysex[q]);
            lumi_queue_read(queue[q], sysex[q], sysex_length[q]);
        }
        assert(lumi_midi_out_send(&out, &route, 0x91, 60, 100) == LUMI_KEYS_OK);
        for (q = 0; q < 2; ++q) {
            note_length[q] = lumi_queue_used(queue[q]);
            assert(note_length[q] <= sizeof note[q]);
            lumi_queue_read(queue[q], note[q], note_length[q]);
        }
        assert(note_length[0] + note_length[1] >= 4);

        /* The same with the note-on between the parts, and a bend. */
        out_setup((uint8_t)master);
        memcpy(message, ping, 3);
        assert(lumi_midi_out_raw(&out, &route, message, 3) == LUMI_KEYS_OK);
        assert(out.sysex_length == 3);
        assert(lumi_midi_out_send(&out, &route, 0x91, 60, 100) == LUMI_KEYS_OK);
        assert(out.sysex_length == 3);
        for (q = 0; q < 2; ++q)
            expect(queue[q], note[q], note_length[q]);
        memcpy(message, ping + 3, 2);
        assert(lumi_midi_out_raw(&out, &route, message, 2) == LUMI_KEYS_OK);
        assert(lumi_midi_out_pitch_bend(&out, &route, 1, 0x2100) == LUMI_KEYS_OK);
        assert(out.sysex_length == 5);
        expect(master ? &usb : &nordic, "\x0e\xe1\x00\x42", 4);
        lumi_queue_read(master ? &nordic : &usb, message, lumi_queue_used(master ? &nordic : &usb));
        memcpy(message, ping + 5, 2);
        assert(lumi_midi_out_raw(&out, &route, message, 2) == LUMI_KEYS_OK);
        assert(out.sysex_length == 0 && memcmp(out.sysex, ping, sizeof ping) == 0);
        for (q = 0; q < 2; ++q)
            expect(queue[q], sysex[q], sysex_length[q]);
    }
    /* The neighbours, stock's: data bytes and real-time bytes are still collected, and so
     * is a channel status inside the call that opened the SysEx. */
    out_setup(0);
    memcpy(message, "\xf0\x91\x3c", 3);
    assert(lumi_midi_out_raw(&out, &route, message, 3) == LUMI_KEYS_OK);
    assert(out.sysex_length == 3);
    memcpy(message, "\x3c\x64", 2);
    assert(lumi_midi_out_raw(&out, &route, message, 2) == LUMI_KEYS_OK);
    message[0] = 0xF8;
    assert(lumi_midi_out_raw(&out, &route, message, 1) == LUMI_KEYS_OK);
    assert(out.sysex_length == 6 && memcmp(out.sysex, "\xf0\x91\x3c\x3c\x64\xf8", 6) == 0);
    expect(&nordic, "", 0);
    /* With no SysEx open a channel message passes, as ever. */
    out_setup(0);
    assert(lumi_midi_out_send(&out, &route, 0x91, 60, 100) == LUMI_KEYS_OK);
    expect(&nordic, "\x09\x91\x3c\x64", 4);
}

/* ---- the lighting ---- */

#define FADE_START 0x20
#define FADE_ON 0x24
#define FADE_USB 0x25

static uint32_t leds_read(void *context, uint32_t address)
{
    (void)context;
    return address == 0x40005414u ? 0x83u : 0; /* SR1: SB, ADDR and TxE */
}

static void leds_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    (void)address;
    (void)value;
}

static void leds_write_byte(void *context, uint32_t address, uint8_t value)
{
    (void)context;
    (void)address;
    (void)value;
}

static const lumi_leds_bus leds_bus = {NULL, leds_read, leds_write, leds_write_byte};
static uint32_t frame[LUMI_LEDS_FRAME];
static const lumi_leds_env leds_env = {LUMI_LEDS_ADDRESS, frame, &leds_bus};
static lumi_leds leds;
static lumi_config config;
static lumi_keys light_keys;
static uint8_t light_buffer[512];
static lumi_queue light_nordic;
static uint8_t key_note[LUMI_LIGHTING_KEYS], repaint;
static uint32_t notes[4], activity;
static float brightness;
static lumi_lighting lighting;
static lumi_lighting_env light_env;

/* Whether the fade is on, and its black's alpha, at this tick with USB up since start. */
static int fading(uint32_t start, uint32_t tick, uint32_t *alpha)
{
    unsigned int i;

    lumi_leds_init(&leds);
    leds.block[LUMI_LEDS_CONFIGURATION] = 0;
    store32(leds.block + LUMI_LEDS_DRIVERS, LUMI_LEDS_ADDRESS + 0x004);
    store32(leds.block + LUMI_LEDS_DRIVERS + 4, LUMI_LEDS_ADDRESS + 0x02C);
    store32(leds.block + LUMI_LEDS_DRIVERS + 8, LUMI_LEDS_ADDRESS + 0x054);
    memset(frame, 0, sizeof frame);
    lumi_config_init(&config);
    memset(&light_keys, 0, sizeof light_keys);
    lumi_queue_init(&light_nordic, light_buffer, sizeof light_buffer);
    memset(key_note, 0xFF, sizeof key_note);
    memset(notes, 0, sizeof notes);
    repaint = 1;
    activity = tick;
    brightness = 1.0f;
    lumi_lighting_init(&lighting);
    memset(&light_env, 0, sizeof light_env);
    light_env.leds = &leds;
    light_env.leds_env = &leds_env;
    light_env.config = &config.table;
    light_env.keys = &light_keys;
    light_env.nordic = &light_nordic;
    light_env.key_note = key_note;
    light_env.notes = notes;
    light_env.repaint = &repaint;
    light_env.brightness = &brightness;
    light_env.activity = &activity;
    light_env.scale_leds = 1;
    light_env.program = 1;
    light_env.usb_mode = 1;
    /* USB up from the first call, long before the tick: no fade of its own. */
    light_env.tick = tick - 100000;
    for (i = 0; i < 7; ++i)
        assert(lumi_lighting_task(&lighting, &light_env) == LUMI_KEYS_OK);
    assert(lighting.ui[FADE_USB] == 1);
    store32(lighting.ui + FADE_START, start);
    light_env.tick = tick;
    assert(lumi_lighting_task(&lighting, &light_env) == LUMI_KEYS_OK);
    *alpha = lighting.overlay[0] >> 24;
    return lighting.ui[FADE_ON];
}

/* LED L15: the fade lasts the 2000 ticks after USB came up. Stock compares with the end,
 * which wraps: once the tick has wrapped, the keys are black from tick 3001 until the tick
 * reaches the old end, up to 49 days. */
static void test_led_l15_fade_across_the_wrap(void)
{
    uint32_t alpha;

    assert(LUMI_FIX_LED_L15);
    /* USB came up before the wrap; the tick is past it. Stock: full black. */
    assert(!fading(0xFFFF0000u, 5000, &alpha));
    assert(!fading(0x80000000u, 0x7FFFFFFFu, &alpha));
    /* The fade's end is past the wrap: it runs before the wrap. Stock: no fade. */
    assert(fading(0xFFFFFC00u, 0xFFFFFE00u, &alpha) && alpha == 189);
    /* Late ticks: the time since the start is exact. Stock takes both ticks as floats, in
     * steps of 128 here: 300 ticks count as 256 of 2048, alpha 223. */
    assert(fading(0x40000000u, 0x40000000u + 300, &alpha) && alpha == 216);
    /* The neighbours, stock's: half way, the last tick, the end, and not before tick 3001. */
    assert(fading(4000, 5000, &alpha) && alpha == 127);
    assert(fading(4000, 5999, &alpha) && alpha == 0);
    assert(!fading(4000, 6000, &alpha));
    assert(!fading(2000, 3000, &alpha));
    assert(fading(2000, 3001, &alpha) && alpha == 127);
    assert(fading(5000, 5000, &alpha) && alpha == 255);
}

/* ---- MIDI input ---- */

static uint8_t usb_in_storage[1024], nordic_in_storage[1024];
static lumi_queue usb_in, nordic_in;
static lumi_topology topology;
static lumi_clock beat_clock;
static lumi_config_table table;
static lumi_midi_in in;
static uint32_t otp, flash_cr;
static unsigned int flash_keys;

static uint32_t bus_read(void *context, uint32_t address, unsigned int size)
{
    (void)context;
    (void)size;
    return address == LUMI_MIDI_IN_OTP ? otp : address == LUMI_MIDI_IN_FLASH_CR ? flash_cr : 0;
}

static void bus_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    if (address == LUMI_MIDI_IN_FLASH_KEYR) {
        if (flash_keys == 1 && value == 0xCDEF89ABu)
            flash_cr &= ~0x80000000u;
        flash_keys = value == 0x45670123u;
    } else if (address == LUMI_MIDI_IN_FLASH_CR) {
        flash_cr = value;
    } else if (address == LUMI_MIDI_IN_OTP) {
        otp = value;
    }
}

static void push_event(void *context, uint32_t id, uint32_t a, uint32_t b, uint32_t c)
{
    (void)context;
    (void)id;
    (void)a;
    (void)b;
    (void)c;
}

static void packet(void *context, const uint8_t *message, uint16_t length)
{
    (void)context;
    (void)message;
    (void)length;
}

static void button(void *context, uint32_t which, uint32_t down)
{
    (void)context;
    (void)which;
    (void)down;
}

static void save(void *context)
{
    (void)context;
}

static const lumi_midi_in_bus bus = {NULL, bus_read, bus_write};
static const lumi_midi_in_hooks hooks = {{NULL, push_event}, NULL, packet, button, save};
static lumi_midi_in_env env;

static int routed(uint32_t source, uint8_t master, const void *message, uint16_t length)
{
    uint8_t copy[16];

    lumi_queue_init(&usb_in, usb_in_storage, sizeof usb_in_storage);
    lumi_queue_init(&nordic_in, nordic_in_storage, sizeof nordic_in_storage);
    out_setup(1);
    lumi_topology_init(&topology);
    if (master) {
        topology.image[LUMI_TOPOLOGY_COUNT] = 1;
        lumi_topology_record(&topology, 0)[LUMI_TOPOLOGY_MASTER] = 1;
    }
    lumi_clock_init(&beat_clock);
    lumi_config_table_reset(&table);
    lumi_midi_in_init(&in);
    flash_keys = 0;
    otp = 0xFFFFFFFFu;
    flash_cr = 0x80000000u;
    env.out = &out;
    env.route = &route;
    env.topology = &topology;
    env.clock = &beat_clock;
    env.table = &table;
    env.bus = &bus;
    env.hooks = &hooks;
    env.tick = 1234;
    assert(length <= sizeof copy);
    memcpy(copy, message, length);
    return lumi_midi_in_route(&in, source, copy, length, &env);
}

/* I8's source, held (this test is built with the held fixes on): the master takes 4A from
 * the Nordic only; the host's is dropped unanswered. Stock programs the word for both. */
static void test_i8_source(void)
{
    assert(LUMI_FIX_I8_SOURCE);
    assert(routed(1, 1, "\xf0\x00\x21\x10\x4a\x01\xf7", 7) == LUMI_KEYS_OK);
    assert(otp == 0xFFFFFFFFu && flash_cr == 0x80000000u);
    expect(&usb, "", 0);
    expect(&nordic, "", 0);
    /* The neighbours, stock's: the Nordic's 4A programs and is answered to the host; the
     * host's other messages are handled. */
    assert(routed(0, 1, "\xf0\x00\x21\x10\x4a\x01\xf7", 7) == LUMI_KEYS_OK);
    assert(otp == 1);
    expect(&usb, "\x04\xf0\x00\x21\x07\x10\x3e\xf7", 8);
    assert(routed(1, 1, "\xf0\x00\x21\x10\x4b\x01\xf7", 7) == LUMI_KEYS_OK);
    assert(otp == 0xFFFFFFFFu);
}

int main(void)
{
    test_d2_frame_count_unsigned();
    test_h7_new_owner_sends_its_pressure();
    test_o7_velocity_0_is_the_note_off();
    test_o8_velocity_0_unlights();
    test_o3_channel_message_passes_an_open_sysex();
    test_led_l15_fade_across_the_wrap();
    test_i8_source();
    puts("fix_c1: D2 H7 O3 O7 O8 LED_L15 and I8's source (held) pass");
    return 0;
}
