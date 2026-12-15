#include "lumi_construct.h"
#include "lumi_keys.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define RAM 0x20000000u
static uint8_t memory[0x20000];
static unsigned int calls[12], reads, writes, erases, loads, refreshes;
static uint32_t blank[4];
static lumi_construct_native natives[LUMI_CONSTRUCT_NATIVES];
static uint32_t vtables[LUMI_CONSTRUCT_DRIVERS];

static uint32_t read_bus(void *context, uint32_t at, unsigned int size)
{
    uint32_t result = 0;
    unsigned int i;
    const uint8_t signature[4] = {'B', 'F', 'S', '1'};

    (void)context;
    ++reads;
    if (at == 0x40020418u) {
        assert(size == 4);
        return 0x12345678u; /* synthetic BSRR read, not a hardware claim */
    }
    if (at >= 0x1000 && at < 0x1004) {
        assert(size == 1);
        return signature[at - 0x1000];
    }
    if (at >= 0x2000 && at < 0x2010) {
        assert(size == 4);
        return at;
    }
    if (at >= 0x08004000u && at < 0x08014000u) {
        assert(size == 1);
        return 0xFF; /* four foreign sectors when not reported blank */
    }
    assert(at >= RAM && at + size <= RAM + sizeof memory);
    for (i = 0; i < size; ++i)
        result |= (uint32_t)memory[at - RAM + i] << (8 * i);
    return result;
}

static void write_bus(void *context, uint32_t at, unsigned int size, uint32_t value)
{
    unsigned int i;

    (void)context;
    ++writes;
    assert(size == 1 || size == 2 || size == 4);
    assert(at >= RAM && at + size <= RAM + sizeof memory);
    for (i = 0; i < size; ++i)
        memory[at - RAM + i] = (uint8_t)(value >> (8 * i));
}

static uint32_t call_bus(void *context, lumi_construct_call role, uint32_t a, uint32_t b, uint32_t c)
{
    unsigned int i;

    (void)context;
    assert(role <= LUMI_CONSTRUCT_KEY);
    i = calls[role]++;
    switch (role) {
    case LUMI_CONSTRUCT_FILL:
        assert(b == 0 && a >= RAM && a + c <= RAM + sizeof memory);
        memset(memory + (a - RAM), 0, c);
        return a;
    case LUMI_CONSTRUCT_STORE:
        assert(a == 0 && b == 0 && c == 0);
        return 0x20018000u;
    case LUMI_CONSTRUCT_SECTOR_BLANK:
        assert(a == i && a < 4 && b == 0 && c == 0);
        return blank[a];
    case LUMI_CONSTRUCT_SECTOR_ERASE:
        assert(a == 0x20018000u && b == erases && c == 0);
        ++erases;
        break;
    case LUMI_CONSTRUCT_REGISTER:
        assert(a == 0x20011CA8u + 12u * i);
        assert(b == natives[i].name && c == natives[i].function);
        break;
    case LUMI_CONSTRUCT_PROGRAM_LOAD:
        assert(a == 0x20001750u && b == 0 && c == 0);
        assert(memory[0x369C] == 105 && memory[0x4364] == 0);
        ++loads;
        memory[0xFB00] = 0xFE; /* later constructor output must overwrite it */
        break;
    case LUMI_CONSTRUCT_UI:
        assert(loads == 1 && refreshes == 0);
        assert(memory[0xFB00] == 0xFE);
        ++refreshes;
        break;
    case LUMI_CONSTRUCT_KEY:
        assert(refreshes == 1 && b == i && i < 24 && c == 0);
        assert(a == 0x20004654u + 0x160u * i);
        break;
    case LUMI_CONSTRUCT_FILTER_CHANNEL:
        assert(a == 0x200041C4u && b == i && i < 16 && c == 0);
        break;
    default:
        break;
    }
    return 0;
}

