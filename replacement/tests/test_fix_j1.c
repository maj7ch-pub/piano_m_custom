/* The join/octave fix (docs/fixes/j1.md, LUMI_FIX_JOIN_OCTAVE): two blocks in one process,
 * each with its own VM, config table, topology and queue to the Nordic. Each runs a LittleFoot
 * program that does what the topology part of repaint does: the owner's (item 8 active,
 * compared with the stored value: CustomRoliPianoM.littlefoot, updateTopologyShift) or the
 * built-in's (item 8 inactive, compared with the program's own copy). The test stands in for
 * the Nordics: it takes each block's queue and hands a packet for the other block to that
 * block's packet decoder, as the handler does for a 77 from the Nordic.
 *
 * Built with LUMI_FIXES. A block marked stock is one that keeps the replica (the Piano M): it
 * runs the same code, and the test does for it what the fix took out, for item 8 only: sends
 * the cluster set when its program changes the item, and stores one that arrives.
 *
 *   test_fix_j1          the fix: every test fails with -DLUMI_FIX_JOIN_OCTAVE=0
 *   test_fix_j1 <1..4>   one of them
 *   test_fix_j1 stock    built with -DLUMI_FIX_JOIN_OCTAVE=0: stock's ping-pong, shown
 */
#include "../src/lumi_vm_core.h"
#include "lumi_consumer.h"
#include "lumi_fix.h"
#include "lumi_packet.h"
#include "lumi_queue.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { OWNER, BUILTIN };

typedef struct block {
    lumi_vm vm;
    lumi_keys keys;
    lumi_config config;
    lumi_chord chord;
    lumi_midi_out out;
    lumi_topology topology;
    lumi_midi_in in;
    lumi_store store;
    lumi_consumer consumer;
    lumi_midi_out_config route;
    lumi_queue nordic;
    lumi_store_bus store_bus;
    lumi_vm_env env;
    uint8_t nordic_bytes[4096];
    uint8_t area[LUMI_STORE_SIZE];
    uint32_t uid, heap;
    uint32_t flash_writes;
    int stock;         /* keeps the replica: see the top */
    uint32_t to_block; /* cluster sets of item 8 sent to the other block */
    uint32_t stored;   /* ... that changed the value here */
    uint32_t ignored;  /* ... that the fix ignored here */
    uint32_t to_host;  /* config notifications of item 8 to the host */
} block;

static block left, right;
static uint32_t timer_reads;
static int lose; /* the next cluster set of item 8 is lost on its way */

static uint32_t flash_read(void *context, uint32_t address, unsigned int size)
{
    (void)context;
    (void)address;
    (void)size;
    return 0;
}

static uint32_t store_read(void *context, uint32_t address, unsigned int size)
{
    block *b = context;
    uint32_t k = address - LUMI_STORE_BASE, value = 0;
    unsigned int i;

    if (k >= LUMI_STORE_SIZE || size > LUMI_STORE_SIZE - k)
        return 0; /* the FLASH registers: never busy */
    for (i = 0; i < size; ++i)
        value |= (uint32_t)b->area[k + i] << 8 * i;
    return value;
}

static void store_write(void *context, uint32_t address, uint32_t value)
{
    block *b = context;

    (void)address;
    (void)value;
    ++b->flash_writes;
}

static void store_trap(void *context)
{
    (void)context;
    assert(!"store trap");
}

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
static const lumi_vm_hooks hooks = {NULL, hook_timer, hook_refresh};

static void put16(uint8_t *at, uint32_t value)
{
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8);
}

static void put32(uint8_t *at, uint32_t value)
{
    put16(at, value);
    put16(at + 2, value >> 16);
}

/* The program, as bytecode (rea/stm32-asm/vm-notes.md section 4). */
typedef struct {
    uint8_t code[200];
    uint32_t n;
} listing;

