/* The fixes of stock's bugs in the LittleFoot VM (docs/fixes/vm.md): for each,
 * the faulty input's new result and a well-formed neighbour's unchanged one.
 * Built with LUMI_FIXES. Programs run in the task's fast loop and again in its
 * checked loop (a native count of 104 keeps the fast loop out).
 */
#include "../src/lumi_vm_core.h"
#include "lumi_consumer.h"
#include "lumi_fix.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define CX_AT (VM_C - LUMI_VM_OBJECT)
#define TOP (LUMI_VM_OBJECT + LUMI_VM_MEMORY)

static lumi_vm vm;
static lumi_keys keys;
static lumi_config config;
static lumi_chord chord;
static lumi_midi_out out;
static lumi_topology topology;
static lumi_midi_in in;
static lumi_store store;
static lumi_consumer consumer;
static lumi_midi_out_config route;
static uint8_t area[LUMI_STORE_SIZE];
static uint32_t timer_reads;
static int checked; /* the checked loop rather than the fast one */

static uint32_t flash_read(void *context, uint32_t address, unsigned int size)
{
    (void)context;
    (void)address;
    (void)size;
    return 0;
}

static uint32_t store_read(void *context, uint32_t address, unsigned int size)
{
    uint32_t k = address - LUMI_STORE_BASE, value = 0;
    unsigned int i;

    (void)context;
    if (k >= LUMI_STORE_SIZE || size > LUMI_STORE_SIZE - k)
        return 0; /* the FLASH registers: never busy */
    for (i = 0; i < size; ++i)
        value |= (uint32_t)area[k + i] << 8 * i;
    return value;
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

/* TIM4's count: a step on at each read, so that a program that does not end
 * leaves the task. */
static uint32_t hook_timer(void *context)
{
    (void)context;
    return timer_reads++;
}

static void hook_refresh(void *context)
{
    (void)context;
}

static const lumi_midi_in_bus flash_bus = {NULL, flash_read, NULL};
static const lumi_midi_in_env in_env = {.bus = &flash_bus};
static const lumi_store_bus store_bus = {NULL, store_read, store_write, store_trap};
static const lumi_vm_hooks hooks = {NULL, hook_timer, hook_refresh};
static lumi_vm_env env = {&out, &route, &chord, &config, &keys, consumer.pairs,
                          &topology, &in, &in_env, &store, &hooks, 0};

static void put16(uint8_t *at, uint32_t value)
{
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8);
}

static uint32_t word(uint32_t offset)
{
    const uint8_t *at = vm.image + offset;

    return at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

static uint32_t context(uint32_t field)
{
    return word(CX_AT + field);
}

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
    memset(area, 0xFF, sizeof area);
    lumi_store_init(&store, &store_bus);
    lumi_vm_init(&vm);
    env.tick = 0;
}

/* A fresh VM holding a program of one function, handleMessage/viii: its code,
 * then tail bytes of 0xAA, the last bytes below the heap; the heap's bytes
 * are 0x51, 0x52 and so on. Returns the program's size.
 */
static uint32_t program(const uint8_t *code, uint32_t length, uint32_t globals, uint32_t heap)
{
    uint8_t *p = vm.image;
    uint32_t size = 14 + length + 4, sum, i;

    setup();
    put16(p + 2, size);
    put16(p + 4, 1);
    put16(p + 6, globals);
    put16(p + 8, heap);
    put16(p + 10, (uint16_t)lumi_vm_hash("handleMessage/viii"));
    put16(p + 12, 14);
    memcpy(p + 14, code, length);
    memset(p + 14 + length, 0xAA, 4);
    for (sum = size, i = 2; i < size; ++i)
        sum = (p[i] + 3 * sum) & 0xFFFF;
    put16(p, sum);
    for (i = 0; i < heap; ++i)
        p[size + i] = (uint8_t)(0x51 + i);
    p[VM_ENABLED - LUMI_VM_OBJECT] = 1;
    if (checked)
        p[OBJ_NATIVES] = LUMI_VM_NATIVES - 1;
    return size;
}

/* The handler's run with arguments 1, 2 and 3: at its start tos is 0 and the
 * stack holds five words, 1, 2, 3, 0 and 0. The task's result. */
static int run_task(void)
{
    int status;

    assert(lumi_vm_queue(&vm, 0, 1, 2, 3) == LUMI_KEYS_OK);
    do {
        timer_reads = 0;
        status = lumi_vm_task(&vm, &env);
    } while (status == LUMI_KEYS_OK && context(CTX_PC) != 0);
    return status;
}

#define RUN(globals, heap, ...)                                           \
    do {                                                                  \
        static const uint8_t code_[] = {__VA_ARGS__};                     \
        size = program(code_, sizeof code_, globals, heap);               \
        assert(run_task() == LUMI_KEYS_OK);                               \
    } while (0)
#define ERROR() vm.image[CX_AT + CTX_ERROR]
#define TOS() context(CTX_TOS)
#define SP() context(CTX_SP)

