#include "lumi_construct_native.h"
#include "lumi_keys.h"
#include "lumi_store.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t ram[0x20000];
static uint8_t data[512];
static unsigned int reads, writes, services;
static const uint32_t base = 0x20000000u, ro = 0x08038000u;

static uint32_t read_bus(void *context, uint32_t at, unsigned int size)
{
    const uint8_t *bytes;
    uint32_t value = 0;
    unsigned int i;
    (void)context;
    ++reads;
    if (at >= 0x08004000 && at < 0x08014000)
        return size == 4 ? 0xFFFFFFFFu : 0xFFu;
    if (at == 0x40020418)
        return 0;
    if (at - base < sizeof ram && size <= sizeof ram - (at - base))
        bytes = ram + (at - base);
    else {
        assert(at - ro < sizeof data && size <= sizeof data - (at - ro));
        bytes = data + (at - ro);
    }
    for (i = 0; i < size; ++i)
        value |= (uint32_t)bytes[i] << (8 * i);
    return value;
}

static void write_bus(void *context, uint32_t at, unsigned int size, uint32_t value)
{
    unsigned int i;
    (void)context;
    ++writes;
    assert(at - base < sizeof ram && size <= sizeof ram - (at - base));
    for (i = 0; i < size; ++i)
        ram[at - base + i] = (uint8_t)(value >> (8 * i));
}

static uint32_t service(void *context, lumi_construct_call role, uint32_t a, uint32_t b, uint32_t c)
{
    (void)context;
    (void)a;
    (void)b;
    (void)c;
    assert(role == LUMI_CONSTRUCT_PROGRAM_LOAD || role == LUMI_CONSTRUCT_UI);
    assert(role == (services == 0 ? LUMI_CONSTRUCT_PROGRAM_LOAD : LUMI_CONSTRUCT_UI));
    ++services;
    return 0;
}

static void test_key_and_registration(lumi_construct_native_env *env)
{
    uint32_t at = base + 0x16000;
    unsigned int old;
    for (old = 0; old < 256; ++old) {
        unsigned int pitch = old % 12;
        int black = pitch == 1 || pitch == 3 || pitch == 6 || pitch == 8 || pitch == 10;
        memset(ram + 0x16000, 0xA5, 0x160);
        ram[0x1608A] = (uint8_t)old;
        (void)lumi_construct_native_call(env, LUMI_CONSTRUCT_KEY, at, 1, 0);
        assert(read_bus(NULL, at + 0x2C, 4) == (black ? 0x44E10000u : 0x44480000u));
        assert(ram[0x16002] == 0xA5 && ram[0x16025] == 0xA5 && ram[0x1608A] == 1);
        assert(read_bus(NULL, at + 0x15C, 4) == 0x455AC000u);
        assert(read_bus(NULL, at + 0x12C, 4) == env->side0 + 4);
    }
    memcpy(data + 64, "x/vii", 6);
    (void)lumi_construct_native_call(env, LUMI_CONSTRUCT_REGISTER, at, ro + 64, 0x12345679);
    assert(read_bus(NULL, at, 4) == ro + 64 && read_bus(NULL, at + 4, 4) == 0x12345679);
    assert(ram[0x1600A] == 'v' && ram[0x1600B] == 2);
}

static void test_store_guard(lumi_construct_native_env *env)
{
    unsigned int before;
    memset(ram, 0xA5, sizeof ram);
    write_bus(NULL, base + 0x110CC, 4, 2);
    assert(lumi_construct_native_call(env, LUMI_CONSTRUCT_STORE, 0, 0, 0) == base + 0x12194);
    assert(read_bus(NULL, base + 0x110CC, 4) == 1);
    assert(read_bus(NULL, base + 0x12194, 4) == env->store_vtable);
    assert(ram[0x12198 + 0x2E] == 0 && ram[0x12198 + 0x2F] == 0xA5);
    assert(read_bus(NULL, base + 0x12194 + 0x60C, 4) == 0);
    before = writes;
    (void)lumi_construct_native_call(env, LUMI_CONSTRUCT_STORE, 0, 0, 0);
    assert(writes == before);
    assert(lumi_store_sector_blank(NULL, 0) == 0);
    assert(lumi_store_sector_erase(NULL, 0) == 0);
}

int main(void)
{
    lumi_construct_native natives[105] = {{0, 0}};
    uint32_t vtables[10] = {0};
    lumi_construct_env body = {NULL, read_bus, write_bus, service, base + 0x170, 0, 0,
                               base + 0x11CA8, ro + 32, ro + 16, natives, vtables};
    lumi_construct_native_env env = {&body, 0x12345678, ro, ro + 3, base + 0x45B4, base + 0x4554};
    unsigned int i;
    memcpy(data, "NUL", 4);
    memcpy(data + 16, "BFS1", 4);
    assert(lumi_construct_with_native(NULL) == LUMI_KEYS_INVALID);
    body.call = NULL;
    assert(lumi_construct_with_native(&env) == LUMI_KEYS_INVALID);
    assert(reads == 0 && writes == 0);
    body.call = service;
    test_key_and_registration(&env);
    test_store_guard(&env);
    memset(ram, 0xA5, sizeof ram);
    write_bus(NULL, base + 0x110C8, 4, 0); /* registration runs */
    write_bus(NULL, base + 0x110CC, 4, 0);
    for (i = 0; i < 105; ++i) {
        natives[i].name = ro + 64;
        natives[i].function = 0x12345679;
    }
    assert(lumi_construct_with_native(&env) == LUMI_KEYS_OK);
    assert(services == 2);
    assert(read_bus(NULL, base + 0x110C8, 4) == 1);
    assert(read_bus(NULL, base + 0x13EC + 0x358, 4) == 0xFFFFu);
    puts("lumi_construct_native tests passed");
    return 0;
}