static void op(listing *l, uint32_t byte)
{
    assert(l->n < sizeof l->code);
    l->code[l->n++] = (uint8_t)byte;
}

static void op16(listing *l, uint32_t o, uint32_t value)
{
    op(l, o);
    op(l, value);
    op(l, value >> 8);
}

static void native(listing *l, const char *name)
{
    op16(l, 0x07, (uint16_t)lumi_vm_hash(name));
}

/* A jump whose target land() sets. */
static uint32_t jump(listing *l, uint32_t o)
{
    op16(l, o, 0);
    return l->n - 2;
}

static void land(listing *l, uint32_t at)
{
    put16(l->code + at, 14 + l->n);
}

#define JUMP 0x01
#define IF_TRUE 0x02
#define IF_FALSE 0x03
#define PUSH0 0x0B
#define PUSH1 0x0C
#define PUSH8 0x0D
#define GLOBAL 0x1C     /* dupFromGlobal */
#define TO_GLOBAL 0x1D  /* dropToGlobal */
#define ADD 0x20
#define MUL 0x22
#define SUB 0x24
#define DIV 0x26
#define NOT_ZERO 0x33
#define ABOVE_ZERO 0x34
#define HEAP_BYTE 0x3E
#define TO_HEAP_BYTE 0x41

/* handleMessage, once per repaint. Globals: 0 the built-in's copy of what it last set, 1 the
 * initialise done, 2 the new topology octave. Heap byte 0 counts the runs.
 *
 *   initialise (once): owner's: setLocalConfigActiveState(8, true, true); built-in: copy = 255
 *   width > 1: new = (getClusterXpos() - (getClusterWidth() - 1) / 2) * 2; else new = 0
 *   owner's:   if (getLocalConfig(8) != new) setLocalConfig(8, new)
 *   built-in:  if (copy != new) { copy = new; setLocalConfig(8, new) }
 */
static void listing_of(listing *l, int kind)
{
    uint32_t done, single, joined, same;

    l->n = 0;
    op16(l, GLOBAL, 1);
    done = jump(l, IF_TRUE);
    op(l, PUSH1);
    op16(l, TO_GLOBAL, 1);
    if (kind == OWNER) {
        op(l, PUSH1);
        op(l, PUSH1);
        op(l, PUSH8), op(l, 8);
        native(l, "setLocalConfigActiveState/vibb");
    } else {
        op16(l, 0x0E, 255);
        op16(l, TO_GLOBAL, 0);
    }
    land(l, done);
    native(l, "getClusterWidth/i");
    op(l, PUSH1);
    op(l, SUB);
    op(l, ABOVE_ZERO);
    single = jump(l, IF_FALSE);
    native(l, "getClusterXpos/i");
    native(l, "getClusterWidth/i");
    op(l, PUSH1);
    op(l, SUB);
    op(l, PUSH8), op(l, 2);
    op(l, DIV);
    op(l, SUB);
    op(l, PUSH8), op(l, 2);
    op(l, MUL);
    op16(l, TO_GLOBAL, 2);
    joined = jump(l, JUMP);
    land(l, single);
    op(l, PUSH0);
    op16(l, TO_GLOBAL, 2);
    land(l, joined);
    if (kind == OWNER) {
        op(l, PUSH8), op(l, 8);
        native(l, "getLocalConfig/ii");
    } else {
        op16(l, GLOBAL, 0);
    }
    op16(l, GLOBAL, 2);
    op(l, SUB);
    op(l, NOT_ZERO);
    same = jump(l, IF_FALSE);
    if (kind == BUILTIN) {
        op16(l, GLOBAL, 2);
        op16(l, TO_GLOBAL, 0);
    }
    op16(l, GLOBAL, 2);
    op(l, PUSH8), op(l, 8);
    native(l, "setLocalConfig/vii");
    land(l, same);
    op(l, PUSH0);
    op(l, HEAP_BYTE);
    op(l, PUSH1);
    op(l, ADD);
    op(l, PUSH0);
    op(l, TO_HEAP_BYTE);
    op(l, 0x00);
}

