#include "lumi_midi_out.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t usb_storage[256], nordic_storage[256];
static lumi_queue usb, nordic;
static lumi_chord chord;
static lumi_midi_out out;
static lumi_midi_out_config config;

static void setup(uint8_t usb_master)
{
    lumi_queue_init(&usb, usb_storage, sizeof usb_storage);
    lumi_queue_init(&nordic, nordic_storage, sizeof nordic_storage);
    lumi_chord_init(&chord);
    lumi_midi_out_init(&out, &usb, &nordic, &chord);
    lumi_midi_out_config_defaults(&config);
    config.usb_active = config.master = usb_master;
}

static uint32_t drain(lumi_queue *queue)
{
    uint8_t data[256];
    uint32_t used = lumi_queue_used(queue);

    lumi_queue_read(queue, data, used);
    return used;
}

/* Everything queued since the last check is exactly these bytes. */
static void expect(lumi_queue *queue, const void *bytes, uint32_t length)
{
    uint8_t data[256];

    assert(lumi_queue_used(queue) == length);
    lumi_queue_read(queue, data, length);
    assert(memcmp(data, bytes, length) == 0);
}

static void test_boot(void)
{
    setup(0);
    assert(out.filter == 1 && out.last_bend[15] == 0xFFFF && out.last_pressure[0] == 0xFF);
    assert(out.last_slide[3] == 0xFF && out.poly[23][0] == 0xFF && out.sysex_length == 0);
    assert(out.bend[15].counter == 0 && out.bend[15].current == 0x2000 && out.bend[15].target == 0x2000);
    assert(out.ports[0] == 0xF1 && out.ports[0x40] == 0 && out.ports[0x41] == 0 && out.ports[0xA0] == 0);
    assert(out.ports[0xA1] == 0 && out.ports[0xA2] == 0xFF && out.ports[0xFF] == 0xFF && out.ports[0x100] == 0);
    assert(out.key_note[23] == 0xFF && out.keys_changed == 1 && out.notes[3] == 0);
}

static void test_filter(void)
{
    unsigned int i;

    setup(0);
    /* Slide CC: recorded for the chord router, and filtered per channel. */
    assert(lumi_midi_out_control(&out, &config, 0x13, 74, 0x90) == LUMI_KEYS_OK);
    expect(&nordic, "\x0b\xb3\x4a\x10", 4);
    assert(chord.slide[3] == 0x10 && out.last_slide[3] == 0x10);
    assert(lumi_midi_out_control(&out, &config, 3, 74, 0x10) == LUMI_KEYS_OK);
    expect(&nordic, "", 0);
    assert(lumi_midi_out_control(&out, &config, 3, 1, 0x10) == LUMI_KEYS_OK);
    assert(lumi_midi_out_control(&out, &config, 3, 1, 0x10) == LUMI_KEYS_OK);
    expect(&nordic, "\x0b\xb3\x01\x10\x0b\xb3\x01\x10", 8);
    expect(&usb, "", 0);
    /* The record compares the whole config value, the filter its low byte. */
    config.slide_cc = 74 + 256;
    chord.slide[3] = 0;
    assert(lumi_midi_out_control(&out, &config, 3, 74, 0x10) == LUMI_KEYS_OK);
    expect(&nordic, "", 0);
    assert(chord.slide[3] == 0);
    config.slide_cc = 74;

    /* Channel pressure; send_two's third byte reaches the bend filter. */
    assert(lumi_midi_out_send_two(&out, &config, 0xD2, 0x40) == LUMI_KEYS_OK);
    assert(lumi_midi_out_send_two(&out, &config, 0xD2, 0x40) == LUMI_KEYS_OK);
    expect(&nordic, "\x0d\xd2\x40\x00", 4);
    assert(lumi_midi_out_send_two(&out, &config, 0x0100E0, 0x10) == LUMI_KEYS_OK);
    expect(&nordic, "\x0e\xe0\x10\x00", 4);
    assert(out.last_bend[0] == 0x0110);
    assert(lumi_midi_out_pitch_bend(&out, &config, 0, 0x0090) == LUMI_KEYS_OK); /* E0 10 01 again */
    expect(&nordic, "", 0);
    assert(out.bend[0].current == 0x0090);

    /* From a counter of 32 a bend only sets the target. */
    out.bend[2].counter = 32;
    assert(lumi_midi_out_pitch_bend(&out, &config, 2, 0x1234) == LUMI_KEYS_OK);
    assert(out.bend[2].target == 0x1234 && out.bend[2].current == 0x2000);
    expect(&nordic, "", 0);
    out.bend[2].counter = -1;
    assert(lumi_midi_out_pitch_bend(&out, &config, 2, 0x3FFF) == LUMI_KEYS_OK);
    expect(&nordic, "\x0e\xe2\x7f\x7f", 4);
    assert(lumi_midi_out_pitch_bend(&out, &config, 16, 0) == LUMI_KEYS_INVALID);

    /* 24 poly pressures are remembered; further notes always pass. */
    for (i = 0; i < 25; ++i)
        assert(lumi_midi_out_poly_pressure(&out, &config, 1, (uint8_t)(40 + i), 5) == LUMI_KEYS_OK);
    assert(drain(&nordic) == 100);
    for (i = 0; i < 25; ++i)
        assert(lumi_midi_out_poly_pressure(&out, &config, 1, (uint8_t)(40 + i), 5) == LUMI_KEYS_OK);
    expect(&nordic, "\x0a\xa1\x40\x05", 4);
    assert(out.poly[0][0] == 40 && out.poly[0][1] == 5 && out.poly[0][2] == 1);
    assert(lumi_midi_out_poly_pressure(&out, &config, 1, 40, 6) == LUMI_KEYS_OK);
    assert(drain(&nordic) == 4 && out.poly[0][1] == 6);

    /* A reset forgets the channel's values and every poly pressure. */
    assert(lumi_midi_out_reset_channel(&out, 2) == LUMI_KEYS_OK);
    assert(lumi_midi_out_send_two(&out, &config, 0xD2, 0x40) == LUMI_KEYS_OK);
    assert(lumi_midi_out_poly_pressure(&out, &config, 1, 40, 6) == LUMI_KEYS_OK);
    assert(drain(&nordic) == 8);
    assert(lumi_midi_out_reset_channel(&out, 16) == LUMI_KEYS_INVALID);
    out.filter = 0;
    assert(lumi_midi_out_send_two(&out, &config, 0xD2, 0x40) == LUMI_KEYS_OK);
    assert(lumi_midi_out_send_two(&out, &config, 0xD2, 0x40) == LUMI_KEYS_OK);
    assert(drain(&nordic) == 8);
}

