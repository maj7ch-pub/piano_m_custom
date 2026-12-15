/* Offline: the integrated constructor through lumi_construct_map onto typed
 * state. The input's bus serves only what lies outside stock's RAM (flash,
 * FLASH registers, GPIO); its bindings are stock INPUT data, never
 * replacement defaults. Typed state starts as production's will: zero, and
 * the Nordic block's .data values. */
#include "lumi_construct_map.h"
#include "lumi_construct_shared.h"

#include <stddef.h>

static lumi_vm vm;
static lumi_midi_out out;
static lumi_midi_in in;
static lumi_chord chord;
static lumi_config config;
static lumi_keys keys;
static lumi_sensor_pair sides[LUMI_SENSOR_KEYS];
static lumi_topology topology;
static lumi_store store;
static lumi_leds leds;
static lumi_lighting lighting;
static lumi_nordic nordic;
static lumi_scan scan;
static lumi_consumer consumer;
static lumi_buttons buttons;
static lumi_usb usb;
static lumi_service service;
static lumi_construct_backing backing;
static lumi_midi_out_config route;
static lumi_midi_in_bus in_bus;
static lumi_midi_in_env in_env;
static lumi_vm_hooks hooks;
static lumi_vm_env vm_env;
static lumi_address_bus outside;
static lumi_construct_map map;
static lumi_construct_env body;
static lumi_construct_native_env native;

static uint32_t timer(void *context)
{
    (void)context;
    return 0;
}

static void ui_refresh(void *context)
{
    (void)context;
}

static void trap(void *context)
{
    (void)context;
    for (;;) { }
}

static void clear(void *object, size_t size)
{
    unsigned char *at = object;

    while (size-- > 0)
        *at++ = 0;
}

static void reset(void)
{
    clear(&vm, sizeof vm);
    clear(&out, sizeof out);
    clear(&in, sizeof in);
    clear(&chord, sizeof chord);
    clear(&config, sizeof config);
    clear(&keys, sizeof keys);
    clear(sides, sizeof sides);
    clear(&topology, sizeof topology);
    clear(&store, sizeof store);
    clear(&leds, sizeof leds);
    clear(&lighting, sizeof lighting);
    clear(&scan, sizeof scan);
    clear(&consumer, sizeof consumer);
    clear(&buttons, sizeof buttons);
    clear(&usb, sizeof usb);
    clear(&service, sizeof service);
    clear(&backing, sizeof backing);
    lumi_nordic_init(&nordic);
    in_env = (lumi_midi_in_env){&out, &route, &topology, NULL, &config.table, &in_bus, NULL, 0};
    hooks = (lumi_vm_hooks){NULL, timer, ui_refresh};
    vm_env = (lumi_vm_env){&out, &route, &chord, &config, &keys, sides, &topology, &in, &in_env, &store, &hooks, 0};
}

int construct_map_fixture(const lumi_construct_native_env *input)
{
    lumi_construct_shared_env env;

    reset();
    outside = (lumi_address_bus){input->body->context, input->body->read, input->body->write};
    map = (lumi_construct_map){&vm, &vm_env, &leds, &lighting, &nordic, &scan, &consumer, &buttons, &usb,
                               &service, &backing, &outside, 0, 0, 0};
    body = *input->body;
    body.context = &map;
    body.read = lumi_construct_map_read;
    body.write = lumi_construct_map_write;
    native = *input;
    native.body = &body;
    env = (lumi_construct_shared_env){&native, 0x080300ACu, 0x08030F71u, 0x08031B6Eu, 0x145B, 0x08030F5Du,
                                      input->body->store_signature, 0x08022889u, NULL, trap};
    return lumi_construct_with_shared(&env);
}

/* After a construction: stock's RAM as the map holds it, and whether it holds
 * each byte (1) or refuses it (0). On a copy: these reads are not the
 * constructor's. */
void construct_map_fixture_dump(uint8_t *ram, uint8_t *held)
{
    lumi_construct_map view = map;
    uint32_t i;

    view.outside = NULL;
    for (i = 0; i < LUMI_CONSTRUCT_RAM_END - LUMI_CONSTRUCT_RAM; ++i) {
        view.refusals = 0;
        ram[i] = (uint8_t)lumi_construct_map_read(&view, LUMI_CONSTRUCT_RAM + i, 1);
        held[i] = view.refusals == 0;
    }
}

uint32_t construct_map_fixture_refusals(uint32_t *first)
{
    *first = map.refused;
    return map.refusals;
}