/* A block as after start-up, alone, with its program. */
static void start(block *b, uint32_t uid, uint8_t device, int kind, int stock)
{
    lumi_keys_config k;
    const float references[3] = {0};
    listing l;
    uint8_t *p = b->vm.image;
    uint32_t size, sum, i;

    memset(b, 0, sizeof *b);
    b->uid = uid;
    b->stock = stock;
    lumi_config_init(&b->config);
    lumi_keys_config_defaults(&k);
    assert(lumi_keys_init(&b->keys, &k, references) == LUMI_KEYS_OK);
    lumi_topology_init(&b->topology);
    lumi_chord_init(&b->chord);
    lumi_queue_init(&b->nordic, b->nordic_bytes, sizeof b->nordic_bytes);
    lumi_midi_out_init(&b->out, NULL, &b->nordic, &b->chord);
    lumi_midi_out_config_defaults(&b->route);
    lumi_consumer_init(&b->consumer);
    lumi_midi_in_init(&b->in);
    b->in.device = device;
    memset(b->area, 0xFF, sizeof b->area);
    b->store_bus = (lumi_store_bus){b, store_read, store_write, store_trap};
    lumi_store_init(&b->store, &b->store_bus);
    lumi_vm_init(&b->vm);
    b->env = (lumi_vm_env){&b->out, &b->route, &b->chord, &b->config, &b->keys, b->consumer.pairs,
                           &b->topology, &b->in, &in_env, &b->store, &hooks, 0};

    listing_of(&l, kind);
    size = 14 + l.n;
    put16(p + 2, size);
    put16(p + 4, 1);
    put16(p + 6, 3);
    put16(p + 8, 4);
    put16(p + 10, (uint16_t)lumi_vm_hash("handleMessage/viii"));
    put16(p + 12, 14);
    memcpy(p + 14, l.code, l.n);
    for (sum = size, i = 2; i < size; ++i)
        sum = (p[i] + 3 * sum) & 0xFFFF;
    put16(p, sum);
    memset(p + size, 0, 4);
    p[VM_ENABLED - LUMI_VM_OBJECT] = 1;
    b->heap = size;
}

/* The topology as the Nordic's 75 30 and the recompute leave it: this block record 0, alone
 * or beside the other at x. */
static void place(block *b, const block *other, uint32_t x)
{
    uint8_t *image = b->topology.image, *record = image + LUMI_TOPOLOGY_RECORD;
    uint32_t width = other != NULL ? 2 : 1;

    memset(record, 0, 2 * LUMI_TOPOLOGY_RECORD_SIZE);
    put32(record + LUMI_TOPOLOGY_UID, b->uid);
    record[LUMI_TOPOLOGY_INDEX] = b->in.device;
    image[LUMI_TOPOLOGY_COUNT] = (uint8_t)width;
    put32(image + LUMI_TOPOLOGY_WIDTH, width);
    put32(image + LUMI_TOPOLOGY_HEIGHT, 1);
    put32(image + LUMI_TOPOLOGY_X, x);
    put32(image + LUMI_TOPOLOGY_BLOCKS, width);
    put32(image + LUMI_TOPOLOGY_BLOCK_IDS, b->uid);
    if (other != NULL) {
        record += LUMI_TOPOLOGY_RECORD_SIZE;
        put32(record + LUMI_TOPOLOGY_UID, other->uid);
        record[LUMI_TOPOLOGY_INDEX] = other->in.device;
        put32(image + LUMI_TOPOLOGY_BLOCK_IDS, x == 0 ? b->uid : other->uid);
        put32(image + LUMI_TOPOLOGY_BLOCK_IDS + 4, x == 0 ? other->uid : b->uid);
    }
}

static void join(block *l, block *r)
{
    place(l, r, 0);
    place(r, l, 1);
}