#define HALT 0x00
#define JUMP_IF_TRUE(to) 0x02, (to), 0
#define JUMP_IF_FALSE(to) 0x03, (to), 0
#define CALL(to) 0x04, (to), 0
#define RET_VOID(n) 0x05, (n)
#define RET_VALUE(n) 0x06, (n)
#define DROP 0x08
#define PUSH_ZEROS(n) 0x0A, (n)
#define PUSH1 0x0C
#define PUSH8(v) 0x0D, (uint8_t)(v)
#define PUSH32(v) 0x0F, (uint8_t)(v), (uint8_t)((v) >> 8), (uint8_t)((v) >> 16), (uint8_t)((v) >> 24)
#define GET_HEAP_BYTE 0x3E
#define GET_HEAP_INT 0x3F
#define GET_HEAP_BITS 0x40
#define SET_HEAP_BYTE 0x41
#define SET_HEAP_INT 0x42
#define DROP5 DROP, DROP, DROP, DROP, DROP /* the handler's stack emptied */

/* F24: the heap's bytes and words take only indices inside the heap. */
static void test_heap_index(void)
{
    uint32_t size;

    RUN(0, 8, PUSH32(0xFFFFFFFFu), GET_HEAP_BYTE, HALT); /* stock: the program's last byte */
    assert(ERROR() == 0 && TOS() == 0);
    RUN(0, 8, PUSH8(1), GET_HEAP_BYTE, HALT);
    assert(ERROR() == 0 && TOS() == 0x52);
    RUN(0, 8, PUSH8(8), GET_HEAP_BYTE, HALT);
    assert(ERROR() == 0 && TOS() == 0);

    RUN(0, 8, PUSH8(0x77), PUSH32(0xFFFFFFFFu), SET_HEAP_BYTE, HALT);
    assert(ERROR() == 0 && vm.image[size - 1] == 0xAA);
    RUN(0, 8, PUSH8(0x77), PUSH8(2), SET_HEAP_BYTE, HALT);
    assert(ERROR() == 0 && vm.image[size + 2] == 0x77 && vm.image[size + 1] == 0x52 && vm.image[size + 3] == 0x54);

    RUN(0, 8, PUSH32(0xFFFFFFFEu), GET_HEAP_INT, HALT); /* stock: 0x5251AAAA */
    assert(ERROR() == 0 && TOS() == 0);
    RUN(0, 8, PUSH8(4), GET_HEAP_INT, HALT);
    assert(ERROR() == 0 && TOS() == 0x58575655u);
    RUN(0, 8, PUSH8(5), GET_HEAP_INT, HALT);
    assert(ERROR() == 0 && TOS() == 0);

    RUN(0, 8, PUSH32(0x11223344u), PUSH32(0xFFFFFFFDu), SET_HEAP_INT, HALT);
    assert(ERROR() == 0 && vm.image[size - 3] == 0xAA && vm.image[size - 1] == 0xAA && vm.image[size] == 0x51);
    RUN(0, 8, PUSH32(0x11223344u), PUSH8(4), SET_HEAP_INT, HALT);
    assert(ERROR() == 0 && word(size + 4) == 0x11223344u && vm.image[size + 3] == 0x54);
}

/* F33: getHeapBits with a start and count whose sum wraps gives 0. */
static void test_heap_bits(void)
{
    uint32_t size;

    RUN(0, 8, PUSH8(16), PUSH32(0xFFFFFFF8u), GET_HEAP_BITS, HALT); /* stock: 512 MiB past the heap */
    assert(ERROR() == 0 && TOS() == 0);
    RUN(0, 8, PUSH32(0xFFFFFFF0u), PUSH8(24), GET_HEAP_BITS, HALT);
    assert(ERROR() == 0 && TOS() == 0);
    RUN(0, 8, PUSH8(8), PUSH8(8), GET_HEAP_BITS, HALT);
    assert(ERROR() == 0 && TOS() == 0x52);
    RUN(0, 8, PUSH8(16), PUSH8(48), GET_HEAP_BITS, HALT);
    assert(ERROR() == 0 && TOS() == 0x5857);
    RUN(0, 8, PUSH8(16), PUSH8(56), GET_HEAP_BITS, HALT);
    assert(ERROR() == 0 && TOS() == 0);
    (void)size;
}

/* F23: pushMultiple0 with a count that does not fit is a stack error, and
 * writes nothing. */
static void test_push_zeros(void)
{
    static const uint8_t code[] = {PUSH_ZEROS(0x80), HALT}, fits[] = {PUSH_ZEROS(0xF0), HALT};
    uint32_t size = 14 + sizeof code + 4, heap = LUMI_VM_MEMORY - 0x100 - size, i;

    /* 59 words of room: stock takes the count for -128 and zeroes 127 words. */
    size = program(code, sizeof code, 0, heap);
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 3);
    for (i = 0; i < heap; ++i)
        assert(vm.image[size + i] == (uint8_t)(0x51 + i));
    /* With room, a count above 127 pushes as stock's does. */
    size = program(fits, sizeof fits, 0, 0);
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && SP() == TOP - 20 - 240 * 4);
    RUN(0, 0, PUSH1, PUSH_ZEROS(3), HALT);
    assert(ERROR() == 0 && SP() == TOP - 24 - 12 && word(SP() + 12 - LUMI_VM_OBJECT) == 0 &&
           word(SP() - LUMI_VM_OBJECT) == 0);
}

