#include "lumi_config.h"
#include "lumi_packet.h"
#include "lumi_store.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t usb_storage[512], nordic_storage[512];
static lumi_queue usb, nordic;
static lumi_chord chord;
static lumi_midi_out out;
static lumi_midi_out_config route;
static lumi_config config;
static lumi_config_env env;

static void setup(uint8_t usb_active)
{
    lumi_queue_init(&usb, usb_storage, sizeof usb_storage);
    lumi_queue_init(&nordic, nordic_storage, sizeof nordic_storage);
    lumi_chord_init(&chord);
    lumi_midi_out_init(&out, &usb, &nordic, &chord);
    lumi_midi_out_config_defaults(&route);
    route.usb_active = usb_active;
    lumi_config_init(&config);
    memset(&env, 0, sizeof env);
    env.out = &out;
    env.route = &route;
}

/* The SysEx bytes queued since the last call, from their USB-MIDI events. */
static uint32_t drain(lumi_queue *queue, uint8_t *data)
{
    static const uint8_t sizes[16] = {[4] = 3, [5] = 1, [6] = 2, [7] = 3};
    uint32_t length = 0;
    uint8_t event[4];

    while (lumi_queue_used(queue) >= 4) {
        lumi_queue_read(queue, event, 4);
        memcpy(data + length, event + 1, sizes[event[0] & 0x0F]);
        length += sizes[event[0] & 0x0F];
    }
    return length;
}

static void expect(lumi_queue *queue, const uint8_t *bytes, uint32_t length)
{
    uint8_t data[512];

    assert(drain(queue, data) == length);
    assert(memcmp(data, bytes, length) == 0);
}

/* What was queued since got was drained equals got. */
static void expect_same(lumi_queue *queue, uint8_t *got, uint32_t length)
{
    uint8_t want[512];

    assert(drain(queue, want) == length);
    assert(memcmp(got, want, length) == 0);
}

static void announced(uint8_t mode, uint8_t base, uint8_t count)
{
    const uint8_t want[] = {0xF0, 0x00, 0x21, 0x10, 0x78, 0x3D, 0x0D, mode, base, count, 0xF7};

    expect(&nordic, want, sizeof want);
}

static lumi_config_entry *entry_of(uint32_t id)
{
    int32_t index;

    assert(lumi_config_table_find(&config.table, id, &index));
    return &config.table.entries[index];
}

static void test_table(void)
{
    lumi_config_table *table = &config.table;
    unsigned int i, present = 0;
    int32_t index;

    setup(0);
    assert(table->memo_id == 0 && table->memo_index == 0);
    for (i = 0; i < 300; ++i) {
        int absent = i == 29 || (i >= 37 && i <= 39) || (i >= 42 && i <= 49) || (i >= 59 && i <= 63) ||
                     (i >= 96 && i <= 99) || i >= 128;

        assert(lumi_config_table_find(table, i, &index) == !absent);
        present += !absent;
    }
    assert(present == LUMI_CONFIG_ENTRIES);

    /* A hit becomes the memo; a miss leaves it; ids from 256 on match nothing. */
    assert(lumi_config_table_find(table, 40, &index) && index == 10);
    assert(table->memo_id == 40 && table->memo_index == 10);
    assert(!lumi_config_table_find(table, 29, &index) && table->memo_id == 40);
    assert(!lumi_config_table_find(table, 256 + 40, &index) && table->memo_id == 40);
    /* The memo is trusted. */
    table->memo_id = 3;
    table->memo_index = 5;
    assert(lumi_config_table_value(table, 3) == table->entries[5].value);
    lumi_config_table_reset(table);
    assert(table->memo_id == 0 && table->memo_index == 0);

    assert(lumi_config_table_value(table, 29) == 0 && lumi_config_table_max(table, 29) == 0);
    assert(lumi_config_table_value(table, 34) == -1002466 && lumi_config_table_max(table, 34) == 2147483647);
    assert(entry_of(127)->min == -2147483647 - 1 && entry_of(127)->value == -3623796);

    lumi_config_table_set(table, 3, 96);
    assert(lumi_config_table_value(table, 3) == 96);
    lumi_config_table_set(table, 3, 97);
    lumi_config_table_set(table, 3, -1);
    assert(lumi_config_table_value(table, 3) == 96);
    lumi_config_table_range(table, 3, 10, 5);
    assert(entry_of(3)->min == 5 && entry_of(3)->max == 10 && entry_of(3)->value == 10);
    lumi_config_table_range(table, 4, 3, 2);
    assert(entry_of(4)->min == 2 && entry_of(4)->max == 3 && entry_of(4)->value == 2);

    lumi_config_table_flags(table, 5, 7, 9);
    assert(entry_of(5)->active == 7 && entry_of(5)->save == 9 && lumi_config_table_active(table, 5) == 1);
    assert(lumi_config_table_active(table, 6) == 0 && lumi_config_table_active(table, 29) == 0);
    lumi_config_table_clear_flags(table);
    assert(table->memo_id == 6 && entry_of(5)->active == 0 && entry_of(5)->save == 0);
}

