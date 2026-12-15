/* TEST ONLY: oracle. Stock's start-up constructor through the address map, or
 * one of its callees: not in the image (build_application.py's ORACLE).
 * scripts/construct_direct_differential.py checks lumi_application_construct.c
 * against it. */
#include "lumi_config_shared.h"
#include "lumi_queue_shared.h"

#include <stddef.h>

static int ready(const lumi_address_bus *bus)
{
    return bus != NULL && bus->read != NULL && bus->write != NULL;
}

static uint32_t get(const lumi_address_bus *bus, uint32_t at, unsigned int size)
{
    return bus->read(bus->context, at, size);
}

static void put(const lumi_address_bus *bus, uint32_t at, unsigned int size, uint32_t value)
{
    bus->write(bus->context, at, size, value);
}

static void copy(const lumi_address_bus *bus, uint32_t to, uint32_t from, uint32_t size)
{
    uint32_t i;
    for (i = 0; i < size; ++i)
        put(bus, to + i, 1, get(bus, from + i, 1));
}

uint32_t lumi_config_shared_singleton(const lumi_config_shared_env *env)
{
    const uint32_t object = LUMI_CONFIG_OBJECT, guard = 0x20001264u;
    const lumi_address_bus *bus;
    uint32_t i, j, slot;

    if (env == NULL || !ready(env->bus))
        return 0;
    bus = env->bus;
    if (!(get(bus, guard, 4) & 1u)) {
        copy(bus, object + 0x85C, env->defaults, LUMI_CONFIG_TABLE_BYTES);
        for (i = 0; i < 32; ++i) {
            slot = object + 0x10B8 + 0x134 * i;
            for (j = 1; j < 0x22; ++j)
                put(bus, slot + j, 1, 0);
            put(bus, slot + 0x23, 1, 0);
            for (j = 0x24; j < 0x134; ++j)
                put(bus, slot + j, 1, 0);
        }
        put(bus, object + 0x3738, 2, 0);
        put(bus, object + 0x373A, 1, 0);
        put(bus, object + 0x373C, 4, 0);
        copy(bus, object, object + 0x85C, LUMI_CONFIG_TABLE_BYTES);
        put(bus, object + 0x373C, 4, 0);
        put(bus, object + 0x373A, 1, get(bus, object, 1));
        put(bus, guard, 4, 1);
    }
    return object;
}

int lumi_config_shared_find(const lumi_address_bus *bus, uint32_t object, uint32_t id,
                            uint32_t *index)
{
    uint32_t i;

    if (!ready(bus) || index == NULL)
        return 0;
    if (get(bus, object + 0x373A, 1) == id) {
        *index = get(bus, object + 0x373C, 4);
        return 1;
    }
    for (i = 0; i < LUMI_CONFIG_ENTRIES; ++i) {
        if (get(bus, object + 20u * i, 1) == id) {
            put(bus, object + 0x373A, 1, id);
            put(bus, object + 0x373C, 4, i);
            *index = i;
            return 1;
        }
    }
    return 0;
}

uint32_t lumi_config_shared_value(const lumi_address_bus *bus, uint32_t object, uint32_t id)
{
    uint32_t index;
    return lumi_config_shared_find(bus, object, id, &index) ?
        get(bus, object + 20u * index + 12, 4) : 0;
}

uint32_t lumi_config_shared_max(const lumi_address_bus *bus, uint32_t object, uint32_t id)
{
    uint32_t index;
    return lumi_config_shared_find(bus, object, id, &index) ?
        get(bus, object + 20u * index + 8, 4) : 0;
}

void lumi_config_shared_clear_flags(const lumi_address_bus *bus, uint32_t object)
{
    uint32_t i;
    if (!ready(bus))
        return;
    for (i = 0; i < LUMI_CONFIG_ENTRIES; ++i) {
        put(bus, object + 20 * i + 16, 1, 0);
        put(bus, object + 20 * i + 17, 1, 0);
    }
}

void lumi_config_shared_range(const lumi_address_bus *bus, uint32_t object, uint32_t id,
                              int32_t lower, int32_t upper)
{
    uint32_t index, at;
    int32_t value, swap;
    if (!lumi_config_shared_find(bus, object, id, &index))
        return;
    if (lower > upper) {
        swap = lower;
        lower = upper;
        upper = swap;
    }
    at = object + 20u * index;
    put(bus, at + 4, 4, (uint32_t)lower);
    put(bus, at + 8, 4, (uint32_t)upper);
    value = (int32_t)get(bus, at + 12, 4);
    if (value < lower)
        put(bus, at + 12, 4, (uint32_t)lower);
    else if (value > upper)
        put(bus, at + 12, 4, (uint32_t)upper);
}

void lumi_config_shared_repair(const lumi_config_shared_env *env)
{
    uint32_t object = lumi_config_shared_singleton(env);
    if (object == 0)
        return;
    if (lumi_config_shared_max(env->bus, object, 0) == 15) {
        lumi_config_shared_range(env->bus, object, 0, 1, 16);
        lumi_config_shared_range(env->bus, object, 1, 1, 16);
    }
    if (lumi_config_shared_max(env->bus, object, 2) == 1)
        lumi_config_shared_range(env->bus, object, 2, 0, 2);
}

void lumi_config_shared_announce(const lumi_config_shared_env *env)
{
    uint32_t object = lumi_config_shared_singleton(env), mode, first, last, base, count, queue;
    uint8_t packet[] = {0xF0, 0, 0x21, 0x10, 0x78, 0x3D, 0x0D, 0, 0, 0, 0xF7};
    const lumi_address_bus *bus;

    if (object == 0)
        return;
    bus = env->bus;
    mode = lumi_config_shared_value(bus, object, 2) & 0xFFu;
    first = lumi_config_shared_value(bus, object, 0) & 0xFFu;
    base = (first - 1u) & 0xFFu;
    last = lumi_config_shared_value(bus, object, 1);
    if (mode == 0)
        count = (last + 1u - first) & 0xFFu;
    else if (mode == 1) {
        base = (lumi_config_shared_value(bus, object, 40) & 0xFFu) != 0 ? 15 : 0;
        count = lumi_config_shared_value(bus, object, 9) & 0xFFu;
    } else if (mode == 2)
        count = 1;
    else {
        count = 15;
        base = 0;
    }
    packet[7] = (uint8_t)mode;
    packet[8] = (uint8_t)base;
    packet[9] = (uint8_t)count;
    queue = get(bus, 0x2000006Cu, 4);
    lumi_queue_sysex_shared(bus, queue, packet, sizeof(packet));
    put(bus, 0x2000FA4Au, 1, base);
    put(bus, 0x2000FA4Bu, 1, mode == 1);
    if (mode == 0) {
        put(bus, 0x2000FA48u, 1, base);
        put(bus, 0x2000FA49u, 1, base + count - 1u);
    } else if (mode == 1) {
        put(bus, 0x2000FA48u, 1, base == 15 ? 15u - count : base + 1u);
        put(bus, 0x2000FA49u, 1, base == 15 ? 14 : base + count);
    } else if (mode == 2) {
        put(bus, 0x2000FA48u, 1, base);
        put(bus, 0x2000FA49u, 1, base + count - 1u);
    }
}
