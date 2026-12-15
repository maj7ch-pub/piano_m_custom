/* Offline: the direct constructor (lumi_application_construct) against the
 * address-map constructor (lumi_construct_with_shared through
 * lumi_construct_map), for scripts/construct_direct_differential.py. Both run
 * on the binding's objects from production's start: zero, then
 * lumi_application_state_start. The device's buses forward to the harness's
 * model of flash, FLASH registers and GPIO; the map's outside bus does the
 * same. The map and its backing are this fixture's own. */
#include "lumi_application_state.h"
#include "lumi_construct_map.h"
#include "lumi_construct_shared.h"
#include "lumi_vm_core.h"

#include <stddef.h>

static lumi_address_bus forward;

static uint32_t forward_read(void *context, uint32_t address, unsigned int size)
{
    (void)context;
    return forward.read(forward.context, address, size);
}

static void forward_write(void *context, uint32_t address, unsigned int size, uint32_t value)
{
    (void)context;
    forward.write(forward.context, address, size, value);
}

static void forward_word(void *context, uint32_t address, uint32_t value)
{
    forward_write(context, address, 4, value);
}

static uint32_t boot_read(void *context, uint32_t address)
{
    return forward_read(context, address, 4);
}

static void trap(void *context)
{
    (void)context;
    __builtin_trap();
}

static void boot_write(void *context, uint32_t address, uint32_t value)
{
    (void)address;
    (void)value;
    trap(context);
}

static void boot_write_byte(void *context, uint32_t address, uint8_t value)
{
    (void)address;
    (void)value;
    trap(context);
}

static const lumi_boot_bus boot_bus = {NULL, boot_read, boot_write, boot_write_byte};

const lumi_midi_in_bus lumi_state_in_bus = {NULL, forward_read, forward_word};
const lumi_store_bus lumi_state_store_bus = {NULL, forward_read, forward_word, trap};
const lumi_usb_bus lumi_state_usb_bus = {0};
const lumi_service_bus lumi_state_service_bus = {0};
const lumi_leds_env lumi_state_leds_env = {0, &lumi_state_in.leds[0][0], NULL};
const lumi_nordic_env lumi_state_nordic_env = {0};

/* lumi_application.c is the device's; nothing here reaches these. */
void lumi_application_usb_wait(void *context, uint32_t ticks)
{
    (void)ticks;
    trap(context);
}

void lumi_application_stop(int status)
{
    (void)status;
    __builtin_trap();
}

#if !defined(__arm__) && !defined(__thumb__)
/* lumi_tasks.c's is an ARM shim that passes the caller's s16. */
void lumi_task_lighting(void *context)
{
    trap(context);
}
#endif

static const struct {
    const char *name;
    void *at;
    size_t size;
} objects[] = {
#define OBJECT(name, object) {name, &(object), sizeof(object)}
    OBJECT("vm", lumi_state_vm),
    OBJECT("out", lumi_state_out),
    OBJECT("in", lumi_state_in),
    OBJECT("chord", lumi_state_chord),
    OBJECT("config", lumi_state_config),
    OBJECT("keys", lumi_state_keys),
    OBJECT("sides", lumi_state_sides),
    OBJECT("topology", lumi_state_topology),
    OBJECT("store", lumi_state_store),
    OBJECT("leds", lumi_state_leds),
    OBJECT("lighting", lumi_state_lighting),
    OBJECT("nordic", lumi_state_nordic),
    OBJECT("scan", lumi_state_scan),
    OBJECT("consumer", lumi_state_consumer),
    OBJECT("buttons", lumi_state_buttons),
    OBJECT("usb", lumi_state_usb),
    OBJECT("service", lumi_state_service),
    OBJECT("clock", lumi_state_clock),
    OBJECT("sched", lumi_state_sched),
    OBJECT("boot", lumi_state_boot),
#undef OBJECT
};
#define OBJECTS (sizeof objects / sizeof objects[0])

static lumi_construct_backing backing;
static lumi_construct_map map;
static lumi_construct_env body;
static lumi_construct_native_env native;

uint32_t construct_direct_fixture_objects(void)
{
    return OBJECTS;
}

const char *construct_direct_fixture_name(uint32_t i)
{
    return objects[i].name;
}

uint32_t construct_direct_fixture_object_size(uint32_t i)
{
    return (uint32_t)objects[i].size;
}

uint32_t construct_direct_fixture_size(void)
{
    uint32_t i, size = 0;

    for (i = 0; i < OBJECTS; ++i)
        size += (uint32_t)objects[i].size;
    return size;
}

void construct_direct_fixture_save(uint8_t *to)
{
    uint32_t i;
    size_t k;

    for (i = 0; i < OBJECTS; ++i)
        for (k = 0; k < objects[i].size; ++k)
            *to++ = ((const uint8_t *)objects[i].at)[k];
}

static void clear(void *object, size_t size)
{
    unsigned char *at = object;

    while (size-- > 0)
        *at++ = 0;
}

/* Production's startup: zeroed memory, then the binding's start. The input's
 * bus is the harness's model of what lies outside RAM. */
void construct_direct_fixture_start(const lumi_construct_native_env *input)
{
    uint32_t i;

    for (i = 0; i < OBJECTS; ++i)
        clear(objects[i].at, objects[i].size);
    clear(&backing, sizeof backing);
    clear(&map, sizeof map);
    lumi_application_state_start();
    forward = (lumi_address_bus){input->body->context, input->body->read, input->body->write};
}

/* The oracle: the constructor through the address map over the binding's
 * objects, as construct_map_differential.py checks it against stock. */
int construct_direct_fixture_oracle(const lumi_construct_native_env *input)
{
    lumi_construct_shared_env env;

    construct_direct_fixture_start(input);
    map = (lumi_construct_map){
        &lumi_state_vm, &lumi_state_vm_env, &lumi_state_leds, &lumi_state_lighting, &lumi_state_nordic,
        &lumi_state_scan, &lumi_state_consumer, &lumi_state_buttons, &lumi_state_usb, &lumi_state_service,
        &backing, &forward, 0, 0, 0,
    };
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

uint32_t construct_direct_fixture_refusals(uint32_t *first)
{
    *first = map.refused;
    return map.refusals;
}

/* The four lumi_vm scratch fields, rebuilt as each config change rebuilds
 * them (construct-direct-design.md section 1.7). */
void construct_direct_fixture_rebuild(void)
{
    lumi_vm_call call;
    lumi_config_env env;

    if (lumi_vm_begin(&call, &lumi_state_vm, &lumi_state_vm_env))
        lumi_vm_config_env(&call, &env);
}

/* After construct_direct_fixture_start: production's direct constructor. */
int construct_direct_fixture_direct(const uint8_t *builtin, const volatile uint8_t *store_flash)
{
    return lumi_application_construct(&boot_bus, builtin, store_flash);
}
