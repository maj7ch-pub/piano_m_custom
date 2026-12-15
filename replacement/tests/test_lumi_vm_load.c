/* lumi_vm.c's program load (stock 0x08028A60) and the reset's clear against
 * stock's per-byte forms from the same state, and lumi_vm_boot_load against
 * lumi_vm_load. The test includes src/lumi_vm.c itself, for its static load().
 */
#include "../src/lumi_vm.c"
#include "lumi_consumer.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define PROGRAM LUMI_VM_BUILTIN /* where the flash bus holds flash[] */
#define PROGRAM_SIZE 0x2400u
#define LOG_SIZE 0x3000u

typedef struct {
    uint32_t address, size;
} bus_read;

static lumi_vm vm, expected;
static lumi_keys keys;
static lumi_config config;
static lumi_chord chord;
static lumi_midi_out out;
static lumi_topology topology;
static lumi_midi_in in;
static lumi_store store;
static lumi_consumer consumer;
static lumi_midi_out_config route;
static uint8_t flash[PROGRAM_SIZE], area[LUMI_STORE_SIZE];

/* The buses' reads of flash[] and area[], in order; a read at stop_at stops
 * the call stopping, as an access stock does that is not modelled would. */
static bus_read reads[LOG_SIZE], core[LOG_SIZE];
static unsigned int logged;
static lumi_vm_call *stopping;
static uint32_t stop_at;

static uint32_t bytes(const uint8_t *from, unsigned int size)
{
    uint32_t value = 0;
    unsigned int i;

    for (i = 0; i < size; ++i)
        value |= (uint32_t)from[i] << 8 * i;
    return value;
}

static void note(uint32_t address, unsigned int size)
{
    if (logged < LOG_SIZE) {
        reads[logged].address = address;
        reads[logged].size = size;
    }
    ++logged;
}

static uint32_t flash_read(void *context, uint32_t address, unsigned int size)
{
    uint32_t k = address - PROGRAM;

    (void)context;
    note(address, size);
    if (stopping != NULL && address == stop_at) {
        stopping->status = LUMI_KEYS_UNSUPPORTED;
        return 0;
    }
    assert(k < PROGRAM_SIZE && size <= PROGRAM_SIZE - k);
    return bytes(flash + k, size);
}

static uint32_t store_read(void *context, uint32_t address, unsigned int size)
{
    uint32_t k = address - LUMI_STORE_BASE;

    (void)context;
    if (k >= LUMI_STORE_SIZE || size > LUMI_STORE_SIZE - k)
        return 0; /* the FLASH registers: never busy */
    note(address, size);
    return bytes(area + k, size);
}

static void store_write(void *context, uint32_t address, uint32_t value)
{
    uint32_t k = address - LUMI_STORE_BASE;
    unsigned int i;

    (void)context;
    if (k < LUMI_STORE_SIZE && !(k & 3u))
        for (i = 0; i < 4; ++i)
            area[k + i] &= (uint8_t)(value >> 8 * i);
}

static void store_trap(void *context)
{
    (void)context;
    assert(!"store trap");
}

static uint32_t hook_timer(void *context)
{
    (void)context;
    return 0;
}

static void hook_refresh(void *context)
{
    (void)context;
}

static const lumi_midi_in_bus flash_bus = {NULL, flash_read, NULL};
static const lumi_midi_in_env in_env = {.bus = &flash_bus};
static const lumi_store_bus store_bus = {NULL, store_read, store_write, store_trap};
static const lumi_vm_hooks hooks = {NULL, hook_timer, hook_refresh};
static const lumi_vm_env env = {&out, &route, &chord, &config, &keys, consumer.pairs,
                                 &topology, &in, &in_env, &store, &hooks, 0};

static void setup(void)
{
    lumi_keys_config k;
    const float references[3] = {0};

    lumi_config_init(&config);
    lumi_keys_config_defaults(&k);
    assert(lumi_keys_init(&keys, &k, references) == LUMI_KEYS_OK);
    lumi_topology_init(&topology);
    lumi_chord_init(&chord);
    lumi_midi_out_init(&out, NULL, NULL, &chord);
    lumi_midi_out_config_defaults(&route);
    lumi_consumer_init(&consumer);
    lumi_midi_in_init(&in);
    lumi_store_init(&store, &store_bus);
    lumi_vm_init(&vm);
}

/* A program: pseudo-random bytes, the size halfword at +2 and, when the
 * program fits, its checksum at +0. */
static void program(uint8_t *at, uint32_t capacity, uint16_t size, uint32_t seed)
{
    uint32_t i, sum = size;

    for (i = 0; i < capacity; ++i) {
        seed = seed * 1103515245u + 12345u;
        at[i] = (uint8_t)(seed >> 16);
    }
    at[2] = (uint8_t)size;
    at[3] = (uint8_t)(size >> 8);
    for (i = 2; i < size && i < capacity; ++i)
        sum = (at[i] + 3 * sum) & 0xFFFFu;
    at[0] = (uint8_t)sum;
    at[1] = (uint8_t)(sum >> 8);
}