static int32_t value(block *b, uint32_t id)
{
    return lumi_config_table_value(&b->config.table, id);
}

static int32_t blocks(const block *b)
{
    return b->topology.image[LUMI_TOPOLOGY_BLOCKS];
}

/* The cluster set of an item as stock's broadcast builds it. */
static uint16_t cluster_set(uint8_t *m, uint8_t device, uint32_t id, int32_t v)
{
    lumi_packet packet;
    uint16_t length;

    lumi_packet_begin(&packet, device);
    assert(lumi_packet_room(&packet, 51));
    lumi_packet_bits(&packet, 0x10, 7);
    lumi_packet_bits(&packet, 8, 4);
    lumi_packet_bits(&packet, id, 8);
    lumi_packet_bits(&packet, (uint32_t)v, 32);
    lumi_packet_finish(&packet);
    length = lumi_packet_length(&packet);
    memcpy(m, packet.data, length);
    return length;
}

/* One repaint: the program's handler run to its end. */
static void repaint(block *b, block *other)
{
    uint8_t m[64], count = b->vm.image[b->heap];
    int32_t before = value(b, 8);
    unsigned int i;

    assert(lumi_vm_queue(&b->vm, 0, 0, 0, 0) == LUMI_KEYS_OK);
    for (i = 0; b->vm.image[b->heap] == count; ++i) {
        assert(i < 100);
        timer_reads = 0;
        assert(lumi_vm_task(&b->vm, &b->env) == LUMI_KEYS_OK);
    }
    assert(b->vm.image[VM_C - LUMI_VM_OBJECT + CTX_ERROR] == 0);
    if (b->stock && LUMI_FIX_JOIN_OCTAVE && value(b, 8) != before && blocks(b) > 1 &&
        lumi_config_table_active(&b->config.table, 8))
        assert(lumi_queue_push_sysex(&b->nordic, m, cluster_set(m, other->in.device, 8, value(b, 8))));
}

/* Bits of a packet's payload, low first, 7 a byte. */
static uint32_t bits(const uint8_t *m, uint32_t at, uint32_t n)
{
    uint32_t v = 0, i;

    for (i = 0; i < n; ++i, ++at)
        v |= (uint32_t)(m[6 + at / 7] >> at % 7 & 1) << i;
    return v;
}

/* The next message of the block's queue to the Nordic; 0 when it is empty. */
static uint16_t next(block *b, uint8_t *m, uint16_t room)
{
    uint8_t event[4];
    uint16_t n = 0;
    unsigned int k, take;

    while (lumi_queue_used(&b->nordic) >= 4) {
        lumi_queue_read(&b->nordic, event, 4);
        take = event[0] == 5 ? 1 : event[0] == 6 ? 2 : 3;
        for (k = 0; k < take; ++k) {
            assert(n < room);
            m[n++] = event[1 + k];
        }
        if (event[0] != 4)
            return n;
    }
    assert(n == 0);
    return 0;
}

/* The Nordics' part: what the block queued, each packet for the other block handed to its
 * decoder, each for the host counted. */