static void test_packet(void)
{
    /* Stock's notify packets. */
    static const uint8_t first[] = {0xF0, 0x00, 0x21, 0x10, 0x77, 0x40, 0x00, 0x00, 0x00, 0x00,
                                    0x00, 0x03, 0x06, 0x40, 0x01, 0x00, 0x00, 0x00, 0x64, 0xF7};
    static const uint8_t second[] = {0xF0, 0x00, 0x21, 0x10, 0x77, 0x45, 0x00, 0x00, 0x00, 0x00,
                                     0x00, 0x03, 0x56, 0x7D, 0x7F, 0x7F, 0x7F, 0x3F, 0x1E, 0xF7};
    static const uint8_t third[] = {0xF0, 0x00, 0x21, 0x10, 0x77, 0x7F, 0x00, 0x00, 0x00, 0x00,
                                    0x00, 0x03, 0x00, 0x60, 0x33, 0x45, 0x46, 0x04, 0x5B, 0xF7};
    lumi_packet packet;

    setup(1);
    assert(lumi_config_notify(&env, 0, 3, 48) == LUMI_KEYS_OK);
    expect(&usb, first, sizeof first);
    expect(&nordic, first, sizeof first);
    assert(lumi_config_notify(&env, 5, 107, -1) == LUMI_KEYS_OK);
    expect(&usb, second, sizeof second);
    expect(&nordic, second, sizeof second);
    assert(lumi_config_notify(&env, 0x7F, 0, 0x12345678) == LUMI_KEYS_OK);
    expect(&usb, third, sizeof third);
    expect(&nordic, third, sizeof third);
    route.usb_active = 0;
    assert(lumi_config_notify(&env, 0, 3, 48) == LUMI_KEYS_OK);
    expect(&nordic, first, sizeof first);
    assert(lumi_queue_used(&usb) == 0);

    /* A field starting a byte keeps its whole low byte there. */
    lumi_packet_begin(&packet, 0xFF);
    assert(packet.data[5] == 0x7F && packet.index == 6 && lumi_packet_length(&packet) == 6);
    lumi_packet_bits(&packet, 0xFF, 7);
    lumi_packet_bits(&packet, 0x1F3, 4);
    assert(packet.data[6] == 0xFF && packet.data[7] == 0xF3 && packet.bit == 4);
    assert(lumi_packet_length(&packet) == 8);
    lumi_packet_bits(&packet, 0, 0);
    assert(packet.index == 7 && packet.bit == 4);
    assert(lumi_packet_checksum(first + 6, 12) == 0x64);
}