/* A read load() makes from the copies it was given instead. */
static int served(const bus_read *read, const program_view *view, const uint8_t *builtin,
                  const volatile uint8_t *store_flash)
{
    if (builtin != NULL && view->from == IN_FLASH && view->header == LUMI_VM_BUILTIN && read->size == 1 &&
        read->address - (LUMI_VM_BUILTIN + 4) < LUMI_VM_BUILTIN_SIZE - 4)
        return 1;
    return store_flash != NULL && read->address - LUMI_STORE_BASE < LUMI_STORE_SIZE;
}

/* load() and the per-byte copy from vm's state: the same VM, status and bus
 * reads, but those load() served from builtin and store_flash. */
static void compare(const program_view *view, const uint8_t *builtin, const volatile uint8_t *store_flash,
                    uint32_t stop)
{
    lumi_vm_call c, d;
    program_access context = {&d, view};
    const lumi_vm_program_access access = {&context, program_word, program_read, program_write, program_running};
    unsigned int n, i, j;

    memcpy(&expected, &vm, sizeof vm);
    assert(lumi_vm_begin(&d, &expected, &env));
    stopping = &d;
    stop_at = stop;
    logged = 0;
    lumi_vm_program_copy_core(&access, LUMI_VM_OBJECT, 1, 0);
    n = logged;
    assert(n <= LOG_SIZE);
    memcpy(core, reads, n * sizeof reads[0]);
    assert(lumi_vm_begin(&c, &vm, &env));
    c.builtin = builtin;
    c.store_flash = store_flash;
    stopping = &c;
    logged = 0;
    load(&c, view);
    stopping = NULL;
    assert(c.status == d.status);
    assert(memcmp(&vm, &expected, sizeof vm) == 0);
    for (i = j = 0; i < n; ++i) {
        if (served(&core[i], view, builtin, store_flash))
            continue;
        assert(j < logged && reads[j].address == core[i].address && reads[j].size == core[i].size);
        ++j;
    }
    assert(j == logged);
}

static uint32_t heap(void)
{
    return bytes(&vm.image[OBJ_HEAP], 4);
}

static void test_load(void)
{
    const program_view builtin = {IN_FLASH, PROGRAM, LUMI_VM_BUILTIN_SIZE, {0, NULL}};
    const program_view wide = {IN_FLASH, PROGRAM, PROGRAM_SIZE, {0, NULL}};
    const program_view two = {IN_FLASH, PROGRAM, 2, {0, NULL}};
    const program_view none = {IN_FLASH, PROGRAM, 0, {0, NULL}};
    const program_view stored = {IN_STORE, LUMI_STORE_BASE + 0x31, 0x900, {0, NULL}};
    unsigned int i;

    setup();
    program(flash, PROGRAM_SIZE, 0x1000, 1);
    /* Into the empty object: unprepared, from the bus and from the copy. */
    put32(&vm.image[OBJ_HEAP], 0x20001800u);
    compare(&builtin, NULL, NULL, 0);
    assert(heap() == 0 && vm.image[0x1000] == 0 && memcmp(vm.image, flash, 0x1000) == 0);
    setup();
    put32(&vm.image[OBJ_HEAP], 0x20001800u);
    compare(&builtin, flash, NULL, 0);
    assert(heap() == 0 && memcmp(vm.image, flash, 0x1000) == 0);
    /* The same program again keeps it prepared; a byte past its size too. */
    put32(&vm.image[OBJ_HEAP], 0x20001800u);
    vm.image[0x1000] = 0x5A;
    compare(&builtin, flash, NULL, 0);
    assert(heap() == 0x20001800u && vm.image[0x1000] == 0x5A);
    /* One byte that differs past the first four unprepares it. */
    vm.image[0x800] ^= 1;
    compare(&builtin, flash, NULL, 0);
    assert(heap() == 0 && vm.image[0x800] == flash[0x800]);
    /* In the first four, against the object's size as it changes. */
    put32(&vm.image[OBJ_HEAP], 0x20001800u);
    vm.image[3] ^= 0x40;
    compare(&builtin, NULL, NULL, 0);
    assert(heap() == 0);
    /* A size below 10 copies 10 bytes; a capacity of 2 or 0, 2 or none. */
    setup();
    program(flash, PROGRAM_SIZE, 5, 2);
    put32(&vm.image[OBJ_HEAP], 0x20001800u);
    compare(&builtin, flash, NULL, 0);
    assert(memcmp(vm.image, flash, 10) == 0 && vm.image[10] == 0);
    setup();
    program(flash, PROGRAM_SIZE, 0x1000, 3);
    put32(&vm.image[OBJ_HEAP], 0x20001800u);
    compare(&two, flash, NULL, 0);
    assert(memcmp(vm.image, flash, 2) == 0 && vm.image[2] == 0 && heap() == 0);
    setup();
    put32(&vm.image[OBJ_HEAP], 0x20001800u);
    compare(&none, flash, NULL, 0);
    assert(heap() == 0x20001800u);
    /* Past 0x1C20 nothing is read or written; the copy beyond the built-in's
     * size is read through the bus. */
    setup();
    program(flash, PROGRAM_SIZE, 0x2300, 4);
    for (i = 0x1C20; i < 0x1F40; ++i)
        vm.image[i] = 0xA5;
    compare(&wide, flash, NULL, 0);
    assert(memcmp(vm.image, flash, 0x1C20) == 0 && vm.image[0x1C20] == 0xA5 && vm.image[0x1F3F] == 0xA5);
    /* A stop mid-copy: in the first four, in the block, past the copy. */
    setup();
    put32(&vm.image[OBJ_HEAP], 0x20001800u);
    compare(&wide, NULL, NULL, PROGRAM + 3);
    setup();
    put32(&vm.image[OBJ_HEAP], 0x20001800u);
    compare(&wide, NULL, NULL, PROGRAM + 0x100);
    assert(heap() == 0 && vm.image[0x100] == 0 && vm.image[0xFF] == flash[0xFF]);
    memcpy(vm.image, flash, 0x1C20);
    put32(&vm.image[OBJ_HEAP], 0x20001800u);
    compare(&wide, NULL, NULL, PROGRAM + 0x100);
    assert(heap() == 0x20001800u && vm.image[0x100] == flash[0x100]);
    setup();
    compare(&wide, flash, NULL, PROGRAM + 0x1500);
    /* A stored program at an odd address, through the bus and the sectors. */
    setup();
    program(area + 0x31, 0x900, 0x700, 5);
    compare(&stored, NULL, NULL, 0);
    setup();
    compare(&stored, NULL, area, 0);
    assert(memcmp(vm.image, area + 0x31, 0x700) == 0);
    /* With the object's header moved, the per-byte copy itself. */
    setup();
    put32(&vm.image[OBJ_HEADER], LUMI_VM_OBJECT + 0x40);
    compare(&builtin, NULL, NULL, 0);
}

