#include "lumi_lighting.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define BASE LUMI_LEDS_ADDRESS
#define SR1 0x40005414u
#define DARK 0xFF000000u

/* The overlay state object's fields. */
#define STATE_START 0x00
#define STATE_END 0x04
#define STATE_ON 0x08
#define LOAD_START 0x14
#define LOAD_END 0x18
#define LOAD_ON 0x1C
#define FADE_START 0x20
#define FADE_ON 0x24
#define FADE_USB 0x25
#define LINK_TIME 0x28
#define LINK_PHASE 0x2C
#define LINK_ON 0x2D
#define USB_TIME 0x30
#define USB_PHASE 0x34
#define USB_ON 0x35
#define OCTAVE 0x38
#define OCTAVE_ON 0x3C

/* A bus whose I2C always answers at once: SR1 shows SB, ADDR and TxE. */
static uint32_t bus_read(void *context, uint32_t address)
{
    (void)context;
    return address == SR1 ? 0x83u : 0;
}

static void bus_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    (void)address;
    (void)value;
}

static void bus_write_byte(void *context, uint32_t address, uint8_t value)
{
    (void)context;
    (void)address;
    (void)value;
}

static const lumi_leds_bus bus = {NULL, bus_read, bus_write, bus_write_byte};
static uint32_t frame[LUMI_LEDS_FRAME];
static const lumi_leds_env leds_env = {BASE, frame, &bus};
static lumi_leds leds;
static lumi_config config;
static lumi_keys keys;
static uint8_t buffer[512];
static lumi_queue nordic;
static uint8_t key_note[LUMI_LIGHTING_KEYS], repaint;
static uint32_t notes[4], activity;
static float brightness;
static lumi_lighting lighting;
static lumi_lighting_env env;

static uint32_t load32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void store32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

/* Configuration 0's three drivers, defaults, nothing sounding, tick 5000. */
static void setup(void)
{
    lumi_leds_init(&leds);
    leds.block[LUMI_LEDS_CONFIGURATION] = 0;
    store32(leds.block + LUMI_LEDS_DRIVERS, BASE + 0x004);
    store32(leds.block + LUMI_LEDS_DRIVERS + 4, BASE + 0x02C);
    store32(leds.block + LUMI_LEDS_DRIVERS + 8, BASE + 0x054);
    memset(frame, 0, sizeof frame);
    lumi_config_init(&config);
    memset(&keys, 0, sizeof keys);
    lumi_queue_init(&nordic, buffer, sizeof buffer);
    memset(key_note, 0xFF, sizeof key_note);
    memset(notes, 0, sizeof notes);
    repaint = 1;
    activity = 0;
    brightness = 1.0f;
    lumi_lighting_init(&lighting);
    memset(&env, 0, sizeof env);
    env.leds = &leds;
    env.leds_env = &leds_env;
    env.config = &config.table;
    env.keys = &keys;
    env.nordic = &nordic;
    env.key_note = key_note;
    env.notes = notes;
    env.repaint = &repaint;
    env.brightness = &brightness;
    env.activity = &activity;
    env.scale_leds = 1;
    env.program = 1;
    env.tick = 5000;
}

static void run(void)
{
    assert(lumi_lighting_task(&lighting, &env) == LUMI_KEYS_OK);
    assert(repaint == 0);
}

/* The SysEx bytes the Nordic queue holds, from its USB-MIDI events. */
static unsigned int take(uint8_t *out, unsigned int max)
{
    uint8_t event[4];
    unsigned int n = 0, count, i;

    while (lumi_queue_used(&nordic) >= 4) {
        lumi_queue_read(&nordic, event, 4);
        count = event[0] == 4 || event[0] == 7 ? 3 : event[0] == 6 ? 2 : 1;
        for (i = 0; i < count; ++i)
            if (n < max)
                out[n++] = event[1 + i];
    }
    return n;
}