static void test_sysex(void)
{
    static const uint8_t ping[] = {0xF0, 0x00, 0x21, 0x10, 0x48, 0x01, 0xF7};
    uint8_t message[8];
    lumi_midi_out before;
    unsigned int i;

    /* Collected, then routed in a 0x79 envelope, which is dropped. */
    setup(1);
    memcpy(message, ping, sizeof ping);
    assert(lumi_midi_out_raw(&out, &config, message, sizeof ping) == LUMI_KEYS_OK);
    assert(out.sysex_length == 0 && memcmp(out.sysex, ping, sizeof ping) == 0);
    expect(&usb, "", 0);
    expect(&nordic, "", 0);
    /* On the master block the inner bytes go out first, as a short message. */
    memcpy(message, "\xf0\x90\x3c\x40\xf7", 5);
    assert(lumi_midi_out_raw(&out, &config, message, 5) == LUMI_KEYS_OK);
    expect(&usb, "\x09\x90\x3c\x40", 4);
    expect(&nordic, "\x09\x90\x3c\x40", 4);
    assert(out.key_note[12] == 0x3c);

    /* An open SysEx takes every message; a first byte F7 ends nothing. */
    setup(0);
    memcpy(message, "\xf0\x01", 2);
    assert(lumi_midi_out_raw(&out, &config, message, 2) == LUMI_KEYS_OK);
    assert(lumi_midi_out_send(&out, &config, 0x90, 60, 100) == LUMI_KEYS_OK);
    message[0] = 0xF7;
    assert(lumi_midi_out_raw(&out, &config, message, 1) == LUMI_KEYS_OK);
    assert(out.sysex_length == 6);
    memcpy(message, "\x02\xf7", 2);
    assert(lumi_midi_out_raw(&out, &config, message, 2) == LUMI_KEYS_OK);
    assert(out.sysex_length == 0 && memcmp(out.sysex, "\xf0\x01\x90\x3c\x64\xf7\x02\xf7", 8) == 0);
    expect(&nordic, "", 0);

    /* F0 F7 in one call: stock does not return; here nothing changes. */
    memcpy(&before, &out, sizeof out);
    memcpy(message, "\xf0\x01\xf7\xf0\xf7", 5);
    assert(lumi_midi_out_raw(&out, &config, message, 5) == LUMI_KEYS_UNSUPPORTED);
    memcpy(message, "\xf0\xf7", 2);
    assert(lumi_midi_out_raw(&out, &config, message, 2) == LUMI_KEYS_UNSUPPORTED);
    assert(memcmp(&before, &out, sizeof out) == 0);
    /* Across two calls the F7 is a first byte. */
    message[0] = 0xF0;
    assert(lumi_midi_out_raw(&out, &config, message, 1) == LUMI_KEYS_OK);
    message[0] = 0xF7;
    assert(lumi_midi_out_raw(&out, &config, message, 1) == LUMI_KEYS_OK);
    assert(out.sysex_length == 2);

    /* 128 bytes without F7 fill the collector for good; a SysEx then goes to the router. */
    setup(0);
    message[0] = 0xF0;
    assert(lumi_midi_out_raw(&out, &config, message, 1) == LUMI_KEYS_OK);
    for (i = 1; i < 128; ++i) {
        message[0] = 0x01;
        assert(lumi_midi_out_raw(&out, &config, message, 1) == LUMI_KEYS_OK);
    }
    assert(out.sysex_length == 128);
    memcpy(message, ping, sizeof ping);
    assert(lumi_midi_out_raw(&out, &config, message, sizeof ping) == LUMI_KEYS_OK);
    expect(&nordic, "\x04\xf0\x00\x21\x04\x10\x48\x01\x05\xf7\x00\x00", 12);
    assert(out.sysex_length == 128);
    assert(lumi_midi_out_raw(NULL, &config, message, 1) == LUMI_KEYS_INVALID);
}