/* A pop from the empty stack is a stack error: stock reads the word at the
 * top and leaves sp past it, where the next push writes. */
static void test_pop(void)
{
    uint32_t size;

    RUN(0, 0, DROP5, DROP, PUSH1, PUSH1, HALT);
    assert(ERROR() == 4 && SP() == TOP && word(OBJ_HEADER) == LUMI_VM_OBJECT);
    RUN(2, 0, DROP5, DROP, PUSH1, PUSH1, HALT);
    assert(ERROR() == 4 && SP() == TOP - 8 && word(LUMI_VM_MEMORY - 8) == 0);
    RUN(0, 0, DROP5, 0x20 /* add */, HALT);
    assert(ERROR() == 4 && SP() == TOP);
    RUN(0, 0, DROP, DROP, DROP, DROP, PUSH1, PUSH1, 0x20, HALT);
    assert(ERROR() == 0 && SP() == TOP - 8 && TOS() == 2);
    RUN(0, 0, DROP5, PUSH8(5), HALT);
    assert(ERROR() == 0 && SP() == TOP - 4 && TOS() == 5);
    /* dropMultiple past the last word leaves sp where it is. */
    RUN(0, 0, 0x09, 100, HALT);
    assert(ERROR() == 4 && SP() == TOP - 20);
    RUN(0, 0, 0x09, 6, HALT);
    assert(ERROR() == 4 && SP() == TOP - 20);
    RUN(0, 0, 0x09, 0x80, HALT);
    assert(ERROR() == 4 && SP() == TOP - 20);
    RUN(0, 0, 0x09, 3, HALT);
    assert(ERROR() == 0 && SP() == TOP - 8 && TOS() == 3);
    RUN(0, 0, 0x09, 0xFE, HALT);
    assert(ERROR() == 0 && SP() == TOP - 12);
    (void)size;
}

/* F32: a conditional jump whose pop fails does not jump on. */
static void test_jump_pop(void)
{
    uint32_t size;

    /* 14: five drops; 19: the jump; 22: halt; 23: push1, halt. */
    RUN(0, 0, DROP5, JUMP_IF_FALSE(23), HALT, PUSH1, HALT);
    assert(ERROR() == 4 && SP() == TOP);
    RUN(0, 0, DROP5, 0x31 /* logicalNot: tos 1 */, JUMP_IF_TRUE(24), HALT, PUSH1, HALT);
    assert(ERROR() == 4 && SP() == TOP);
    RUN(0, 0, PUSH1, JUMP_IF_TRUE(19), HALT, PUSH8(9), HALT);
    assert(ERROR() == 0 && TOS() == 9);
    RUN(0, 0, PUSH1, JUMP_IF_FALSE(19), HALT, PUSH8(9), HALT);
    assert(ERROR() == 0 && TOS() == 0);
    (void)size;
}

/* F25: a return never takes sp past the top. */
static void test_return(void)
{
    uint32_t size;

    RUN(0, 0, PUSH1, RET_VOID(200), HALT);
    assert(ERROR() == 4 && SP() <= TOP);
    RUN(0, 0, PUSH1, RET_VOID(6), HALT); /* the return address's word would be the one at the top */
    assert(ERROR() == 4 && SP() <= TOP);
    RUN(0, 0, DROP5, RET_VALUE(0), HALT); /* stock: the header word for an address */
    assert(ERROR() == 4 && SP() == TOP);
    RUN(1, 0, DROP5, RET_VALUE(0), HALT); /* stock: global 0, a 0, ends the handler */
    assert(ERROR() == 4 && SP() == TOP - 4);
    RUN(0, 0, PUSH8(22), 0x10 /* dup: the address 22 on the stack */, RET_VALUE(9), HALT, HALT);
    assert(ERROR() == 4 && SP() <= TOP);
    /* 14: push8 7; 16: call 20; 19: halt; 20: retVoid 0. */
    RUN(0, 0, PUSH8(7), CALL(20), HALT, RET_VOID(0));
    assert(ERROR() == 0 && TOS() == 7 && SP() == TOP - 24);
    /* 20: push8 9, retValue 0. */
    RUN(0, 0, PUSH8(7), CALL(20), HALT, PUSH8(9), RET_VALUE(0));
    assert(ERROR() == 0 && TOS() == 9 && SP() == TOP - 28);
    /* The handler's own end: the 0 its setup pushed. */
    RUN(0, 0, DROP, DROP, DROP, DROP, RET_VALUE(0), PUSH1);
    assert(ERROR() == 0 && SP() == TOP);
    RUN(0, 0, DROP, DROP, DROP, DROP, RET_VOID(0), PUSH1);
    assert(ERROR() == 0 && SP() == TOP - 4);
    (void)size;
}

/* A fresh VM whose handler calls the native with these arguments and halts;
 * the caller sets the state the native meets, then runs the task. */
