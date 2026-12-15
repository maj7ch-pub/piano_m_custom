/* Batch l1 (docs/fixes/l1.md), built with the fixes on: the octave slide's black keys
 * (LED L13). A lit black key under an unlit white key is dark through the slide, as a lit
 * black key under a lit white key is in stock; nothing else of the slide changes. The
 * lighting is driven as in tests/test_lumi_lighting.c.
 */
#include "lumi_config.h"
#include "lumi_fix.h"
#include "lumi_keys.h"
#include "lumi_lighting.h"

#include "../src/lumi_argb.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define BASE LUMI_LEDS_ADDRESS
#define SR1 0x40005414u
#define DARK 0xFF000000u
#define LIT 0xFFFFFFFFu
#define BLACK_KEYS 0x54A54Au
#define OCTAVE_ON 0x3C

static void store32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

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

static void run(uint32_t tick)
{
    env.tick = tick;
    assert(lumi_lighting_task(&lighting, &env) == LUMI_KEYS_OK);
}

/* Stock's own key colours (mode 0) of a scale and root, settled, then the octave changed at
 * tick 6000 and the frame of 6000 + dt run. */
static void slide_frame(int32_t scale, int32_t root, int32_t octave, uint32_t dt)
{
    unsigned int i;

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
    lumi_config_table_set(&config.table, 22, scale);
    lumi_config_table_set(&config.table, 27, root);
    for (i = 0; i < 20; ++i)
        run(5000 + 40 * i);
    lumi_config_table_set(&config.table, 4, octave);
    run(6000);
    run(6000 + dt);
}

/* What refresh() puts on key k's LED: the overlay over the frame, the alpha dropped. */
static uint32_t led(unsigned int k)
{
    return lumi_argb_blend(frame[k], lighting.overlay[k]) & 0xFFFFFFu;
}

/* C minor: E flat, A flat and B flat (keys 3, 8, 10 and an octave up) are lit, the white
 * keys above them are not. Stock shows them at full in every frame of the slide. */
static void test_led_l13_lit_black_key_under_an_unlit_white(void)
{
    static const uint8_t lit[6] = {3, 8, 10, 15, 20, 22};
    uint32_t dt;
    unsigned int i, k;
    int32_t octave;

    for (octave = -1; octave <= 1; octave += 2)
        for (dt = 80; dt <= 320; dt += 40) {
            slide_frame(1, 0, octave, dt);
            assert(lighting.ui[OCTAVE_ON] == 1);
            for (i = 0; i < 6; ++i) {
                k = lit[i];
                assert(frame[k] == LIT && frame[k + 1] >> 24 == 0);
                assert(lighting.overlay[k] == DARK && led(k) == 0);
            }
            /* The other black keys are unlit under a lit white key: dark as in stock. */
            for (k = 1; k < 24; ++k)
                if ((BLACK_KEYS >> k & 1u) && frame[k] >> 24 == 0)
                    assert(frame[k + 1] == LIT && lighting.overlay[k] == DARK && led(k) == 0);
        }
    /* Before the slide it fades out and after it fades in, both as in stock. */
    slide_frame(1, 0, -1, 40);
    assert(lighting.overlay[3] == 0xFF323232u && led(3) == 0x323232u);
    slide_frame(1, 0, -1, 360);
    assert(lighting.saved[3] == LIT && lighting.overlay[3] == 0xFF333333u && led(3) == 0x333333u);
    slide_frame(1, 0, -1, 400);
    assert(lighting.ui[OCTAVE_ON] == 0 && frame[3] == LIT);
}

/* The well-formed neighbours keep stock's words. C major, up: no black key is lit and none
 * lights. D major, down: C sharp and F sharp are lit under a lit white key and dark in the
 * slide, as stock has them. */
static void test_led_l13_other_black_keys_as_stock(void)
{
    uint32_t dt, own, above;
    unsigned int k, root;

    for (root = 0; root <= 2; root += 2)
        for (dt = 80; dt <= 320; dt += 40) {
            slide_frame(0, (int32_t)root, root != 0 ? -1 : 1, dt);
            assert(lighting.ui[OCTAVE_ON] == 1);
            assert(frame[1] >> 24 == (root != 0 ? 0xFFu : 0) && frame[6] >> 24 == frame[1] >> 24);
            for (k = 1; k < 23; ++k)
                if (BLACK_KEYS >> k & 1u) {
                    own = frame[k] >> 24;
                    above = frame[k + 1] >> 24;
                    assert(own <= above);
                    assert(lighting.overlay[k] == above << 24 && led(k) == 0);
                }
        }
}

int main(void)
{
    test_led_l13_lit_black_key_under_an_unlit_white();
    test_led_l13_other_black_keys_as_stock();
    puts("test_fix_l1: ok");
    return 0;
}