static void carry(block *from, block *to)
{
    uint8_t m[160], model[64];
    uint16_t n;

    while ((n = next(from, m, sizeof m)) != 0) {
        if (n < 8 || m[0] != 0xF0 || m[1] != 0x00 || m[2] != 0x21 || m[3] != 0x10 || m[4] != 0x77)
            continue;
        if (m[5] & 0x40) {
            if (bits(m, 32, 7) == 0x18 && bits(m, 39, 4) == 0 && bits(m, 43, 8) == 8)
                ++from->to_host;
            continue;
        }
        assert(m[5] == to->in.device);
        if (bits(m, 0, 7) == 0x10 && bits(m, 7, 4) == 8 && bits(m, 11, 8) == 8) {
            int32_t v = (int32_t)bits(m, 19, 32), before = value(to, 8);

            /* A fixed block sends none. */
            assert(from->stock || !LUMI_FIX_JOIN_OCTAVE);
            assert(n == cluster_set(model, to->in.device, 8, v) && memcmp(m, model, n) == 0);
            ++from->to_block;
            if (lose) {
                lose = 0;
                continue;
            }
            if (to->stock && LUMI_FIX_JOIN_OCTAVE) {
                if (v != before && blocks(to) > 1)
                    lumi_config_table_set(&to->config.table, 8, v);
            } else {
                assert(lumi_vm_packet(&to->vm, &to->env, m, n, n) == LUMI_KEYS_OK);
            }
            if (value(to, 8) != before)
                ++to->stored;
            else if (v != before)
                ++to->ignored;
            continue;
        }
        assert(lumi_vm_packet(&to->vm, &to->env, m, n, n) == LUMI_KEYS_OK);
    }
}

static int right_octaves(block *l, block *r)
{
    return value(l, 8) == 0 && value(r, 8) == 2;
}

/* One repaint of each block with the packets carried after each; the steps of the four at
 * which a block held the other's octave. */
static unsigned int round_of(block *l, block *r)
{
    unsigned int wrong = 0;

    repaint(l, r);
    wrong += !right_octaves(l, r);
    carry(l, r);
    wrong += !right_octaves(l, r);
    repaint(r, l);
    wrong += !right_octaves(l, r);
    carry(r, l);
    wrong += !right_octaves(l, r);
    return wrong;
}

/* Both alone and settled, as before a join. */
static void start_pair(int kind_l, int stock_l, int kind_r, int stock_r)
{
    start(&left, 0x11111111u, 1, kind_l, stock_l);
    start(&right, 0x22222222u, 2, kind_r, stock_r);
    place(&left, NULL, 0);
    place(&right, NULL, 0);
    repaint(&left, &right);
    repaint(&right, &left);
    carry(&left, &right);
    carry(&right, &left);
    assert(value(&left, 8) == 0 && value(&right, 8) == 0);
    assert(left.to_block == 0 && right.to_block == 0);
}

/* A packet of type 0x10 as a host or a block sends it. */
static void config_packet(block *to, uint32_t command, uint32_t id, int32_t v)
{
    lumi_packet packet;

    lumi_packet_begin(&packet, to->in.device);
    lumi_packet_bits(&packet, 0x10, 7);
    lumi_packet_bits(&packet, command, 4);
    lumi_packet_bits(&packet, id, 8);
    lumi_packet_bits(&packet, (uint32_t)v, 32);
    if (command == 4) {
        lumi_packet_bits(&packet, (uint32_t)-12, 32);
        lumi_packet_bits(&packet, 12, 32);
    }
    lumi_packet_finish(&packet);
    assert(lumi_vm_packet(&to->vm, &to->env, packet.data, lumi_packet_length(&packet),
                          lumi_packet_length(&packet)) == LUMI_KEYS_OK);
}

/* A host takes the API: config changes are notified from here on. */
static void host(block *b)
{
    lumi_packet packet;

    lumi_packet_begin(&packet, b->in.device);
    lumi_packet_bits(&packet, 1, 7);
    lumi_packet_bits(&packet, 0, 9);
    lumi_packet_finish(&packet);
    assert(lumi_vm_packet(&b->vm, &b->env, packet.data, lumi_packet_length(&packet),
                          lumi_packet_length(&packet)) == LUMI_KEYS_OK);
    assert(b->vm.api != 0);
}

/* What a block queued, by kind: cluster sets of the id to the other block, notifications of
 * the id to the host. */