static void expect_word(const uint8_t *m, uint8_t index, uint32_t w)
{
    const uint8_t head[7] = {0xF0, 0x00, 0x21, 0x10, 0x2B, index, 0x00};

    assert(memcmp(m, head, sizeof head) == 0);
    assert(m[7] == ((w >> 17) & 0x7Fu) && m[8] == ((w >> 9) & 0x7Fu) && m[9] == ((w >> 1) & 0x7Fu));
    assert(m[10] == 0xF7);
}

static int is_black(unsigned int k)
{
    return (0x54A54Au >> k) & 1u;
}

static void test_tables(void)
{
    unsigned int i;

    /* The masks' last 46 halfwords are the flash of the sweep's first 23 words. */
    for (i = 210; i < LUMI_LIGHTING_MASK_COUNT; ++i)
        assert(lumi_lighting_masks[i] ==
               (uint16_t)(lumi_lighting_load_sweep[(i - 210) / 2] >> ((i - 210) % 2 ? 16 : 0)));
    assert(lumi_lighting_masks[0] == 0x0AB5u); /* the major scale */
}

static void test_null(void)
{
    lumi_lighting_env broken;

    setup();
    assert(lumi_lighting_task(NULL, &env) == LUMI_KEYS_INVALID);
    assert(lumi_lighting_task(&lighting, NULL) == LUMI_KEYS_INVALID);
    broken = env;
    broken.notes = NULL;
    assert(lumi_lighting_task(&lighting, &broken) == LUMI_KEYS_INVALID);
    broken = env;
    broken.activity = NULL;
    assert(lumi_lighting_task(&lighting, &broken) == LUMI_KEYS_INVALID);
    assert(lumi_lighting_ui(&lighting, NULL) == LUMI_KEYS_INVALID);
    assert(repaint == 1 && lumi_queue_used(&nordic) == 0 && lighting.ui_guard == 0);
    lumi_lighting_init(NULL);
    /* Without drivers lumi_leds stops the refresh, and the task with it. */
    store32(leds.block + LUMI_LEDS_DRIVERS, 0);
    assert(lumi_lighting_task(&lighting, &env) == LUMI_KEYS_UNSUPPORTED && repaint == 1);
}

static void test_state5(void)
{
    uint8_t m[32];

    setup();
    env.state71 = 5;
    frame[0] = 0x00123456u;
    frame[24] = 0xFF8040A2u;
    frame[25] = 0x00010203u;
    brightness = 0.25f;
    run();
    /* The frame as it is, at full brightness. */
    assert(frame[0] == 0x00123456u && leds.block[LUMI_LEDS_BRIGHTNESS] == 255);
    assert(take(m, sizeof m) == 22);
    expect_word(m, 0, 0xFF8040A2u);
    expect_word(m + 11, 1, 0x00010203u);
    assert(lighting.sent_a == 0xFF8040A2u && lighting.sent_b == 0x00010203u);
    /* Only changed words go out; a saving keeps the drivers as they are. */
    frame[25] = 0x00010202u;
    env.saving = 1;
    leds.block[LUMI_LEDS_BRIGHTNESS] = 7;
    repaint = 1;
    run();
    assert(leds.block[LUMI_LEDS_BRIGHTNESS] == 7);
    assert(take(m, sizeof m) == 11);
    expect_word(m, 1, 0x00010202u);
    assert(lighting.ui_guard == 0); /* no overlay parts */
}

static void test_piano(void)
{
    static const uint32_t level[6] = {0xD2, 0xA5, 0x78, 0x4B, 0x1E, 0};
    unsigned int i, k;

    setup();
    lumi_config_table_set(&config.table, 100, 2);
    notes[2] = 7;
    for (i = 0; i < 6; ++i) {
        run();
        assert(lighting.mode_byte == 2 && lighting.level == level[i]);
    }
    assert(notes[2] == 0);
    run();
    for (k = 0; k < LUMI_LIGHTING_KEYS; ++k) {
        assert(frame[k] == (is_black(k) ? 0 : 0xFFFFFFFFu));
        assert(lighting.crossfade[k] == frame[k]);
    }
    assert(lighting.mode3 == 0 && leds.block[LUMI_LEDS_BRIGHTNESS] == 255);
    /* No key colours: the frame stays. */
    env.scale_leds = 0;
    frame[0] = 5;
    run();
    assert(frame[0] == 5);
}