static void native(const char *name, unsigned int count, uint32_t a, uint32_t b, uint32_t d)
{
    const uint32_t arguments[3] = {a, b, d};
    uint8_t code[20];
    uint32_t n = 0, id = (uint16_t)lumi_vm_hash(name);
    unsigned int i, k;

    for (i = count; i-- != 0;) { /* the first argument on top */
        code[n++] = 0x0F;
        for (k = 0; k < 4; ++k)
            code[n++] = (uint8_t)(arguments[i] >> 8 * k);
    }
    code[n++] = 0x07;
    code[n++] = (uint8_t)id;
    code[n++] = (uint8_t)(id >> 8);
    code[n++] = HALT;
    program(code, n, 0, 0);
}

static void set_config(uint32_t id, int32_t value)
{
    int32_t index;

    assert(lumi_config_table_find(&config.table, id, &index));
    config.table.entries[index].value = value;
}

/* F2: mod by 0 is the dividend. */
static void test_mod(void)
{
    native("mod/iii", 2, 7, 0, 0);
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && TOS() == 7);
    native("mod/iii", 2, 0xFFFFFFF9u, 0, 0);
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && TOS() == 0xFFFFFFF9u);
    native("mod/iii", 2, 7, 3, 0);
    assert(run_task() == LUMI_KEYS_OK && TOS() == 1);
    native("mod/iii", 2, 0xFFFFFFF9u, 3, 0);
    assert(run_task() == LUMI_KEYS_OK && TOS() == 2); /* stock's mod is never negative for a positive divisor */
}

/* F6: an index past the native's own table does nothing and gives 0. */
static void test_native_index(void)
{
    static lumi_midi_out sent;
    uint32_t i;

    for (i = 64; i < 256; i += i < 70 ? 1 : 37) {
        native("getBlockIdForBlockInCluster/ii", 1, i, 0, 0);
        memset(topology.image + LUMI_TOPOLOGY_RECORD, 0x5A, 8 * LUMI_TOPOLOGY_RECORD_SIZE);
        assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && TOS() == 0);
    }
    native("getBlockIdForBlockInCluster/ii", 1, 63, 0, 0);
    memset(topology.image + LUMI_TOPOLOGY_BLOCK_IDS + 4 * 63, 0x21, 4);
    assert(run_task() == LUMI_KEYS_OK && TOS() == 0x21212121u);

    for (i = 24; i < 256; i += 29) {
        native("getSensorValue/iii", 2, i, 0, 0);
        assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && TOS() == 0);
    }
    native("getSensorValue/iii", 2, 23, 0, 0);
    consumer.pairs[23].side[0] = 4.0f;
    consumer.pairs[23].side[1] = 6.0f;
    assert(run_task() == LUMI_KEYS_OK && TOS() == 5);

    for (i = 16; i < 256; i += i < 20 ? 1 : 47) {
        native("deassignChannel/vii", 2, 60, i, 0);
        memset(out.last_bend, 0x11, sizeof out.last_bend);
        memset(out.last_pressure, 0x11, sizeof out.last_pressure);
        memset(out.last_slide, 0x11, sizeof out.last_slide);
        memset(out.poly, 0x11, sizeof out.poly);
        sent = out;
        memset(sent.poly, 0xFF, sizeof sent.poly); /* every poly pressure forgotten, as stock */
        assert(run_task() == LUMI_KEYS_OK && ERROR() == 0);
        assert(memcmp(&sent, &out, sizeof out) == 0);
    }
    native("deassignChannel/vii", 2, 60, 15, 0);
    memset(out.last_bend, 0x11, sizeof out.last_bend);
    memset(out.poly, 0x11, sizeof out.poly);
    keys.channels.count[15] = 2;
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0);
    assert(out.last_bend[15] == 0xFFFF && out.last_bend[14] == 0x1111 && out.poly[0][0] == 0xFF);
    assert(keys.channels.count[15] == 1 && keys.channels.released[15] == 60);
}

/* F26: no bend for a channel past 15. */
static void test_bend_channel(void)
{
    static lumi_midi_out sent;
    uint32_t i;

    for (i = 16; i < 256; i += i < 20 ? 1 : 59) {
        native("sendPitchBend/vii", 2, i, 0x1234, 0);
        sent = out;
        assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && memcmp(&sent, &out, sizeof out) == 0);
        native("sendPitchBend/viii", 3, i, 0x1234, 100);
        sent = out;
        assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && memcmp(&sent, &out, sizeof out) == 0);
    }
    native("sendPitchBend/vii", 2, 15, 0x1234, 0);
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && out.bend[15].current == 0x1234);
    native("sendPitchBend/viii", 3, 15, 0x1234, 100);
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && out.bend[15].target == 0x1234 && out.bend[15].counter > 31);
}

/* F27: a message of one or two bytes goes with zeros after them. */
static void test_send_midi(void)
{
    native("sendMIDI/vi", 1, 0xB3, 0, 0);
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0);
    native("sendMIDI/vii", 2, 0xB3, lumi_midi_out_value(&route, LUMI_MIDI_OUT_SLIDE_CC), 0);
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0);
    /* A message short of its data bytes is not sent; a whole two-byte one is. */
    native("sendMIDI/vii", 2, 0xE3, 0x44, 0);
    out.filter = 1;
    out.last_bend[3] = 0x1234;
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && out.last_bend[3] == 0x1234);
    native("sendMIDI/vii", 2, 0xD3, 0x44, 0);
    out.filter = 1;
    out.last_pressure[3] = 0;
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && out.last_pressure[3] == 0x44);
    native("sendMIDI/vii", 2, 0xA3, 0x44, 0);
    out.filter = 1;
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0);
    /* A SysEx in single bytes is collected as before. */
    native("sendMIDI/vi", 1, 0xF0, 0, 0);
    assert(run_task() == LUMI_KEYS_OK && out.sysex_length == 1);
    native("sendMIDI/viii", 3, 0xE3, 0x44, 0x55);
    out.filter = 1;
    assert(run_task() == LUMI_KEYS_OK && out.last_bend[3] == 0x5544);
}