static void test_reset_clear(void)
{
    lumi_vm_call c, d;
    const lumi_address_bus bus = {&d, reset_read, reset_write};
    const lumi_vm_reset_access access = {&bus, &d, reset_commit, reset_power, NULL};
    unsigned int i;

    setup();
    for (i = 0; i < 0x1F40; ++i)
        vm.image[i] = (uint8_t)(i * 13 + 7);
    memcpy(&expected, &vm, sizeof vm);
    assert(lumi_vm_begin(&d, &expected, &env));
    lumi_vm_reset_core(&access, LUMI_VM_OBJECT);
    assert(lumi_vm_begin(&c, &vm, &env));
    lumi_vm_reset_program(&c);
    assert(c.status == LUMI_KEYS_OK && d.status == LUMI_KEYS_OK);
    assert(memcmp(&vm, &expected, sizeof vm) == 0);
    for (i = 0; i < 0x1F40; ++i)
        assert(vm.image[i] == 0);
}

/* lumi_vm_load and lumi_vm_boot_load from vm's state: the same VM. */
static void boot_compare(void)
{
    memcpy(&expected, &vm, sizeof vm);
    assert(lumi_vm_load(&expected, &env) == LUMI_KEYS_OK);
    assert(lumi_vm_boot_load(&vm, &env, flash, area) == LUMI_KEYS_OK);
    assert(memcmp(&vm, &expected, sizeof vm) == 0);
}

static void test_boot_load(void)
{
    static const char name[] = "littlefoot_v1";
    uint8_t *entry = area + 8;
    const uint32_t length = 0x600;
    unsigned int i;

    /* No store: the built-in program, slot 0 kept. */
    memset(area, 0xFF, sizeof area);
    setup();
    program(flash, PROGRAM_SIZE, LUMI_VM_BUILTIN_SIZE - 3, 6);
    boot_compare();
    assert(memcmp(vm.image, flash, LUMI_VM_BUILTIN_SIZE - 3) == 0);
    /* A stored program in a BFS1 sector, slot 3 kept. */
    memcpy(area, "BFS1", 4);
    put32(area + 4, 1);
    memcpy(entry, "LFC", 3);
    entry[3] = 0xFF;
    put32(entry + 4, length);
    memset(entry + 8, 0, 8 + LUMI_STORE_NAME_SIZE);
    memcpy(entry + 0x10, name, sizeof name - 1);
    program(entry + 0x28, length, 0x5F0, 7);
    for (i = 0; i < length; ++i)
        entry[8 + (i & 7)] ^= entry[0x28 + i];
    setup();
    vm.image[VM_SLOT - LUMI_VM_OBJECT] = 3;
    boot_compare();
    assert(memcmp(vm.image, entry + 0x28, 0x5F0) == 0);
}

int main(void)
{
    test_load();
    test_reset_clear();
    test_boot_load();
    puts("lumi_vm load tests passed");
    return 0;
}