static void test_route_sysex(void)
{
    uint8_t message[8];

    setup(0);
    config.usb_active = 1;
    memcpy(message, "\xf0\x00\x21\x10\x77\x00\xf7", 7);
    assert(lumi_midi_out_route(&out, &config, message, 7) == LUMI_KEYS_OK); /* bit 6 clear */
    expect(&usb, "", 0);
    expect(&nordic, "\x04\xf0\x00\x21\x04\x10\x77\x00\x05\xf7\x00\x00", 12);
    message[5] = 0x40;
    assert(lumi_midi_out_route(&out, &config, message, 7) == LUMI_KEYS_OK);
    expect(&usb, "\x04\xf0\x00\x21\x04\x10\x77\x40\x05\xf7\x00\x00", 12);
    expect(&nordic, "\x04\xf0\x00\x21\x04\x10\x77\x40\x05\xf7\x00\x00", 12);
    message[4] = 0x79;
    assert(lumi_midi_out_route(&out, &config, message, 7) == LUMI_KEYS_OK);
    expect(&usb, "", 0);
    expect(&nordic, "", 0);
    message[4] = 0x10;
    assert(lumi_midi_out_route(&out, &config, message, 7) == LUMI_KEYS_OK);
    assert(drain(&usb) == 12);
    expect(&nordic, "", 0);
    config.usb_active = 0;
    assert(lumi_midi_out_route(&out, &config, message, 7) == LUMI_KEYS_OK);
    message[4] = 0x48;
    assert(lumi_midi_out_route(&out, &config, message, 7) == LUMI_KEYS_OK);
    expect(&usb, "", 0);
    assert(drain(&nordic) == 12);
    assert(lumi_midi_out_route(&out, &config, message, 0) == LUMI_KEYS_OK);
    expect(&nordic, "", 0);
}