/* F28: the allocator scores and counts channels 0 to 15 only. */
static void test_assign_channel(void)
{
    static lumi_keys held;
    uint32_t i;

    /* Channels 3 to 200: a vacant one of 3 to 15. */
    native("assignChannel/ii", 1, 60, 0, 0);
    set_config(2, 0);
    set_config(0, 3);
    set_config(1, 201);
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && TOS() == 2 && keys.channels.count[2] == 1);
    /* The same with every channel sounding: the scores of 2 to 15. */
    native("assignChannel/ii", 1, 60, 0, 0);
    set_config(2, 0);
    set_config(0, 3);
    set_config(1, 201);
    for (i = 0; i < 16; ++i)
        keys.channels.count[i] = (uint8_t)(20 - i);
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && TOS() == 15 && keys.channels.count[15] == 6);
    /* A range that starts past 15, and the single channel past 15: nothing recorded. */
    for (i = 0; i < 3; i += 2) {
        native("assignChannel/ii", 1, 60, 0, 0);
        set_config(2, (int32_t)i);
        set_config(0, 0);
        set_config(1, 0);
        keys.channels.last = 7;
        memset(keys.channels.count, 1, sizeof keys.channels.count);
        held = keys;
        assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && TOS() == 15);
        held.channels.mode = (uint8_t)i;
        held.channels.zone = keys.channels.zone;
        held.channels.lo = 255;
        held.channels.hi = 255;
        assert(memcmp(&held, &keys, sizeof keys) == 0);
    }
    /* Channels 3 to 5. */
    native("assignChannel/ii", 1, 60, 0, 0);
    set_config(2, 0);
    set_config(0, 4);
    set_config(1, 6);
    keys.channels.last = 4;
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && TOS() == 5 && keys.channels.count[5] == 1 &&
           keys.channels.last == 5);
}

/* C5 in the VM's note: a chord id past the table sends the note alone. */
static void test_note_chord(void)
{
    native("sendNoteOn/viii", 3, 2, 60, 100);
    set_config(24, 100);
    set_config(22, 100);
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0);
    native("sendNoteOn/viii", 3, 2, 60, 100);
    set_config(24, 0x12345);
    set_config(5, 0x12345);
    set_config(6, 0x12345);
    set_config(27, -70000);
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0);
}

/* The arguments of a native are words of the stack. */
static void test_native_arguments(void)
{
    uint8_t code[12] = {DROP5, 0x07, 0, 0, HALT};
    uint32_t id = (uint16_t)lumi_vm_hash("makeARGB/iiiii");

    code[6] = (uint8_t)id;
    code[7] = (uint8_t)(id >> 8);
    program(code, 9, 0, 0);
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 4 && SP() <= TOP);
    code[3] = code[4] = PUSH1; /* five words with the one the call pushes */
    program(code, 9, 0, 0);
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && SP() == TOP - 4);
}

/* The task's calls a glide of the given time takes from 0 to 0x2000 on
 * channel 3, the bend rising at every flush; the bend it ends on in *end. */
static uint32_t glide_calls(uint32_t time, uint32_t *end)
{
    uint32_t calls = 0, last = 0;

    native("sendPitchBend/viii", 3, 3, 0x2000, time);
    out.bend[3].current = 0;
    assert(run_task() == LUMI_KEYS_OK && ERROR() == 0 && out.bend[3].current == 0);
    while (out.bend[3].counter > 31) {
        timer_reads = 0;
        assert(lumi_vm_task(&vm, &env) == LUMI_KEYS_OK);
        assert(out.bend[3].current >= last && out.bend[3].current <= 0x2000);
        last = out.bend[3].current;
        ++calls;
        assert(calls < 20000);
    }
    *end = last;
    return calls;
}

/* F10, F30: a glide lasts the time it was given, to the 16 ms of the flush
 * (the task runs twice a millisecond), and ends on its target. */
static void test_glide(void)
{
    static const uint16_t times[] = {32, 33, 47, 48, 100, 250, 1000, 5999, 6000};
    uint32_t i, calls, end, flushes;

    for (i = 0; i < sizeof times / sizeof times[0]; ++i) {
        calls = glide_calls(times[i], &end);
        flushes = times[i] / 16u;
        assert(calls > 32 * (flushes - 1) && calls <= 32 * flushes);
        assert(end == 0x2000);
    }
    /* The times stock clamps: below 32 ms, and above 6000 or negative. */
    assert(glide_calls(0, &end) <= 64 && end == 0x2000);
    calls = glide_calls(0xFFFFFFFFu, &end);
    assert(calls > 32 * 374 && calls <= 32 * 375 && end == 0x2000);
}