static void test_announce(void)
{
    lumi_config_table *table = &config.table;

    setup(1);
    assert(lumi_config_announce(&config, &env) == LUMI_KEYS_OK);
    announced(2, 0, 1);
    assert(lumi_queue_used(&usb) == 0);
    assert(config.first == 0 && config.last == 0 && config.base == 0 && config.mpe == 0);

    lumi_config_table_set(table, 2, 0);
    lumi_config_table_set(table, 0, 3);
    lumi_config_table_set(table, 1, 10);
    lumi_config_announce(&config, &env);
    announced(0, 2, 8);
    assert(config.first == 2 && config.last == 9 && config.base == 2);

    lumi_config_table_set(table, 0, 10);
    lumi_config_table_set(table, 1, 3);
    lumi_config_announce(&config, &env);
    announced(0, 9, 250);
    assert(config.first == 9 && config.last == 2);

    lumi_config_table_range(table, 0, 0, 255);
    lumi_config_table_set(table, 0, 200);
    lumi_config_announce(&config, &env);
    announced(0, 199, 60);

    lumi_config_table_set(table, 2, 1);
    lumi_config_announce(&config, &env);
    announced(1, 0, 15);
    assert(config.first == 1 && config.last == 15 && config.base == 0 && config.mpe == 1);
    lumi_config_table_set(table, 40, 1);
    lumi_config_table_set(table, 9, 5);
    lumi_config_announce(&config, &env);
    announced(1, 15, 5);
    assert(config.first == 10 && config.last == 14 && config.base == 15);

    lumi_config_table_range(table, 2, 0, 4);
    lumi_config_table_set(table, 2, 3);
    lumi_config_announce(&config, &env);
    announced(3, 0, 15);
    assert(config.first == 10 && config.last == 14 && config.base == 0 && config.mpe == 0);

    lumi_config_table_set(table, 2, 2);
    lumi_config_table_set(table, 0, 7);
    lumi_config_announce(&config, &env);
    announced(2, 6, 1);
    assert(config.first == 6 && config.last == 6);
}

static void test_mode(void)
{
    static const struct {
        int32_t mode;
        uint8_t f0, f1, f9;
    } cases[] = {{0, 1, 1, 0}, {1, 0, 0, 1}, {2, 1, 0, 0}, {3, 0, 0, 0}, {4, 0, 0, 0}};
    lumi_config_table *table = &config.table;
    unsigned int i;

    setup(0);
    assert(lumi_config_mode(&config, 1, 1000) == LUMI_KEYS_OK);
    assert(config.sync == 0 && entry_of(0)->save == 0);

    lumi_config_table_flags(table, 2, 1, 0);
    lumi_config_table_range(table, 2, 0, 4);
    for (i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        lumi_config_table_set(table, 2, cases[i].mode);
        lumi_config_mode(&config, 0, 0);
        assert(entry_of(0)->active == cases[i].f0 && entry_of(0)->save == 1);
        assert(entry_of(1)->active == cases[i].f1 && entry_of(1)->save == 1);
        assert(entry_of(9)->active == cases[i].f9 && entry_of(9)->save == 1);
        assert(entry_of(40)->active == cases[i].f9 && entry_of(40)->save == 1);
        assert(entry_of(41)->save == 0 && config.sync == 0);
    }

    config.sync_index = 9;
    lumi_config_mode(&config, 1, 0xFFFFFFF0u);
    assert(config.sync == 1 && config.sync_index == 0 && config.sync_due == 0x54);

    lumi_config_table_range(table, 0, 1, 15);
    lumi_config_table_range(table, 1, 2, 3);
    lumi_config_table_range(table, 2, 0, 1);
    assert(lumi_config_table_value(table, 2) == 1);
    lumi_config_mode(&config, 0, 0);
    assert(entry_of(0)->min == 1 && entry_of(0)->max == 16);
    assert(entry_of(1)->min == 1 && entry_of(1)->max == 16);
    assert(entry_of(2)->min == 0 && entry_of(2)->max == 2 && entry_of(2)->value == 1);
    assert(entry_of(9)->active == 1);

    lumi_config_table_flags(table, 2, 0, 0);
    lumi_config_table_range(table, 0, 1, 15);
    lumi_config_mode(&config, 0, 0);
    assert(entry_of(0)->max == 15);
}