static void drain(block *b, uint32_t id, unsigned int *to_block, unsigned int *to_host, int32_t *last)
{
    uint8_t m[160];
    uint16_t n;

    *to_block = *to_host = 0;
    while ((n = next(b, m, sizeof m)) != 0) {
        if (n < 8 || m[4] != 0x77)
            continue;
        if ((m[5] & 0x40) && bits(m, 32, 7) == 0x18 && bits(m, 39, 4) == 0 && bits(m, 43, 8) == id) {
            ++*to_host;
            *last = (int32_t)bits(m, 51, 32);
        } else if (!(m[5] & 0x40) && bits(m, 0, 7) == 0x10 && bits(m, 7, 4) == 8 && bits(m, 11, 8) == id) {
            ++*to_block;
            *last = (int32_t)bits(m, 19, 32);
        }
    }
}

/* 1. Two fixed blocks with the owner's program: the right octaves at the first repaint after
 * the join, either way round, and nothing about item 8 between the blocks. A single block is
 * as it was. */
static void test_pair_settles(void)
{
    unsigned int i;

    start_pair(OWNER, 0, OWNER, 0);
    /* Alone, a host's wrong value is put right by the program, and nothing leaves for a block. */
    config_packet(&left, 0, 8, 2);
    assert(value(&left, 8) == 2);
    repaint(&left, &right);
    carry(&left, &right);
    assert(value(&left, 8) == 0 && left.to_block == 0);

    join(&left, &right);
    (void)round_of(&left, &right);
    assert(right_octaves(&left, &right));
    for (i = 0; i < 200; ++i)
        assert(round_of(&left, &right) == 0);
    assert(left.to_block == 0 && right.to_block == 0 && left.stored == 0 && right.stored == 0);

    /* The other way round: the blocks keep their names, right is now at x = 0. */
    join(&right, &left);
    (void)round_of(&right, &left);
    assert(right_octaves(&right, &left));
    for (i = 0; i < 200; ++i)
        assert(round_of(&right, &left) == 0);
    assert(left.to_block == 0 && right.to_block == 0);

    place(&left, NULL, 0);
    place(&right, NULL, 0);
    repaint(&left, &right);
    repaint(&right, &left);
    assert(value(&left, 8) == 0 && value(&right, 8) == 0);
    assert(left.flash_writes == 0 && right.flash_writes == 0);
}

/* 2. A fixed block beside one that keeps the replica, in both positions and with either
 * program on each: the right octaves at the first repaint, neither block ever holding the
 * other's, and whatever the replica sends ignored. */
static void test_mixed_pair(void)
{
    unsigned int fixed_right, kind_fixed, kind_stock, i;

    for (fixed_right = 0; fixed_right < 2; ++fixed_right)
        for (kind_fixed = OWNER; kind_fixed <= BUILTIN; ++kind_fixed)
            for (kind_stock = OWNER; kind_stock <= BUILTIN; ++kind_stock) {
                block *fixed = fixed_right ? &right : &left, *replica = fixed_right ? &left : &right;

                if (fixed_right)
                    start_pair((int)kind_stock, 1, (int)kind_fixed, 0);
                else
                    start_pair((int)kind_fixed, 0, (int)kind_stock, 1);
                join(&left, &right);
                /* Until its repaint the right block has the octave it had alone, as in stock. */
                (void)round_of(&left, &right);
                assert(right_octaves(&left, &right));
                assert(value(&left, 8) == 0);
                for (i = 0; i < 200; ++i)
                    assert(round_of(&left, &right) == 0);
                assert(fixed->to_block == 0 && fixed->stored == 0 && replica->stored == 0);
                /* The replica on the right with the owner's program sends its +2 once. */
                assert(replica->to_block == (!fixed_right && kind_stock == OWNER ? 1u : 0u));
                assert(fixed->ignored == replica->to_block);

                place(&left, NULL, 0);
                place(&right, NULL, 0);
                repaint(&left, &right);
                repaint(&right, &left);
                carry(&left, &right);
                carry(&right, &left);
                assert(value(&left, 8) == 0 && value(&right, 8) == 0);
            }
}