static uint8_t packet[320];
static uint32_t packet_bits;
static lumi_queue nordic;
static uint8_t nordic_bytes[1024];

/* A host packet's header in a fresh setup with a queue to the Nordic. */
static void packet_begin(void)
{
    static const uint8_t header[6] = {0xF0, 0x00, 0x21, 0x10, 0x77, 0x00};

    setup();
    lumi_queue_init(&nordic, nordic_bytes, sizeof nordic_bytes);
    out.nordic = &nordic;
    memset(packet, 0, sizeof packet);
    memcpy(packet, header, sizeof header);
    packet_bits = 0;
}

/* The value's low bits, 7 to a byte. */
static void packet_put(uint32_t value, uint32_t bits)
{
    for (; bits != 0; --bits, ++packet_bits, value >>= 1)
        packet[6 + packet_bits / 7] |= (uint8_t)((value & 1) << packet_bits % 7);
}

/* A whole byte, its bit 7 too, at a byte's start. */
static void packet_byte(uint32_t value)
{
    assert(packet_bits % 7 == 0);
    packet[6 + packet_bits / 7] = (uint8_t)value;
    packet_bits += 7;
}

/* The packet closed and decoded, with the bytes after it set to after. */
static int packet_send(uint32_t after)
{
    uint32_t size = (packet_bits + 6) / 7;

    packet[6 + size] = lumi_packet_checksum(packet + 6, size);
    packet[7 + size] = 0xF7;
    memset(packet + 8 + size, (int)after, 8);
    return lumi_vm_packet(&vm, &env, packet, (uint16_t)(size + 8), size + 16);
}

/* F18: no field is read past the packet's payload, and a packet shorter than
 * its frame is ignored. */
static void test_packet_bounds(void)
{
    lumi_config_entry entry;
    int32_t index;
    uint32_t after, length;

    /* Config command 4, the whole entry of id 9. */
    packet_begin();
    assert(lumi_config_table_find(&config.table, 9, &index));
    packet_put(0x10, 7);
    packet_put(4, 4);
    packet_put(9, 8);
    packet_put(3, 32);
    packet_put(1, 32);
    packet_put(5, 32);
    assert(packet_send(0) == LUMI_KEYS_OK);
    assert(config.table.entries[index].value == 3 && config.table.entries[index].min == 1 &&
           config.table.entries[index].max == 5);
    /* The same cut short, in the maximum and before the value. */
    for (after = 0; after < 0x80; after += 0x7F) {
        packet_begin();
        entry = config.table.entries[index];
        packet_put(0x10, 7);
        packet_put(4, 4);
        packet_put(9, 8);
        packet_put(3, 32);
        packet_put(1, 32);
        packet_put(5, 9);
        assert(packet_send(after) == LUMI_KEYS_OK);
        assert(memcmp(&entry, &config.table.entries[index], sizeof entry) == 0);
        packet_begin();
        packet_put(0x10, 7);
        packet_put(4, 4);
        packet_put(9, 8);
        assert(packet_send(after) == LUMI_KEYS_OK);
        assert(memcmp(&entry, &config.table.entries[index], sizeof entry) == 0);
        /* A set of id 9 without its value. */
        packet_begin();
        packet_put(0x10, 7);
        packet_put(0, 4);
        packet_put(9, 8);
        assert(packet_send(after) == LUMI_KEYS_OK);
        assert(memcmp(&entry, &config.table.entries[index], sizeof entry) == 0);
    }
    /* The fields before the cut are taken: a ping (command 3), then the cut entry. */
    packet_begin();
    env.tick = 1234;
    packet_put(1, 7);
    packet_put(3, 9);
    packet_put(0x10, 7);
    packet_put(4, 4);
    assert(packet_send(0x7F) == LUMI_KEYS_OK && word(VM_CHANGED - LUMI_VM_OBJECT) == 1234);
    /* Lengths below a frame's. */
    for (length = 0; length < 9; ++length) {
        static lumi_vm held;

        packet_begin();
        memset(packet + 6, 0x7F, 16);
        assert(lumi_vm_packet(&vm, &env, packet, 8, 22) == LUMI_KEYS_OK); /* the acknowledgement set */
        held = vm;
        assert(lumi_vm_packet(&vm, &env, packet, (uint16_t)length, 22) == LUMI_KEYS_OK);
        assert(memcmp(&held, &vm, sizeof vm) == 0);
    }
}

/* A message for the Nordic of n bytes (type 4) or a name of n (type 0x20). */
static int packet_text(uint32_t type, uint32_t n)
{
    uint32_t i;

    packet_begin();
    packet_put(type, 7);
    packet_byte(n);
    for (i = 0; i < n; ++i)
        packet_put(0x41 + i % 26, 7);
    return packet_send(0);
}