static void test_scale(void)
{
    unsigned int i;

    setup();
    lumi_config_table_set(&config.table, 100, 1);
    for (i = 0; i < 7; ++i)
        run();
    /* Config 22's major scale from root 0: the root config 35, scale notes
     * config 34, the rest dark. */
    assert(frame[0] == (uint32_t)lumi_config_table_value(&config.table, 35));
    assert(frame[2] == (uint32_t)lumi_config_table_value(&config.table, 34));
    assert(frame[1] == 0 && frame[12] == frame[0] && frame[14] == frame[2]);
    /* Mode 3 restores full brightness. */
    lumi_config_table_set(&config.table, 100, 3);
    brightness = 0.5f;
    run();
    assert(lighting.mode3 == 1 && brightness == 1.0f && lighting.level == 0xD2);
}

static void test_press(void)
{
    static const uint8_t fade[4] = {0xB3, 0x67, 0x1B, 0};
    unsigned int i;

    setup();
    key_note[3] = 60;
    run();
    /* A sounding key: idle reset, dimming up to its limit, the press colour
     * (no pressure, no glide: white). */
    assert(lighting.idle == 0x120 && lighting.dim == 0x34);
    assert(lighting.fade[3] == 0xFF && frame[3] == 0xFFFFFFFFu);
    key_note[3] = 0xFF;
    for (i = 0; i < 4; ++i) {
        run();
        assert(lighting.fade[3] == fade[i] && lighting.idle == 0x120 - 24 * (i + 1));
    }
    assert(frame[3] == 0);
    /* Activity in mode 1 of lumi_midi_in. */
    env.mode = 1;
    env.tick = 5100;
    run();
    assert(activity == 5100);
}

static void test_octave(void)
{
    unsigned int i, k;
    uint32_t c;

    setup();
    lumi_config_table_set(&config.table, 100, 2);
    for (i = 0; i < 7; ++i)
        run();
    lumi_config_table_set(&config.table, 4, 1);
    env.tick = 6000;
    run();
    assert(lighting.time == 6000 && lighting.direction == 1 && load32(lighting.ui + OCTAVE) == 1);
    assert(lighting.ui[OCTAVE_ON] == 0 && lighting.saved[0] == 0xFFFFFFFFu && lighting.black[0] == 0);
    /* Up: the low half's white keys dim. */
    env.tick = 6010;
    run();
    c = lighting.overlay[0];
    assert(lighting.ui[OCTAVE_ON] == 1 && c >> 24 == 0xFF && (c & 0xFFu) > 0 && (c & 0xFFu) < 0xFF);
    assert(((c >> 8) & 0xFFu) == (c & 0xFFu) && ((c >> 16) & 0xFFu) == (c & 0xFFu));
    assert(lighting.overlay[12] == 0 && lighting.overlay[1] == 0);
    /* The slide: the saved black keys take their upper neighbours. */
    env.tick = 6100;
    run();
    for (k = 1; k < 23; ++k)
        if (is_black(k))
            assert(lighting.saved[k] == 0xFFFFFFFFu);
    assert(lighting.overlay[1] == DARK && lighting.ui[OCTAVE_ON] == 1);
    /* The restore, then the end. */
    env.tick = 6360;
    run();
    assert(lighting.saved[1] == 0 && lighting.ui[OCTAVE_ON] == 1);
    env.tick = 6400;
    run();
    assert(lighting.ui[OCTAVE_ON] == 0);
    lumi_config_table_set(&config.table, 4, 0);
    run();
    assert(lighting.direction == 0 && lighting.time == 6400);
}

