/* TEST ONLY: oracle. Stock's start-up constructor through the address map, or
 * one of its callees: not in the image (build_application.py's ORACLE).
 * scripts/construct_direct_differential.py checks lumi_application_construct.c
 * against it. */
#include "lumi_construct_native.h"
#include "lumi_keys.h"
#include "lumi_store.h"

#include <stddef.h>

static uint32_t read_bus(void *context, uint32_t at, unsigned int size)
{
    const lumi_construct_env *bus = ((const lumi_construct_native_env *)context)->body;
    return bus->read(bus->context, at, size);
}

static void write_bus(void *context, uint32_t at, unsigned int size, uint32_t value)
{
    const lumi_construct_env *bus = ((const lumi_construct_native_env *)context)->body;
    bus->write(bus->context, at, size, value);
}

static void word_write(void *context, uint32_t at, uint32_t value)
{
    write_bus(context, at, 4, value);
}

static void fill(void *e, uint32_t at, uint32_t value, uint32_t length)
{
    uint32_t i;
    for (i = 0; i < length; ++i)
        write_bus(e, at + i, 1, value & 0xFFu);
}

static void handler(void *e, uint32_t at)
{
    uint32_t i;
    fill(e, at, 0, 24);
    for (i = 0x18; i < 0x48; i += 2)
        write_bus(e, at + i, 2, 0);
    fill(e, at + 0x48, 0, 24);
    fill(e, at + 0x60, 0, 24);
    fill(e, at + 0x78, 0, 24);
}

static void sounding(void *e, uint32_t at)
{
    write_bus(e, at + 0x48, 1, 0);
    fill(e, at, 0xFF, 24);
    fill(e, at + 0x18, 0xFF, 24);
    fill(e, at + 0x30, 0, 24);
}

static void topology_record(void *e, uint32_t at)
{
    uint32_t i;
    fill(e, at, 0, 16);
    write_bus(e, at + 0x14, 4, 0x100000);
    write_bus(e, at + 0x10, 4, 0);
    write_bus(e, at + 0x18, 2, 0);
    write_bus(e, at + 0x1A, 1, 0);
    fill(e, at + 0x1C, 0, 64);
    write_bus(e, at + 0x5C, 1, 0);
    write_bus(e, at + 0x5E, 2, 0);
    fill(e, at + 0x60, 0, 21);
    fill(e, at + 0x75, 0, 33);
    write_bus(e, at + 0x96, 1, 0xF1);
    for (i = 0x1C; i < 0x5C; i += 4)
        write_bus(e, at + i, 4, 0);
}

static void filter_channel(void *e, uint32_t at, uint32_t channel)
{
    uint32_t i;
    write_bus(e, at + 2 + 2 * channel, 2, 0xFFFF);
    write_bus(e, at + 0x22 + channel, 1, 0xFF);
    write_bus(e, at + 0x52 + channel, 1, 0xFF);
    for (i = 0x62; i < 0xAA; ++i)
        write_bus(e, at + i, 1, 0xFF);
}

static void store_record(void *e, uint32_t at)
{
    const lumi_construct_native_env *env = e;
    uint32_t tag, tail, name = env->store_empty_name, byte, i;

    write_bus(e, at + 8, 4, 0);
    write_bus(e, at + 0x10, 4, 0);
    write_bus(e, at + 8, 1, 0xFF);
    write_bus(e, at + 0x10, 1, 0xFF);
    write_bus(e, at + 0xC, 4, 0);
    tag = read_bus(e, env->store_tag, 2);
    tail = read_bus(e, env->store_tag + 2, 1);
    write_bus(e, at + 0x1A, 1, tail);
    write_bus(e, at, 4, 0);
    write_bus(e, at + 4, 4, 0);
    write_bus(e, at + 0x14, 4, 0);
    write_bus(e, at + 0x18, 2, tag);
    fill(e, at + 0x1B, 0, 17);
    for (i = 0; i < 17; ++i) {
        byte = read_bus(e, name, 1) & 0xFFu;
        write_bus(e, at + 0x1B + i, 1, byte);
        if (byte != 0)
            ++name;
    }
    write_bus(e, at + 0x2C, 2, 1);
    write_bus(e, at + 0x2E, 1, 0);
}