static void test_usb_channels(void)
{
    uint8_t message[3];
    unsigned int i;

    setup(1);
    /* Channel 0 is outside the boot range 1..15 and passes as it is. */
    assert(lumi_midi_out_send(&out, &config, 0x90, 60, 100) == LUMI_KEYS_OK);
    expect(&usb, "\x09\x90\x3c\x64", 4);
    expect(&nordic, "\x09\x90\x3c\x64", 4);
    /* Channel 3 claims its own slot, and its note-off frees it again. */
    assert(lumi_midi_out_send(&out, &config, 0x93, 61, 100) == LUMI_KEYS_OK);
    assert(out.ports[0x41 + 9] == 0 && out.ports[0x41 + 10] == 3 && out.ports[0x41 + 11] == 0x81);
    assert(out.ports[0xA1 + 3] == 0 && out.ports[0xA1 + 4] == 3 && out.ports[0xA1 + 5] == 61);
    assert(lumi_midi_out_send(&out, &config, 0x83, 61, 0) == LUMI_KEYS_OK);
    assert(out.ports[0x41 + 11] == 0 && out.ports[0xA1 + 4] == 0xFF);
    assert(drain(&usb) == 8 && drain(&nordic) == 8);

    /* A channel held by another slot moves there, for the Nordic as well. */
    out.ports[0x41 + 3] = 0;
    out.ports[0x41 + 4] = 5;
    out.ports[0x41 + 5] = 0x81;
    message[0] = 0x95;
    message[1] = 62;
    message[2] = 100;
    assert(lumi_midi_out_raw(&out, &config, message, 3) == LUMI_KEYS_OK);
    assert(message[0] == 0x91 && out.ports[0x41 + 5] == 0x82);
    expect(&usb, "\x09\x91\x3e\x64", 4);
    expect(&nordic, "\x09\x91\x3e\x64", 4);

    /* 32 notes sounding: a further note-on is dropped for USB and the Nordic. */
    for (i = 0; i < 30; ++i)
        assert(lumi_midi_out_send(&out, &config, 0x90, (uint8_t)i, 1) == LUMI_KEYS_OK);
    assert(drain(&usb) == 120 && drain(&nordic) == 120);
    assert(lumi_midi_out_send(&out, &config, 0x90, 100, 1) == LUMI_KEYS_OK);
    expect(&usb, "", 0);
    expect(&nordic, "", 0);
    assert(lumi_midi_out_send(&out, &config, 0x80, 0, 0) == LUMI_KEYS_OK);
    assert(drain(&usb) == 4 && drain(&nordic) == 4);

    /* A new range for port 0 sends no note-offs and frees all its slots. */
    assert(lumi_midi_out_send(&out, &config, 0x94, 70, 1) == LUMI_KEYS_OK);
    assert(out.ports[0x41 + 14] == 0x81 && drain(&usb) == 4 && drain(&nordic) == 4);
    config.usb_channels = 0x52;
    assert(lumi_midi_out_send(&out, &config, 0xC0, 1, 0) == LUMI_KEYS_OK);
    expect(&usb, "\x0c\xc0\x01\x00", 4);
    assert(out.ports[0] == 0x52 && out.ports[0x41 + 14] == 0 && out.ports[0x41 + 5] == 0);
    assert(out.ports[0xA1 + 7] == 4 && out.ports[0xA1 + 8] == 70);
}

static void test_keys(void)
{
    setup(0);
    assert(lumi_midi_out_send(&out, &config, 0x90, 48, 1) == LUMI_KEYS_OK);
    assert(out.key_note[0] == 48 && out.notes[1] == 1u << 16);
    assert(lumi_midi_out_send(&out, &config, 0x80, 48, 0) == LUMI_KEYS_OK);
    assert(out.key_note[0] == 0xFF && out.notes[1] == 0);
    /* A note-off frees the last key showing its note. */
    out.key_note[3] = out.key_note[7] = 50;
    assert(lumi_midi_out_send(&out, &config, 0x80, 50, 0) == LUMI_KEYS_OK);
    assert(out.key_note[3] == 50 && out.key_note[7] == 0xFF);
    /* The lowest key follows octave, topology octave and transpose, saturated. */
    config.octave = 1;
    config.topology_octave = -1;
    config.transpose = 2;
    assert(lumi_midi_out_send(&out, &config, 0x91, 51, 1) == LUMI_KEYS_OK);
    assert(out.key_note[1] == 51);
    config.transpose = -100;
    assert(lumi_midi_out_send(&out, &config, 0x90, 5, 1) == LUMI_KEYS_OK);
    assert(out.key_note[5] == 5);
    out.keys_changed = 0;
    assert(lumi_midi_out_send(&out, &config, 0xB0, 1, 2) == LUMI_KEYS_OK);
    assert(out.keys_changed == 0);
    /* Below 0x80 too: a SysEx's inner bytes routed on the master block land here. */
    assert(lumi_midi_out_send(&out, &config, 0x30, 51, 0) == LUMI_KEYS_OK);
    assert(out.key_note[1] == 0xFF && out.keys_changed == 1);
    /* MIDI input's note-ons also set the key's colour, by the unmasked velocity. */
    config.transpose = 0;
    config.octave = config.topology_octave = 0;
    assert(out.key_colour[4] == 0xFFFFFFFFu);
    lumi_midi_out_track_keys(&out, &config, 0x90, 52, 255, 0);
    assert(out.key_note[4] == 52 && out.key_colour[4] == 0xFFFFFFFFu);
    lumi_midi_out_track_keys(&out, &config, 0x90, 52, 255, 1);
    assert(out.key_colour[4] == 3);
    lumi_midi_out_track_keys(&out, &config, 0x80, 52, 254, 1);
    assert(out.key_note[4] == 0xFF && out.key_colour[4] == 3);
}

int main(void)
{
    test_boot();
    test_filter();
    test_sysex();
    test_route_sysex();
    test_usb_channels();
    test_keys();
    puts("lumi_midi_out: senders, filter, SysEx collector, routing, USB channel slots and LED keys passed");
    return 0;
}