/* 3. The receiver: another block's item 8 is ignored whole (no store, no event's effect, no
 * notification); another item from another block is stored and notified as before. */
static void test_received(void)
{
    unsigned int to_block, to_host;
    int32_t last = 99;

    start_pair(OWNER, 0, OWNER, 0);
    join(&left, &right);
    (void)round_of(&left, &right);
    host(&left);
    drain(&left, 8, &to_block, &to_host, &last);

    config_packet(&left, 8, 8, 2);
    assert(value(&left, 8) == 0);
    drain(&left, 8, &to_block, &to_host, &last);
    assert(to_block == 0 && to_host == 0);
    /* Nothing for the program to put right, so nothing sent at the repaint. */
    repaint(&left, &right);
    drain(&left, 8, &to_block, &to_host, &last);
    assert(to_block == 0 && to_host == 0 && value(&left, 8) == 0);

    assert(value(&left, 4) == 0 && lumi_config_table_active(&left.config.table, 4) == 0);
    lumi_config_table_flags(&left.config.table, 4, 1, 1);
    config_packet(&left, 8, 4, 3);
    assert(value(&left, 4) == 3);
    drain(&left, 4, &to_block, &to_host, &last);
    assert(to_block == 0 && to_host == 1 && last == 3);
}

/* 4. The sender, and a host: a host's set of item 8 is stored and notified as before and
 * stays on its block; another item goes to the other block as before. The whole-entry
 * command stores item 8 as before. */
static void test_host_set(void)
{
    unsigned int to_block, to_host;
    int32_t last = 99;

    start_pair(OWNER, 0, OWNER, 0);
    join(&left, &right);
    (void)round_of(&left, &right);
    host(&left);
    drain(&left, 8, &to_block, &to_host, &last);

    config_packet(&left, 0, 8, 1);
    assert(value(&left, 8) == 1);
    drain(&left, 8, &to_block, &to_host, &last);
    assert(to_host == 1 && last == 1);
    assert(to_block == 0);
    /* The owner's program puts its own back at the next repaint, as in stock; that stays here too. */
    repaint(&left, &right);
    assert(value(&left, 8) == 0);
    drain(&left, 8, &to_block, &to_host, &last);
    assert(to_host == 1 && last == 0 && to_block == 0);
    assert(value(&right, 8) == 2);

    lumi_config_table_flags(&left.config.table, 4, 1, 1);
    config_packet(&left, 0, 4, -2);
    assert(value(&left, 4) == -2);
    drain(&left, 4, &to_block, &to_host, &last);
    assert(to_block == 1 && to_host == 1 && last == -2);

    config_packet(&left, 4, 8, 3);
    assert(value(&left, 8) == 3);
}