static void reset(uint32_t guard, int foreign)
{
    unsigned int i;

    memset(memory, 0xA5, sizeof memory);
    memset(calls, 0, sizeof calls);
    reads = writes = erases = loads = refreshes = 0;
    write_bus(NULL, RAM + 0x110C8, 4, guard);
    writes = 0;
    for (i = 0; i < 4; ++i)
        blank[i] = foreign ? 0 : 0x80000000u;
}

int main(void)
{
    unsigned int i;
    lumi_construct_env e = {NULL, read_bus, write_bus, call_bus, 0x20000170u, 0x101u, 0x200u,
                            0x20011CA8u, 0x2000u, 0x1000u, natives, vtables};
    lumi_construct_env bad;

    for (i = 0; i < LUMI_CONSTRUCT_NATIVES; ++i) {
        natives[i].name = 0x4000 + i * 4;
        natives[i].function = 0x8001 + i * 4;
    }
    for (i = 0; i < LUMI_CONSTRUCT_DRIVERS; ++i)
        vtables[i] = 0x10000 + 4 * i;
    reset(2, 1);
    assert(lumi_construct(NULL) == LUMI_KEYS_INVALID);
    for (i = 0; i < 5; ++i) {
        bad = e;
        if (i == 0) bad.read = NULL;
        if (i == 1) bad.write = NULL;
        if (i == 2) bad.call = NULL;
        if (i == 3) bad.natives = NULL;
        if (i == 4) bad.driver_vtables = NULL;
        assert(lumi_construct(&bad) == LUMI_KEYS_INVALID);
        assert(reads == 0 && writes == 0 && calls[0] == 0);
    }
    assert(lumi_construct(&e) == LUMI_KEYS_OK);
    assert(calls[LUMI_CONSTRUCT_HANDLER] == 5 && calls[LUMI_CONSTRUCT_SOUNDING] == 5);
    assert(calls[LUMI_CONSTRUCT_TOPOLOGY_RECORD] == 126 && calls[LUMI_CONSTRUCT_KEY] == 24);
    assert(calls[LUMI_CONSTRUCT_REGISTER] == 105 && calls[LUMI_CONSTRUCT_FILTER_CHANNEL] == 16);
    assert(erases == 4 && loads == 1 && refreshes == 1);
    assert(memory[0x110C8] == 1 && memory[0x110C9] == 0);
    assert(read_bus(NULL, RAM + 0x94, 4) == 0x12345678u);
    assert(read_bus(NULL, RAM + 0x4614, 4) == 0x2000);
    assert(read_bus(NULL, RAM + 0x4620, 4) == 0x200C);
    assert(read_bus(NULL, RAM + 0x21C, 4) == 0xA5A5A5A5u); /* unrelated hole */
    assert(memory[0x4006] == 0xA5 && memory[0xFB32] == 0xA5 && memory[0x13ED] == 0xA5);
    assert(read_bus(NULL, RAM + 0xFD40, 4) == 1 && memory[0xFC08] == 0);
    assert(read_bus(NULL, RAM + 0x119FC + 12, 4) == 2000);
    assert(read_bus(NULL, RAM + 0x119FC + 32, 4) == 1000);
    assert(memory[0xFB00] == 0 && memory[0xFB01] == 0xFF);
    assert(read_bus(NULL, RAM + 0x110D0, 2) == 0 && read_bus(NULL, RAM + 0x118CE, 2) == 0xFFFF);
    assert(read_bus(NULL, RAM + 0x13EC + 0x358, 4) == 0xFFFF);
    assert(read_bus(NULL, RAM + 0x10474, 4) == 0x40040000u);
    reset(0x80000101u, 0);
    assert(lumi_construct(&e) == LUMI_KEYS_OK);
    assert(calls[LUMI_CONSTRUCT_REGISTER] == 0 && erases == 0);
    assert(read_bus(NULL, RAM + 0x110C8, 4) == 0x80000101u);
    assert(loads == 1 && refreshes == 1 && calls[LUMI_CONSTRUCT_KEY] == 24);
    puts("lumi_construct tests passed (scripted callees; no firmware/device)");
    return 0;
}
