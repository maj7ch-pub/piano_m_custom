#include "lumi_construct_shared.h"
#include "lumi_config_shared.h"
#include "lumi_lighting.h"
#include "lumi_vm_shared.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t ram[0x20000], data[0x1000], flash[0x10000];
static unsigned int reads, writes;
static uint32_t cr, key;
static const uint32_t base = 0x20000000u, ro = 0x08038000u, object = 0x20001750u;

static uint32_t read_bus(void *context, uint32_t at, unsigned int size)
{
    const uint8_t *bytes;
    uint32_t value = 0;
    unsigned int i;
    (void)context;
    ++reads;
    if (at == 0x40020418u || at == 0x40023C0Cu)
        return 0;
    if (at == 0x40023C10u)
        return cr;
    if (at - base < sizeof ram && size <= sizeof ram - (at - base))
        bytes = ram + (at - base);
    else if (at - 0x08004000u < sizeof flash && size <= sizeof flash - (at - 0x08004000u))
        bytes = flash + (at - 0x08004000u);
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
    if (at == 0x40023C04u) {
        if (key == 0x45670123u && value == 0xCDEF89ABu)
            cr &= ~0x80000000u;
        key = value;
        return;
    }
    if (at == 0x40023C10u) {
        if (!(cr & 0x80000000u)) {
            cr = value;
            if ((value & 0x10002u) == 0x10002u) {
                unsigned int sector = ((value >> 3) & 15u) - 1u;
                assert(sector < 4);
                memset(flash + 0x4000 * sector, 255, 0x4000);
                cr &= ~0x10000u;
            }
        }
        return;
    }
    if (at - 0x08004000u < sizeof flash && size <= sizeof flash - (at - 0x08004000u)) {
        assert(size == 4 && !(cr & 0x80000000u));
        for (i = 0; i < size; ++i)
            flash[at - 0x08004000u + i] &= (uint8_t)(value >> (8 * i));
        return;
    }
    assert(at - base < sizeof ram && size <= sizeof ram - (at - base));
    for (i = 0; i < size; ++i)
        ram[at - base + i] = (uint8_t)(value >> (8 * i));
}

static void trap(void *context)
{
    (void)context;
    assert(!"unexpected trap on synthetic bus");
}

static uint32_t forbidden(void *context, lumi_construct_call role, uint32_t a, uint32_t b, uint32_t c)
{
    (void)context; (void)role; (void)a; (void)b; (void)c;
    assert(!"constructor service must be replaced");
    return 0;
}

static const lumi_construct_native_env *input;
static lumi_config_shared_env config;

static uint32_t store(void *context)
{
    (void)context;
    return lumi_construct_native_call((void *)input, LUMI_CONSTRUCT_STORE, 0, 0, 0);
}

static uint32_t singleton(void *context)
{
    (void)context;
    return lumi_config_shared_singleton(&config);
}

static void ui(void *context)
{
    (void)context;
    assert(lumi_lighting_ui_shared(&config) == LUMI_KEYS_OK);
}