static void test_set(void)
{
    static const uint8_t mode_two_base_four[] = {0xF0, 0x00, 0x21, 0x10, 0x78, 0x3D, 0x0D, 0x02, 0x04, 0x01, 0xF7};
    static const uint8_t mode_two_base_nine[] = {0xF0, 0x00, 0x21, 0x10, 0x78, 0x3D, 0x0D, 0x02, 0x09, 0x01, 0xF7};
    lumi_config_table *table = &config.table;
    uint8_t got[512];
    uint32_t length;

    setup(0);
    env.host = 1;
    env.device = 5;
    assert(lumi_config_set(&config, &env, 3, 48) == LUMI_KEYS_OK);
    lumi_config_set(&config, &env, 3, 60);
    assert(lumi_config_table_value(table, 3) == 60 && lumi_queue_used(&nordic) == 0);

    /* Active: the value now held, also after a refused one. */
    lumi_config_table_flags(table, 3, 1, 0);
    lumi_config_set(&config, &env, 3, 61);
    length = drain(&nordic, got);
    lumi_config_notify(&env, 5, 3, 61);
    expect_same(&nordic, got, length);
    lumi_config_set(&config, &env, 3, 200);
    length = drain(&nordic, got);
    lumi_config_notify(&env, 5, 3, 61);
    expect_same(&nordic, got, length);
    env.host = 0;
    lumi_config_set(&config, &env, 3, 62);
    assert(lumi_queue_used(&nordic) == 0);

    /* Ids 0 and 1: announced; crossed, the other follows. */
    env.host = 1;
    lumi_config_table_flags(table, 0, 1, 0);
    lumi_config_table_flags(table, 1, 1, 0);
    lumi_config_set(&config, &env, 0, 10);
    length = drain(&nordic, got);
    lumi_queue_push_sysex(&nordic, mode_two_base_nine, sizeof mode_two_base_nine);
    lumi_config_notify(&env, 5, 0, 10);
    expect_same(&nordic, got, length);
    lumi_config_set(&config, &env, 1, 5);
    assert(lumi_config_table_value(table, 0) == 5 && lumi_config_table_value(table, 1) == 5);
    length = drain(&nordic, got);
    lumi_config_notify(&env, 5, 0, 5);
    lumi_queue_push_sysex(&nordic, mode_two_base_four, sizeof mode_two_base_four);
    lumi_config_notify(&env, 5, 1, 5);
    expect_same(&nordic, got, length);

    /* Id 2: config 32 to 1 for mode 1; mode change only with id 2 active. */
    setup(0);
    lumi_config_set(&config, &env, 2, 1);
    announced(1, 0, 15);
    assert(table->memo_id == 2);
    assert(lumi_config_table_value(table, 32) == 1 && entry_of(0)->save == 0);
    lumi_config_table_set(table, 32, 0);
    lumi_config_table_flags(table, 2, 1, 0);
    lumi_config_set(&config, &env, 2, 0);
    announced(0, 0, 16);
    assert(lumi_config_table_value(table, 32) == 0 && entry_of(1)->active == 1 && config.sync == 1);

    lumi_config_set(&config, &env, 9, 4);
    announced(0, 0, 16);
    lumi_config_set(&config, &env, 40, 1);
    announced(0, 0, 16);
    lumi_config_set(&config, &env, 41, 3);
    lumi_config_set(&config, &env, 300, 5);
    assert(lumi_queue_used(&nordic) == 0 && table->memo_id == 41);

    assert(lumi_config_set(NULL, &env, 3, 1) == LUMI_KEYS_INVALID);
    env.out = NULL;
    assert(lumi_config_set(&config, &env, 3, 1) == LUMI_KEYS_INVALID);
    assert(lumi_config_table_value(table, 3) == 48);
}