/* F29: a message or a name longer than its place in the frame is not sent. */
static void test_packet_frame(void)
{
    uint32_t n;

    for (n = 0; n < 256; ++n) {
        assert(packet_text(4, n) == LUMI_KEYS_OK);
        assert((lumi_queue_used(&nordic) != 0) == (n <= 0x80));
        assert(vm.api == 1); /* read all the same: the host is in charge */
    }
    for (n = 0; n < 256; ++n) {
        assert(packet_text(0x20, n) == LUMI_KEYS_OK);
        assert((lumi_queue_used(&nordic) != 0) == (n <= 36));
    }
    /* A field after a message too long is decoded: the version request. */
    packet_begin();
    packet_put(0x20, 7);
    packet_byte(40);
    for (n = 0; n < 40; ++n)
        packet_put(0x41, 7);
    packet_put(0x12, 7);
    assert(packet_send(0) == LUMI_KEYS_OK && lumi_queue_used(&nordic) != 0);
}

static uint32_t random_state;

static uint32_t random32(void)
{
    random_state = random_state * 1664525u + 1013904223u;
    return random_state >> 8;
}

/* Random programs, hostile ones: the task never fails, a running program's sp
 * stays in the stack, nothing past the VM's memory changes but the context
 * and the event queue, the program's bytes stay, the heap's too without an
 * op that writes them, and the two loops agree. */
static void test_fuzz(void)
{
    static const uint8_t operands[0x43] = {[0x01] = 2, [0x02] = 2, [0x03] = 2, [0x04] = 2, [0x05] = 1, [0x06] = 1,
                                           [0x07] = 2, [0x09] = 1, [0x0A] = 1, [0x0D] = 1, [0x0E] = 2, [0x0F] = 4,
                                           [0x18] = 1, [0x19] = 2, [0x1A] = 1, [0x1B] = 2, [0x1C] = 2, [0x1D] = 2};
    static const uint8_t edge[] = {0, 1, 2, 3, 4, 8, 0x10, 0x20, 0x7F, 0x80, 0xF0, 0xFC, 0xFD, 0xFE, 0xFF};
    static lumi_vm before, fast;
    uint8_t code[96];
    uint32_t seed, length, i, k, op, globals, heap, size, sp, tasks;
    int status;

    for (seed = 1; seed <= 6000; ++seed) {
        random_state = seed;
        length = 8 + random32() % (sizeof code - 8);
        for (i = 0; i < length;) {
            op = random32() % 0x48; /* some not ops */
            if (op == 0x07 || (op == 0 && random32() % 4 != 0) || ((seed & 1) != 0 && op >= 0x41))
                op = 0x0C + random32() % 4;
            code[i++] = (uint8_t)op;
            for (k = op < 0x43 ? operands[op] : 0; k != 0 && i < length; --k)
                code[i++] = random32() % 3 == 0 ? (uint8_t)random32()
                                                : (random32() & 1) != 0 ? edge[random32() % sizeof edge]
                                                                        : (uint8_t)(14 + random32() % length);
        }
        globals = random32() % 4;
        heap = random32() % 3 == 0 ? LUMI_VM_MEMORY - 0x80 - 4 * globals - (14 + length + 4) - 4 * (random32() % 8)
                                   : random32() % 64;
        for (checked = 0; checked < 2; ++checked) {
            size = program(code, length, globals, heap);
            before = vm;
            assert(lumi_vm_queue(&vm, 0, 1, 2, 3) == LUMI_KEYS_OK);
            for (tasks = 0; tasks < 6; ++tasks) {
                timer_reads = 0;
                status = lumi_vm_task(&vm, &env);
                assert(status == LUMI_KEYS_OK);
                sp = SP();
                assert(context(CTX_TOP) == TOP - 4 * globals && context(CTX_LIMIT) == LUMI_VM_OBJECT + size + heap);
                assert(sp + 4 >= context(CTX_LIMIT) && sp <= context(CTX_TOP));
                if (context(CTX_PC) != 0) /* an error has stopped it */
                    assert(sp >= context(CTX_LIMIT) && ERROR() == 2);
            }
            for (i = LUMI_VM_MEMORY; i < LUMI_VM_IMAGE; ++i) {
                if (i >= OBJ_HEAP && i < OBJ_HEAP_SIZE + 2)
                    continue; /* the program prepared */
                if (i >= CX_AT + CTX_OBJECT && i < CX_AT + CTX_COUNT + 1)
                    continue;
                if (i >= VM_EVENTS - LUMI_VM_OBJECT && i < VM_EVENTS - LUMI_VM_OBJECT + 16)
                    continue;
                assert(vm.image[i] == before.image[i]);
            }
            assert(memcmp(vm.image, before.image, size) == 0);
            if ((seed & 1) != 0) /* no op that writes the heap */
                assert(memcmp(vm.image + size, before.image + size, heap) == 0);
            if (!checked)
                fast = vm;
        }
        fast.image[OBJ_NATIVES] = LUMI_VM_NATIVES - 1;
        fast.sane = vm.sane;
        assert(memcmp(&fast, &vm, sizeof vm) == 0);
    }
    checked = 0;
}

/* Random packets with a good checksum, some of bytes with bit 7 set, and a
 * random program run between them: neither the decoder nor the task fails. */