static void test_rings(void)
{
    setup();
    env.usb_mode = 2;
    run();
    /* Phase 0: the ring is the centre pixel. */
    assert(lighting.ui[USB_ON] == 1 && lighting.ui[USB_PHASE] == 5);
    assert(lighting.overlay[24 + 12] == 0xFF1E1EFFu && lighting.overlay[24 + 11] == DARK);
    assert(lighting.overlay[0] == DARK);
    run();
    assert(lighting.ui[USB_PHASE] == 10);
    env.usb_state = 1;
    run();
    assert(lighting.ui[USB_ON] == 0 && lighting.ui[USB_PHASE] == 0);

    setup();
    env.program = 0;
    run();
    assert(lighting.link == 2 && lighting.ui[LINK_ON] == 1 && lighting.ui[LINK_PHASE] == 5);
    store32(lighting.ui + LINK_TIME, 4000);
    run();
    assert(lighting.ui[LINK_ON] == 0 && lighting.ui[LINK_PHASE] == 0);
}

static void test_fade(void)
{
    setup();
    env.usb_state = 1;
    run();
    assert(lighting.ui[FADE_USB] == 1 && load32(lighting.ui + FADE_START) == 5000);
    assert(lighting.ui[FADE_ON] == 1 && lighting.overlay[0] == DARK && lighting.overlay[23] == DARK);
    env.tick = 6000;
    run();
    assert(lighting.overlay[0] == 0x7F000000u && load32(lighting.ui + FADE_START) == 5000);
    env.tick = 7000;
    run();
    assert(lighting.ui[FADE_ON] == 0);
    /* Not before tick 3000. */
    setup();
    env.tick = 2000;
    env.usb_mode = 1;
    run();
    assert(lighting.ui[FADE_USB] == 1 && lighting.ui[FADE_ON] == 0);
}

static void test_sweeps(void)
{
    setup();
    lighting.ui[0x10] = 0xAB;
    assert(lumi_lighting_ui(&lighting, &env) == LUMI_KEYS_OK);
    assert(lighting.ui_guard == 1 && lighting.ui[0x10] == 0xAB && lighting.ui[LOAD_ON] == 1);
    assert(load32(lighting.ui + LOAD_START) == 5000 && load32(lighting.ui + LOAD_END) == 6000);
    assert(load32(lighting.ui + USB_TIME) == 5000 && load32(lighting.ui + LINK_TIME) == 5000);
    env.tick = 5500;
    run();
    assert(lighting.overlay[23] == lumi_lighting_load_sweep[47] && lighting.overlay[0] == lumi_lighting_load_sweep[70]);
    env.tick = 6000;
    run();
    assert(lighting.overlay[23] == DARK && lighting.ui[LOAD_ON] == 0);

    setup();
    run();
    env.nordic_state = 1;
    env.tick = 5001;
    run();
    assert(load32(lighting.ui + STATE_START) == 5501 && load32(lighting.ui + STATE_END) == 7001);
    assert(lighting.ui[STATE_ON] == 0 && lighting.previous == 1);
    env.tick = 6001;
    run();
    assert(lighting.ui[STATE_ON] == 1);
    assert(lighting.overlay[0] == lumi_lighting_link_sweep[88] && lighting.overlay[23] == lumi_lighting_link_sweep[111]);
}

static void test_overlay(void)
{
    unsigned int i;

    setup();
    memset(lighting.ui, 0xCD, sizeof lighting.ui);
    assert(lumi_lighting_overlay(NULL) == LUMI_KEYS_INVALID && lighting.ui_guard == 0);
    assert(lumi_lighting_overlay(&lighting) == LUMI_KEYS_OK && lighting.ui_guard == 1);
    for (i = 0; i < sizeof lighting.ui; ++i)
        assert(lighting.ui[i] == (i >= 0x10 && i < 0x14 ? 0xCD : 0));
    /* Only on its first use. */
    lighting.ui[0] = 0x11;
    assert(lumi_lighting_overlay(&lighting) == LUMI_KEYS_OK && lighting.ui[0] == 0x11);
    assert(repaint == 1 && lumi_queue_used(&nordic) == 0);
}

int main(void)
{
    test_tables();
    test_null();
    test_state5();
    test_piano();
    test_scale();
    test_press();
    test_octave();
    test_rings();
    test_fade();
    test_sweeps();
    test_overlay();
    puts("lumi_lighting: ok");
    return 0;
}