static uint32_t store_singleton(void *e)
{
    const lumi_construct_native_env *env = e;
    const uint32_t at = 0x20012194u, guard = 0x200110CCu;
    uint32_t i, marker;

    if ((read_bus(e, guard, 4) & 1u) == 0) {
        write_bus(e, at, 4, env->store_vtable);
        for (i = 0; i < 32; ++i)
            store_record(e, at + 4 + 0x30 * i);
        write_bus(e, at + 0x604, 4, 0);
        write_bus(e, at + 0x608, 4, 0);
        write_bus(e, at + 0x60C, 4, 0);
        for (i = 0; i < 4; ++i) {
            marker = read_bus(e, 0x08004004u + 0x4000 * i, 4);
            if (marker - 1u < 0xFFFFFFFEu)
                write_bus(e, at + 0x604, 4, i);
        }
        write_bus(e, guard, 4, 1);
    }
    return at;
}

static uint32_t signed_byte(void *e, uint32_t at)
{
    uint32_t byte = read_bus(e, at, 1) & 0xFFu;
    return byte < 128 ? byte : byte | 0xFFFFFF00u;
}

static uint32_t name_hash(void *e, uint32_t name)
{
    uint32_t slash = 0, i, byte, hash = 0;
    while ((byte = signed_byte(e, name + slash)) != 0 && byte != '/')
        ++slash;
    slash = byte == 0 ? 0 : slash + 1;
    for (i = 0; (byte = signed_byte(e, name + i)) != 0; ++i)
        if (i != slash)
            hash = hash * 31u + byte;
    return hash + i;
}

static void native_record(void *e, uint32_t at, uint32_t name, uint32_t function)
{
    uint32_t i = 0, byte, count;
    write_bus(e, at, 4, name);
    write_bus(e, at + 4, 4, function);
    write_bus(e, at + 8, 2, name_hash(e, name));
    write_bus(e, at + 0xA, 2, 0);
    while ((byte = signed_byte(e, name + i)) != 0) {
        if (byte == '/') {
            if (i == 0)
                return;
            write_bus(e, at + 0xA, 1, read_bus(e, name + i + 1, 1));
            for (;;) {
                count = read_bus(e, at + 0xB, 1) & 0xFFu;
                if (signed_byte(e, name + count + i + 2) == 0)
                    return;
                write_bus(e, at + 0xB, 1, count + 1);
            }
        }
        ++i;
    }
}

static int black(uint32_t key)
{
    return (0x54Au >> (key % 12)) & 1u;
}