static void test_packet_fuzz(void)
{
    static const uint8_t types[] = {1, 2, 3, 4, 0x10, 0x11, 0x12, 0x20};
    uint32_t seed, size, i, k;

    packet_begin();
    for (seed = 1; seed <= 60000; ++seed) {
        random_state = seed;
        if (seed % 64 == 0)
            packet_begin();
        size = random32() % 4 == 0 ? random32() % 300 : random32() % 24;
        for (i = 0; i < size; ++i)
            packet[6 + i] = (uint8_t)(random32() % 8 == 0 ? random32() : random32() & (random32() & 0x7F));
        if (size != 0 && random32() % 8 != 0)
            packet[6] = types[random32() % sizeof types];
        if (size > 2 && packet[6] == 2 && random32() % 2 == 0) { /* the next sequence number */
            k = (word(VM_SEQUENCE - LUMI_VM_OBJECT) + 1) & 0x3FF;
            packet[7] = k & 0x7F;
            packet[8] = (uint8_t)((packet[8] & 0x7C) | k >> 7);
        }
        packet[6 + size] = lumi_packet_checksum(packet + 6, size);
        packet[7 + size] = 0xF7;
        assert(lumi_vm_packet(&vm, &env, packet, (uint16_t)(size + 8), size + 8) == LUMI_KEYS_OK);
        for (k = 0; k < 3; ++k) {
            timer_reads = 0;
            env.tick += 3;
            assert(lumi_vm_task(&vm, &env) == LUMI_KEYS_OK);
        }
        lumi_queue_init(&nordic, nordic_bytes, sizeof nordic_bytes);
    }
}

/* Random calls of the natives with random arguments and settings: the task
 * never fails, sp stays in the stack, the program's bytes stay and the two
 * loops end alike. */
static void test_native_fuzz(void)
{
    static const uint32_t edge[] = {0, 1, 2, 15, 16, 17, 23, 24, 47, 48, 63, 64, 127, 128, 255, 256, 0x7FFF,
                                    0x8000, 0xFFFF, 0x10000, 0x7FFFFFFF, 0x80000000u, 0xFFFFFFF0u, 0xFFFFFFFFu,
                                    0x3F800000u, 0x41C00000u, 0xC1C00000u, 0x7F800000u, 0x7FC00000u};
    static const uint8_t ids[] = {0, 1, 2, 5, 6, 9, 22, 24, 27, 40};
    static lumi_vm before, fast;
    uint8_t code[120];
    int32_t index, settings[sizeof ids];
    uint32_t seed, length, i, k, v, id, size, sp, tasks;

    for (seed = 1; seed <= 20000; ++seed) {
        random_state = seed;
        for (length = 0; length < sizeof code - 9;) {
            if (random32() % 3 != 0) {
                v = random32() % 4 == 0 ? random32() : edge[random32() % (sizeof edge / sizeof edge[0])];
                code[length++] = 0x0F;
                for (k = 0; k < 4; ++k)
                    code[length++] = (uint8_t)(v >> 8 * k);
            } else {
                id = (uint16_t)vm.id[random32() % (LUMI_VM_NATIVES - 1)];
                code[length++] = 0x07;
                code[length++] = (uint8_t)id;
                code[length++] = (uint8_t)(id >> 8);
            }
        }
        code[length++] = HALT;
        for (i = 0; i < sizeof ids; ++i)
            settings[i] = (int32_t)(random32() % 3 == 0 ? random32() << 8
                                                       : edge[random32() % (sizeof edge / sizeof edge[0])]);
        for (checked = 0; checked < 2; ++checked) {
            size = program(code, length, 0, 16);
            for (i = 0; i < sizeof ids; ++i)
                if ((seed & 3) != 0 && lumi_config_table_find(&config.table, ids[i], &index))
                    config.table.entries[index].value = settings[i];
            before = vm;
            assert(lumi_vm_queue(&vm, 0, 1, 2, 3) == LUMI_KEYS_OK);
            for (tasks = 0; tasks < 4; ++tasks) {
                timer_reads = 0;
                env.tick += 1;
                assert(lumi_vm_task(&vm, &env) == LUMI_KEYS_OK);
                sp = SP();
                assert(sp + 4 >= context(CTX_LIMIT) && sp <= context(CTX_TOP));
            }
            assert(memcmp(vm.image, before.image, size) == 0);
            if (!checked)
                fast = vm;
        }
        assert(memcmp(fast.image + CX_AT + CTX_SP, vm.image + CX_AT + CTX_SP, 4) == 0);
        assert(memcmp(fast.image + CX_AT + CTX_TOS, vm.image + CX_AT + CTX_TOS, 4) == 0);
        assert(fast.image[CX_AT + CTX_ERROR] == ERROR());
    }
    checked = 0;
}

int main(void)
{
    for (checked = 0; checked < 2; ++checked) {
        test_heap_index();
        test_heap_bits();
        test_push_zeros();
        test_pop();
        test_jump_pop();
        test_return();
        test_native_arguments();
        test_mod();
        test_native_index();
        test_bend_channel();
        test_send_midi();
        test_assign_channel();
        test_note_chord();
    }
    test_glide();
    test_packet_bounds();
    test_packet_frame();
    test_fuzz();
    test_packet_fuzz();
    test_native_fuzz();
    puts("fix_vm: F2 F6 F10 F18 F23-F30 F32 F33, the empty pop and the program, native and packet fuzz pass");
    return 0;
}