/* Stock, with the fix off: the ping-pong of H1 in the native code. */
static void show_stock(void)
{
    unsigned int i, wrong = 0, to_block, to_host;
    uint32_t sent;
    int32_t last;

    assert(!LUMI_FIX_JOIN_OCTAVE);

    /* The owner's program on both: one cluster set each way per round, for as long as every
     * packet arrives; a block holds the other's octave from the packet's arrival to its own next
     * repaint, which is half the steps here. */
    start_pair(OWNER, 0, OWNER, 0);
    join(&left, &right);
    for (i = 0; i < 1000; ++i)
        wrong += round_of(&left, &right);
    printf("stock, owner's program on both: 1000 rounds, %u + %u cluster sets of item 8 sent, "
           "%u + %u stored, a wrong octave at %u of 4000 steps, %u flash writes\n",
           (unsigned)left.to_block, (unsigned)right.to_block, (unsigned)left.stored,
           (unsigned)right.stored, wrong, (unsigned)(left.flash_writes + right.flash_writes));
    assert(left.to_block == 999 && right.to_block == 1000 && left.stored == 1000 && right.stored == 999);
    assert(wrong == 2001 && left.flash_writes + right.flash_writes == 0);
    /* One packet lost ends it, with both right. */
    lose = 1;
    (void)round_of(&left, &right);
    sent = left.to_block + right.to_block;
    for (i = 0; i < 200; ++i)
        assert(round_of(&left, &right) == 0);
    assert(left.to_block + right.to_block == sent);
    puts("stock: one lost packet ends it, both octaves right, nothing more sent");

    /* With a host's API on: what a block sends the host per round. */
    start_pair(OWNER, 0, OWNER, 0);
    join(&left, &right);
    host(&left);
    for (i = 0; i < 100; ++i)
        (void)round_of(&left, &right);
    printf("stock, a host on the left block: %u notifications of item 8 in 100 rounds\n",
           (unsigned)left.to_host);
    assert(left.to_host == 198); /* one on each arrival, one on each correction */

    /* Two exchanges at once (each block given the other's octave before either repaints):
     * a lost packet ends one of them, the other goes on. */
    start_pair(OWNER, 0, OWNER, 0);
    join(&left, &right);
    lumi_config_table_set(&left.config.table, 8, 2);
    repaint(&left, &right);
    repaint(&right, &left);
    for (i = 0; i < 100; ++i) {
        carry(&left, &right);
        carry(&right, &left);
        repaint(&left, &right);
        repaint(&right, &left);
    }
    assert(left.to_block == 100 && right.to_block == 100);
    lose = 1;
    for (i = 0; i < 100; ++i) {
        carry(&left, &right);
        carry(&right, &left);
        repaint(&left, &right);
        repaint(&right, &left);
    }
    /* Two packets a pass before the loss, one a pass after it. */
    assert(left.to_block + right.to_block == 200 + 101);
    lose = 1;
    for (i = 0; i < 100; ++i) {
        carry(&left, &right);
        carry(&right, &left);
        repaint(&left, &right);
        repaint(&right, &left);
    }
    assert(left.to_block + right.to_block == 200 + 101 + 1 && right_octaves(&left, &right));
    puts("stock: two exchanges at once, a lost packet ends one of the two, a second the other");

    /* The owner's program on the right, the built-in on the left: the left takes +2 once and
     * keeps it, also after the blocks part. */
    start_pair(BUILTIN, 0, OWNER, 0);
    join(&left, &right);
    for (i = 0; i < 200; ++i)
        (void)round_of(&left, &right);
    assert(value(&left, 8) == 2 && value(&right, 8) == 2 && right.to_block == 1 && left.to_block == 0);
    place(&left, NULL, 0);
    place(&right, NULL, 0);
    repaint(&left, &right);
    repaint(&right, &left);
    assert(value(&left, 8) == 2 && value(&right, 8) == 0);
    puts("stock: built-in left of the owner's program keeps +2, also alone again");

    /* A host's set of item 8 on one block reaches the other, which starts the exchange. */
    start_pair(OWNER, 0, OWNER, 0);
    join(&left, &right);
    lose = 1;
    (void)round_of(&left, &right);
    assert(right_octaves(&left, &right));
    config_packet(&left, 0, 8, 1);
    drain(&left, 8, &to_block, &to_host, &last);
    assert(to_block == 1 && last == 1);
    puts("stock: a host's set of item 8 is sent on to the other block");
}

int main(int argc, char **argv)
{
    int only = argc > 1 ? atoi(argv[1]) : 0;

    if (argc > 1 && strcmp(argv[1], "stock") == 0) {
        show_stock();
        return 0;
    }
    if (only == 0 || only == 1)
        test_pair_settles();
    if (only == 0 || only == 2)
        test_mixed_pair();
    if (only == 0 || only == 3)
        test_received();
    if (only == 0 || only == 4)
        test_host_set();
    puts("fix_j1: LUMI_FIX_JOIN_OCTAVE, a pair, a mixed pair, the receiver, the sender and a host pass");
    return 0;
}