int main(void)
{
    lumi_construct_native natives[105];
    uint32_t vtables[10] = {0};
    lumi_construct_env body = {NULL, read_bus, write_bus, forbidden, base + 0x170, 0, 0,
                               base + 0x11CA8, ro + 32, ro + 16, natives, vtables};
    lumi_construct_native_env native = {&body, ro + 128, ro, ro + 3, base + 0x45B4, base + 0x4554};
    lumi_construct_shared_env env = {&native, ro + 256, ro + 64, ro + 96, 10,
                                     ro + 80, ro + 16, 0x12345679u, NULL, trap};
    const lumi_address_bus bus = {NULL, read_bus, write_bus};
    lumi_store_shared_env shared_store = {&bus, NULL, store, singleton, ui, trap,
                                         ro, ro + 3, ro + 80, ro + 16, 0x12345679u};
    lumi_vm_loader_shared_env loader = {&config, &shared_store, ro + 64, ro + 96, 10};
    unsigned int i, before;

    assert(lumi_construct_with_shared(NULL) == LUMI_KEYS_INVALID);
    assert(lumi_vm_load_program_shared(NULL, object) == LUMI_KEYS_INVALID);
    env.trap = NULL;
    assert(lumi_construct_with_shared(&env) == LUMI_KEYS_INVALID);
    assert(reads == 0 && writes == 0);
    env.trap = trap;
    config = (lumi_config_shared_env){&bus, ro + 256};
    for (i = 0; i < 7; ++i) {
        lumi_construct_shared_env bad = env;
        lumi_construct_native_env bad_native = native;
        lumi_construct_env bad_body = body;
        bad.native = &bad_native;
        bad_native.body = &bad_body;
        switch (i) {
        case 0: bad.native = NULL; break;
        case 1: bad_native.body = NULL; break;
        case 2: bad_body.read = NULL; break;
        case 3: bad_body.write = NULL; break;
        case 4: bad_body.natives = NULL; break;
        case 5: bad_body.driver_vtables = NULL; break;
        default: bad.trap = NULL; break;
        }
        assert(lumi_construct_with_shared(&bad) == LUMI_KEYS_INVALID);
    }
    for (i = 0; i < 10; ++i) {
        lumi_vm_loader_shared_env bad = loader;
        lumi_config_shared_env bad_config = config;
        lumi_store_shared_env bad_store = shared_store;
        lumi_address_bus bad_bus = bus, other_bus = bus;
        bad.config = &bad_config;
        bad.store = &bad_store;
        bad_config.bus = bad_store.bus = &bad_bus;
        switch (i) {
        case 0: bad.config = NULL; break;
        case 1: bad.store = NULL; break;
        case 2: bad_config.bus = NULL; break;
        case 3: bad_store.bus = &other_bus; break;
        case 4: bad_bus.read = NULL; break;
        case 5: bad_bus.write = NULL; break;
        case 6: bad_store.store_singleton = NULL; break;
        case 7: bad_store.config_singleton = NULL; break;
        case 8: bad_store.ui = NULL; break;
        default: bad_store.trap = NULL; break;
        }
        assert(lumi_vm_load_program_shared(&bad, object) == LUMI_KEYS_INVALID);
    }
    assert(reads == 0 && writes == 0);
    memcpy(data, "NUL", 4);
    memcpy(data + 16, "BFS1", 4);
    memcpy(data + 48, "x/vii", 6);
    memcpy(data + 64, "littlefoot_v1", 14);
    memcpy(data + 80, "Block Config 0", 15);
    data[96] = 74; /* 10 * 3^8 modulo 65536, header size below ten */
    lumi_config_defaults_image(data + 256);
    for (i = 0; i < 105; ++i) {
        natives[i].name = ro + 48;
        natives[i].function = 0x12345679u;
    }
    input = &native;
    memset(flash, 255, sizeof flash);
    cr = 0x80000000u;
    assert(lumi_construct_with_shared(&env) == LUMI_KEYS_OK);
    assert(read_bus(NULL, object + 0x1F66, 1) == 0);
    assert(read_bus(NULL, object + 0x28C2, 1) == 1);
    assert(memcmp(ram + (object - base), data + 96, 10) == 0);
    assert(read_bus(NULL, base + 0x110C8, 4) == 1);
    assert(read_bus(NULL, base + 0x110C4, 4) == 1);
    /* Switch away from a real slot: source-built config save, flash model,
     * missing overlay's nested UI, repair, announcement and retained pool. */
    write_bus(NULL, object + 0x1F66, 1, 1);
    before = writes;
    assert(lumi_vm_load_program_shared(&loader, object) == LUMI_KEYS_OK);
    assert(writes > before && read_bus(NULL, object + 0x1F66, 1) == 0);
    assert(memcmp(flash, "BFS1", 4) == 0);
    assert((cr & 0x80000000u) != 0);
    puts("lumi_construct_shared: native constructor/loader/UI and synthetic save passed");
    return 0;
}
