/* The dead-work fixes of batch b1 (docs/fixes/b1.md), built with the fixes on: for each, the
 * work that is no longer done, and that what the work was done beside keeps stock's result.
 */
#include "lumi_chord.h"
#include "lumi_clock.h"
#include "lumi_config.h"
#include "lumi_keys.h"
#include "lumi_midi_in.h"
#include "lumi_midi_out.h"
#include "lumi_stock_transform.h"
#include "lumi_topology.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* ---- V4: pass 0 no longer shapes the side signals ---- */

static lumi_keys engine;
static lumi_sensor_pair pairs[24];

static void test_shaped_sides(void)
{
    const float reference[3] = {0, 0, 0};
    lumi_keys_config config;
    lumi_keys_result result;
    unsigned int i, frame, strikes = 0;

    lumi_keys_config_defaults(&config);
    assert(lumi_keys_init(&engine, &config, reference) == LUMI_KEYS_OK);
    memset(pairs, 0, sizeof pairs);
    /* A white and a black key pressed: stock stores a shaped value for each side. */
    pairs[0].side[0] = 1000;
    pairs[0].side[1] = 1400;
    pairs[1].side[0] = pairs[1].side[1] = 2000;
    assert(lumi_stock_transform(1000, 0, NULL) > 0.0f && lumi_stock_transform(2000, 1, NULL) > 0.0f);
    for (frame = 0; frame < 12; ++frame) {
        assert(lumi_keys_step_pairs(&engine, pairs, 0, &result) == LUMI_KEYS_OK);
        for (i = 0; i < result.count; ++i)
            strikes += result.event[i].kind == LUMI_KEYS_NOTE_ON;
        for (i = 0; i < 24; ++i)
            assert(engine.key[i].sensor_transform[0] == 0.0f && engine.key[i].sensor_transform[1] == 0.0f);
    }
    /* The keys strike as they did. */
    assert(strikes == 2 && engine.key[0].state == LUMI_KEYS_HELD && engine.key[1].state == LUMI_KEYS_HELD);
}

/* ---- I34: a short message from USB no longer reads USB active ---- */

static uint8_t usb_storage[1024], nordic_storage[1024], usb_in_storage[256], nordic_in_storage[256];
static lumi_queue usb_out, nordic_out, usb_in, nordic_in;
static lumi_chord chord;
static lumi_midi_out out;
static lumi_midi_out_config route;
static lumi_topology topology;
static lumi_clock beat_clock;
static lumi_config_table table;
static lumi_midi_in in;
static lumi_midi_in_env env;
static unsigned int active_reads;

static int32_t input(void *context, lumi_midi_out_input which)
{
    (void)context;
    if (which == LUMI_MIDI_OUT_USB_ACTIVE) {
        ++active_reads;
        return 1;
    }
    return 0;
}

static uint32_t bus_read(void *context, uint32_t address, unsigned int size)
{
    (void)context;
    (void)address;
    (void)size;
    return 0;
}

static void bus_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    (void)address;
    (void)value;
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

static const lumi_midi_out_inputs inputs = {NULL, input};
static const lumi_midi_in_bus bus = {NULL, bus_read, bus_write};
static const lumi_midi_in_hooks hooks = {{NULL, push_event}, NULL, packet, button, save};

static void feed(lumi_queue *queue, uint8_t code, uint8_t b1, uint8_t b2, uint8_t b3)
{
    uint8_t bytes[4];

    bytes[0] = code;
    bytes[1] = b1;
    bytes[2] = b2;
    bytes[3] = b3;
    lumi_queue_append(queue, bytes, 4);
}

static void test_usb_active_read(void)
{
    lumi_queue_init(&usb_out, usb_storage, sizeof usb_storage);
    lumi_queue_init(&nordic_out, nordic_storage, sizeof nordic_storage);
    lumi_queue_init(&usb_in, usb_in_storage, sizeof usb_in_storage);
    lumi_queue_init(&nordic_in, nordic_in_storage, sizeof nordic_in_storage);
    lumi_chord_init(&chord);
    lumi_midi_out_init(&out, &usb_out, &nordic_out, &chord);
    lumi_midi_out_config_defaults(&route);
    route.inputs = &inputs;
    lumi_topology_init(&topology);
    topology.image[LUMI_TOPOLOGY_COUNT] = 1;
    lumi_topology_record(&topology, 0)[LUMI_TOPOLOGY_MASTER] = 1;
    lumi_clock_init(&beat_clock);
    lumi_config_table_reset(&table);
    lumi_midi_in_init(&in);
    env.out = &out;
    env.route = &route;
    env.topology = &topology;
    env.clock = &beat_clock;
    env.table = &table;
    env.bus = &bus;
    env.hooks = &hooks;
    env.tick = 1234;

    /* From USB: not read; the note goes on to the Nordic and ends the idle time as before. */
    feed(&usb_in, 0x09, 0x90, 0x3C, 0x64);
    assert(lumi_midi_in_usb(&in, &usb_in, &env) == LUMI_KEYS_OK);
    assert(active_reads == 0);
    assert(lumi_queue_used(&nordic_out) == 4 && lumi_queue_used(&usb_out) == 0 && in.activity == 1234);
    /* From the Nordic: read, as the message goes on to USB when it is active. */
    feed(&nordic_in, 0x09, 0x90, 0x3E, 0x64);
    assert(lumi_midi_in_nordic(&in, &nordic_in, &env) == LUMI_KEYS_OK);
    assert(active_reads == 1);
    assert(lumi_queue_used(&usb_out) == 4 && lumi_queue_used(&nordic_out) == 4);
}

int main(void)
{
    test_shaped_sides();
    test_usb_active_read();
    puts("test_fix_b1: ok");
    return 0;
}