static void key(void *e, uint32_t at, uint32_t index)
{
    const lumi_construct_native_env *env = e;
    uint32_t old_black, is_black = (uint32_t)black(index), i;
    uint32_t low = is_black ? 0x41800000u : (index == 0 || index == 23 ? 0x41700000u : 0x41900000u);
    uint32_t high = index == 0 ? 0x437A0000u : (index == 23 ? 0x438C0000u : 0x43AF0000u);
    uint32_t shape_a = !is_black && (index == 0 || index == 23) ? 0x3F000000u : 0;
    uint32_t shape_b = is_black ? 0x3F000000u : (index == 0 || index == 23 ? 0x3DCCCCCDu : 0);

    write_bus(e, at, 1, 1);
    write_bus(e, at + 1, 1, index);
    fill(e, at + 4, 0, 32);
    old_black = (uint32_t)black(read_bus(e, at + 0x8A, 1) & 0xFFu);
    write_bus(e, at + 0x28, 4, 0x437A0000);
    write_bus(e, at + 0x24, 1, 0);
    write_bus(e, at + 0x38, 4, 0);
    write_bus(e, at + 0x2C, 4, old_black ? 0x44E10000 : 0x44480000);
    write_bus(e, at + 0x8A, 1, index);
    write_bus(e, at + 0x3C, 2, 0x100);
    write_bus(e, at + 0x30, 4, old_black ? 0x44480000 : 0x43FA0000);
    write_bus(e, at + 0x68, 4, 0x3F800000);
    write_bus(e, at + 0x6C, 4, 0x3F800000);
    write_bus(e, at + 0x88, 2, 100);
    write_bus(e, at + 0x90, 4, 0x40000000);
    write_bus(e, at + 0x9C, 4, 0x40000000);
    write_bus(e, at + 0x34, 4, old_black ? 0x44FA0000 : 0x44960000);
    for (i = 0x40; i <= 0x64; i += 4)
        write_bus(e, at + i, 4, 0);
    for (i = 0x70; i <= 0x84; i += 4)
        write_bus(e, at + i, 4, 0);
    write_bus(e, at + 0x8C, 4, 0);
    write_bus(e, at + 0x94, 4, 0x41000000);
    write_bus(e, at + 0x98, 4, 0);
    write_bus(e, at + 0xA4, 4, 0xFF00);
    write_bus(e, at + 0xC0, 2, 0xFFFF);
    write_bus(e, at + 0xC8, 4, 0x3F9D70A4);
    write_bus(e, at + 0xCC, 4, 0x3F000000);
    write_bus(e, at + 0xA8, 2, 0);
    write_bus(e, at + 0xAC, 4, 0);
    write_bus(e, at + 0xB0, 1, 0);
    write_bus(e, at + 0xB2, 2, 0);
    write_bus(e, at + 0xB4, 2, 0);
    write_bus(e, at + 0xB8, 4, 0);
    write_bus(e, at + 0xBC, 4, 0);
    write_bus(e, at + 0xC4, 4, 0);
    write_bus(e, at + 0xD0, 4, 0x40200000);
    write_bus(e, at + 0xD4, 4, 0x40200000);
    write_bus(e, at + 0xD8, 4, low);
    write_bus(e, at + 0xDC, 4, high);
    write_bus(e, at + 0xE0, 4, shape_a);
    write_bus(e, at + 0x100, 4, 0);
    write_bus(e, at + 0x104, 4, 1);
    write_bus(e, at + 0x10C, 4, 4);
    write_bus(e, at + 0x118, 4, 0x40800000);
    write_bus(e, at + 0x11C, 4, 0x3C75C28F);
    write_bus(e, at + 0xF0, 4, low);
    write_bus(e, at + 0xF4, 4, high);
    write_bus(e, at + 0x120, 4, 0x3CF5C28F);
    write_bus(e, at + 0x108, 4, 0);
    write_bus(e, at + 0x124, 1, 0);
    write_bus(e, at + 0x128, 4, 0);
    write_bus(e, at + 0x14C, 4, 0);
    write_bus(e, at + 0x154, 4, 0);
    write_bus(e, at + 0xE4, 4, shape_b);
    write_bus(e, at + 0xE8, 4, shape_a);
    write_bus(e, at + 0xEC, 4, shape_b);
    write_bus(e, at + 0x110, 4, 0);
    write_bus(e, at + 0x114, 4, 0);
    write_bus(e, at + 0x12C, 4, env->side0 + 4 * index);
    write_bus(e, at + 0x130, 4, env->side1 + 4 * index);
    for (i = 0x134; i <= 0x144; i += 4)
        write_bus(e, at + i, 4, 0);
    write_bus(e, at + 0x148, 4, 0x44E10000);
    write_bus(e, at + 0x150, 4, 0x44FA0000);
    write_bus(e, at + 0x158, 4, 0x45034000);
    write_bus(e, at + 0x15C, 4, is_black ? 0x455AC000 : 0x45160000);
}

uint32_t lumi_construct_native_call(void *context, lumi_construct_call role,
                                    uint32_t a, uint32_t b, uint32_t c)
{
    const lumi_construct_native_env *env = context;
    const lumi_store_bus flash = {context, read_bus, word_write, NULL};
    switch (role) {
    case LUMI_CONSTRUCT_HANDLER: handler(context, a); break;
    case LUMI_CONSTRUCT_SOUNDING: sounding(context, a); break;
    case LUMI_CONSTRUCT_FILL: fill(context, a, b, c); return a;
    case LUMI_CONSTRUCT_TOPOLOGY_RECORD: topology_record(context, a); break;
    case LUMI_CONSTRUCT_FILTER_CHANNEL: filter_channel(context, a, b); break;
    case LUMI_CONSTRUCT_STORE: return store_singleton(context);
    case LUMI_CONSTRUCT_SECTOR_BLANK: return (uint32_t)lumi_store_sector_blank(&flash, a);
    case LUMI_CONSTRUCT_SECTOR_ERASE: return (uint32_t)lumi_store_sector_erase(&flash, b);
    case LUMI_CONSTRUCT_REGISTER: native_record(context, a, b, c); break;
    case LUMI_CONSTRUCT_KEY: key(context, a, b); break;
    case LUMI_CONSTRUCT_PROGRAM_LOAD:
    case LUMI_CONSTRUCT_UI: return env->body->call(env->body->context, role, a, b, c);
    default: break;
    }
    return 0;
}

int lumi_construct_with_native(const lumi_construct_native_env *env)
{
    lumi_construct_env body;
    if (env == NULL || env->body == NULL || env->body->read == NULL || env->body->write == NULL ||
        env->body->call == NULL || env->body->natives == NULL || env->body->driver_vtables == NULL)
        return LUMI_KEYS_INVALID;
    body = *env->body;
    body.context = (void *)env;
    body.read = read_bus;
    body.write = write_bus;
    body.call = lumi_construct_native_call;
    return lumi_construct(&body);
}