static void test_set_range(void)
{
    lumi_config_table *table = &config.table;

    setup(0);
    env.host = 1;
    env.tick = 500;
    assert(lumi_config_set_range(&config, &env, 3, 0, 96) == LUMI_KEYS_OK);
    lumi_config_set_range(&config, &env, 3, 96, 0);
    assert(entry_of(3)->min == 0 && entry_of(3)->max == 96 && config.sync == 0);
    lumi_config_table_flags(table, 3, 1, 0);
    lumi_config_set_range(&config, &env, 3, 10, 20);
    assert(entry_of(3)->min == 10 && entry_of(3)->max == 20 && entry_of(3)->value == 20);
    assert(config.sync == 1 && config.sync_index == 0 && config.sync_due == 600);
    config.sync_index = 3;
    env.tick = 900;
    lumi_config_set_range(&config, &env, 3, 11, 20);
    assert(entry_of(3)->min == 11 && config.sync_index == 3 && config.sync_due == 600);
    config.sync = 0;
    env.host = 0;
    lumi_config_set_range(&config, &env, 3, 12, 20);
    assert(config.sync == 0);
    env.host = 1;
    lumi_config_set_range(&config, &env, 29, 0, 0);
    lumi_config_set_range(&config, &env, 29, 1, 2);
    assert(config.sync == 0 && lumi_queue_used(&nordic) == 0);
}

static void test_broadcast(void)
{
    static const uint8_t to_two[] = {0xF0, 0x00, 0x21, 0x10, 0x77, 0x02, 0x10, 0x38,
                                     0x00, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x7C, 0xF7};
    static const uint32_t record_ids[] = {111, 222, 444};
    static const uint8_t record_devices[] = {0, 2, 9};
    static uint32_t block_ids[LUMI_CONFIG_BLOCK_IDS];
    lumi_config_topology topology;
    uint8_t want[64];
    unsigned int i;

    for (i = 0; i < LUMI_CONFIG_BLOCK_IDS; ++i)
        block_ids[i] = 111;
    block_ids[1] = 222;
    block_ids[2] = 333;
    topology.blocks = 3;
    topology.block_ids = block_ids;
    topology.records = 3;
    topology.record_ids = record_ids;
    topology.record_devices = record_devices;
    setup(0);
    env.topology = &topology;

    assert(lumi_config_broadcast(&config, &env, 3) == LUMI_KEYS_OK);
    assert(lumi_queue_used(&nordic) == 0);
    lumi_config_table_flags(&config.table, 3, 1, 0);
    lumi_config_broadcast(&config, &env, 3);
    memcpy(want, to_two, sizeof to_two);
    memcpy(want + sizeof to_two, to_two, sizeof to_two);
    want[sizeof to_two + 5] = 0;
    expect(&nordic, want, 2 * sizeof to_two);

    /* The low byte of the block number picks the block id. */
    want[sizeof to_two + 5] = 2;
    block_ids[2] = 111;
    topology.blocks = 258;
    lumi_config_broadcast(&config, &env, 3);
    expect(&nordic, want, 2 * sizeof to_two);

    /* Without records, block ids 0 are this block's. */
    topology.records = 0;
    topology.blocks = 2;
    block_ids[0] = 0;
    lumi_config_broadcast(&config, &env, 3);
    want[5] = 0;
    expect(&nordic, want, sizeof to_two);

    topology.blocks = 1;
    lumi_config_broadcast(&config, &env, 3);
    topology.blocks = 3;
    lumi_config_table_flags(&config.table, 64, 1, 0);
    lumi_config_broadcast(&config, &env, 64);
    assert(lumi_queue_used(&nordic) == 0);
}

int main(void)
{
    test_table();
    test_packet();
    test_announce();
    test_mode();
    test_set();
    test_set_range();
    test_broadcast();
    puts("lumi_config: table, packets, announcement, mode change, setter chain, bounds and broadcast passed");
    return 0;
}
