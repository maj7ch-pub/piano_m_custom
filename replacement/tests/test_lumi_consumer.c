#include "lumi_consumer.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define ACK (0x2000400Cu - LUMI_VM_OBJECT)
#define INITIALISE (0x20004013u - LUMI_VM_OBJECT)

static lumi_consumer consumer;
static lumi_scan scan;
static lumi_topology topology;
static lumi_config config;
static lumi_vm vm;
static lumi_midi_in in;
static lumi_keys keys;
static lumi_sensor_pair sides[LUMI_SENSOR_KEYS];
static lumi_packet_large expected;
static uint8_t sent[LUMI_PACKET_LARGE_SIZE];
static uint16_t sent_length;
static int frames_seen, sends;
static uint32_t producer_after_first = LUMI_SCAN_RING; /* none */

static int on_frame(void *context, lumi_consumer *c)
{
    (void)context;
    assert(c == &consumer);
    if (frames_seen++ == 0 && producer_after_first < LUMI_SCAN_RING)
        scan.producer = producer_after_first;
    return LUMI_KEYS_OK;
}

static int on_send(void *context, const uint8_t *message, uint16_t length)
{
    (void)context;
    assert(length <= LUMI_PACKET_LARGE_SIZE);
    memcpy(sent, message, length);
    sent_length = length;
    ++sends;
    return LUMI_KEYS_OK;
}

static const lumi_consumer_hooks hooks = {NULL, on_frame, on_send};
static lumi_consumer_env env = {&scan, &topology, &config, &vm, &in, &keys, sides, &hooks, 0};

static void store16(uint8_t *at, uint16_t value)
{
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8);
}

static uint16_t load16(const uint8_t *at)
{
    return (uint16_t)(at[0] | at[1] << 8);
}

static void store32(uint8_t *at, uint32_t value)
{
    store16(at, (uint16_t)value);
    store16(at + 2, (uint16_t)(value >> 16));
}

static void set_brightness(int32_t percent)
{
    int32_t index;

    assert(lumi_config_table_find(&config.table, 0x24, &index));
    config.table.entries[index].value = percent;
}

/* Boot state: no acknowledgement, initialise/v due, no host program. */
static void reset(void)
{
    lumi_consumer_init(&consumer);
    lumi_scan_init(&scan);
    lumi_topology_init(&topology);
    lumi_config_init(&config);
    memset(&vm, 0, sizeof vm);
    store16(vm.image + ACK, 0xFFFF);
    vm.image[INITIALISE] = 1;
    memset(&in, 0, sizeof in);
    memset(&keys, 0, sizeof keys);
    memset(sides, 0, sizeof sides);
    set_brightness(100);
    frames_seen = sends = 0;
    producer_after_first = LUMI_SCAN_RING;
    env.tick = 0;
}

static int run(void)
{
    sends = 0;
    return lumi_consumer_task(&consumer, &env);
}

static void expect_begin(void)
{
    lumi_packet_large_begin_timed(&expected, 0, in.device);
}

static void expect_sent(void)
{
    lumi_packet_large_finish(&expected);
    assert(sends == 1 && sent_length == lumi_packet_large_length(&expected));
    assert(memcmp(sent, expected.data, sent_length) == 0);
}

static void test_arguments(void)
{
    reset();
    assert(consumer.brightness == 1.0f && consumer.ready == 0 && consumer.frames == 0);
    assert(lumi_consumer_task(NULL, &env) == LUMI_KEYS_INVALID);
    assert(lumi_consumer_task(&consumer, NULL) == LUMI_KEYS_INVALID);
    env.keys = NULL;
    assert(run() == LUMI_KEYS_INVALID);
    env.keys = &keys;
}

static void fill_slot(unsigned int slot, uint16_t base)
{
    unsigned int phase, i;

    for (phase = 0; phase < LUMI_SENSOR_PHASES; ++phase)
        for (i = 0; i < LUMI_SENSOR_SAMPLES; ++i)
            scan.ring[slot].sample[phase][i] = (uint16_t)(phase == 1 ? 0 : base + 7 * i + phase);
}

static void expect_decoded(unsigned int slot, const float reference[3])
{
    lumi_sensor_pair pairs[LUMI_SENSOR_KEYS];

    assert(lumi_sensor_decode(&scan.ring[slot], reference, pairs));
    assert(memcmp(consumer.decoded, pairs, sizeof pairs) == 0);
    assert(memcmp(consumer.pairs, pairs, sizeof pairs) == 0);
    assert(memcmp(sides, pairs, sizeof pairs) == 0);
}

static void test_ring(void)
{
    static const float zero[3] = {0.0f, 0.0f, 0.0f};
    float reference[3];
    unsigned int i;

    reset();
    /* Consumer 0, producer 1: nothing waiting. */
    assert(run() == LUMI_KEYS_OK);
    assert(frames_seen == 0 && consumer.frames == 1 && scan.consumer == 0 && sends == 0);

    /* Two frames; the startup is not done, so the references stay 0. */
    for (i = 0; i < LUMI_SCAN_RING; ++i)
        fill_slot(i, (uint16_t)(100 + 300 * i));
    scan.producer = 3;
    scan.startup = 47;
    assert(run() == LUMI_KEYS_OK);
    assert(frames_seen == 2 && scan.consumer == 2 && consumer.ready == 0 && consumer.frames == 2);
    expect_decoded(1, zero);

    /* The startup is done: references from its samples, once. */
    for (i = 0; i < LUMI_SENSOR_SAMPLES; ++i)
        scan.reference[i] = (uint16_t)(900 + 11 * i);
    assert(lumi_sensor_reference(scan.reference, reference));
    scan.startup = 48;
    scan.producer = 0;
    consumer.frames = 48;
    assert(run() == LUMI_KEYS_OK);
    assert(frames_seen == 3 && scan.consumer == 3 && consumer.ready == 1 && consumer.frames == 1);
    assert(memcmp(consumer.reference, reference, sizeof reference) == 0);
    expect_decoded(2, reference);
    scan.reference[0] = 4000;
    scan.producer = 1;
    assert(run() == LUMI_KEYS_OK);
    assert(scan.consumer == 0 && memcmp(consumer.reference, reference, sizeof reference) == 0);
    expect_decoded(3, reference);

    /* The producer moves back during the first iteration: the second finds
     * the consumer one behind it and runs the passes on the same frame. */
    scan.consumer = 0;
    scan.producer = 3;
    frames_seen = 0;
    producer_after_first = 2;
    assert(run() == LUMI_KEYS_OK);
    assert(frames_seen == 2 && scan.consumer == 1);
    expect_decoded(0, reference);

    /* A startup sample past 12 bits. */
    reset();
    scan.producer = 2;
    scan.startup = 48;
    scan.reference[5] = 4096;
    assert(run() == LUMI_KEYS_UNSUPPORTED && consumer.ready == 0);

    /* Indices from 4 on only change the backlog, until a decode from slot 4. */
    reset();
    for (i = 0; i < LUMI_SCAN_RING; ++i)
        fill_slot(i, (uint16_t)(100 + 300 * i));
    scan.producer = 4;
    assert(run() == LUMI_KEYS_OK);
    assert(frames_seen == 3 && scan.consumer == 3 && consumer.frames == 1);
    expect_decoded(2, zero);
    scan.consumer = 3;
    scan.producer = 5;
    frames_seen = 0;
    assert(run() == LUMI_KEYS_OK);
    assert(frames_seen == 1 && scan.consumer == 0 && consumer.frames == 2);
    expect_decoded(3, zero);
    scan.consumer = 4;
    frames_seen = 0;
    assert(run() == LUMI_KEYS_OK && frames_seen == 0 && consumer.frames == 3);
    scan.producer = 6;
    assert(run() == LUMI_KEYS_UNSUPPORTED);
    assert(frames_seen == 0 && scan.consumer == 4 && consumer.frames == 3);
    scan.consumer = 2;
    scan.producer = 1;
    assert(run() == LUMI_KEYS_OK && frames_seen == 2 && scan.consumer == 0);

    /* Stock's slot address wraps: index 2 + 2^27 decodes slot 2. */
    scan.consumer = 0x08000002u;
    scan.producer = 0x08000004u;
    frames_seen = 0;
    assert(run() == LUMI_KEYS_OK && frames_seen == 1 && scan.consumer == 3);
    expect_decoded(2, zero);
}

static void test_brightness(void)
{
    float level;

    reset();
    env.tick = 100000;
    assert(run() == LUMI_KEYS_OK);
    assert(consumer.brightness == 1.0f - 0.002f && in.activity == 0); /* a tenth */
    keys.key[5].state = 3;
    level = consumer.brightness + 0.002f;
    assert(run() == LUMI_KEYS_OK);
    assert(in.activity == 100000 && consumer.brightness == (1.0f < level ? 1.0f : level));
    keys.key[5].state = 1;
    vm.power = 1;
    env.tick = 140000;
    assert(run() == LUMI_KEYS_OK && in.activity == 140000);
    vm.power = 0;
    env.tick = 180000; /* 40 s on: half */
    consumer.brightness = 0.5005f;
    assert(run() == LUMI_KEYS_OK && consumer.brightness == 0.5f);
    /* 50 percent: full and half are both 1 or more. */
    set_brightness(50);
    consumer.brightness = 0.25f;
    assert(run() == LUMI_KEYS_OK && consumer.brightness == 0.25f + 0.002f);
}

static void test_ack_and_buttons(void)
{
    reset();
    vm.api = 1;
    in.device = 3;
    store16(vm.image + ACK, 0x2A5);
    store16(vm.image + ACK + 2, 1);
    store16(vm.image + ACK + 4, 950);
    assert(run() == LUMI_KEYS_OK);
    assert(load16(vm.image + ACK + 2) == 950 && load16(vm.image + ACK + 4) == 1050);
    expect_begin();
    lumi_packet_large_bits(&expected, 2, 7);
    lumi_packet_large_bits(&expected, 0x2A5, 10);
    expect_sent();
    assert(run() == LUMI_KEYS_OK && sends == 0 && load16(vm.image + ACK + 2) == 949);
    store16(vm.image + ACK + 2, 1);
    assert(run() == LUMI_KEYS_OK && sends == 1);
    assert(load16(vm.image + ACK + 2) == 1050 && load16(vm.image + ACK + 4) == 1050);

    consumer.button_changed[2] = consumer.button_down[2] = 1;
    consumer.button_changed[0] = 1;
    assert(run() == LUMI_KEYS_OK);
    assert(consumer.button_changed[0] == 0 && consumer.button_changed[2] == 0);
    expect_begin();
    lumi_packet_large_bits(&expected, 0x21, 7);
    lumi_packet_large_bits(&expected, 0, 5);
    lumi_packet_large_bits(&expected, 0, 12);
    lumi_packet_large_bits(&expected, 0x20, 7);
    lumi_packet_large_bits(&expected, 0, 5);
    lumi_packet_large_bits(&expected, 2, 12);
    expect_sent();

    /* Without a host program none of this runs. */
    vm.api = 0;
    consumer.button_changed[1] = 1;
    assert(run() == LUMI_KEYS_OK && sends == 0 && consumer.button_changed[1] == 1);
}

static void block(unsigned int i, const char *serial, uint32_t uid, uint8_t index, const char *name,
                  const char *version)
{
    uint8_t *record = lumi_topology_record(&topology, i);

    memcpy(record + LUMI_TOPOLOGY_SERIAL, serial, 16);
    store32(record + LUMI_TOPOLOGY_UID, uid);
    record[LUMI_TOPOLOGY_INDEX] = index;
    record[0x15] = 50;
    record[LUMI_TOPOLOGY_FLAGS] = 1;
    memset(record + LUMI_TOPOLOGY_NAME, 0, 21);
    memcpy(record + LUMI_TOPOLOGY_NAME, name, strlen(name));
    memset(record + LUMI_TOPOLOGY_VERSION, 0, 33);
    memcpy(record + LUMI_TOPOLOGY_VERSION, version, strlen(version));
}

static void expect_record(unsigned int i)
{
    const uint8_t *record = lumi_topology_record(&topology, i);
    unsigned int k;

    for (k = 0; k < 16; ++k)
        lumi_packet_large_bits(&expected, record[k], 7);
    lumi_packet_large_bits(&expected, record[LUMI_TOPOLOGY_INDEX] == 0x7E ? 0 : record[LUMI_TOPOLOGY_INDEX], 7);
    lumi_packet_large_bits(&expected, 15, 5); /* 50 of 100 as 0..31 */
    lumi_packet_large_bits(&expected, 1, 1);
}

static void expect_string(uint32_t type, uint8_t index, const char *text)
{
    uint32_t length = (uint32_t)strlen(text) + 1, k;

    lumi_packet_large_bits(&expected, type, 7);
    lumi_packet_large_bits(&expected, index, 7);
    lumi_packet_large_bits(&expected, length, 7);
    for (k = 0; k < length; ++k)
        lumi_packet_large_bits(&expected, (uint8_t)text[k], 7);
}

static void test_topology(void)
{
    uint8_t *image = topology.image, *link = image + LUMI_TOPOLOGY_LINKS;

    reset();
    vm.api = 1;
    block(0, "LKB0000000000001", 0x111, 0x7E, "Keys", "1.3.9");
    block(1, "LKB0000000000002", 0x222, 2, "", "1.0");
    image[LUMI_TOPOLOGY_COUNT] = 2;
    store32(link, 0x111);
    store32(link + 4, 0x222);
    link[8] = 3;
    link[9] = 4;
    store16(image + LUMI_TOPOLOGY_LINK_COUNT, 1);

    /* Nothing asked for. */
    env.tick = 5000;
    assert(run() == LUMI_KEYS_OK && sends == 0 && consumer.topology_sent == 0);

    /* The host's request: all of it in one report. */
    in.topology_due = 1;
    assert(run() == LUMI_KEYS_OK);
    assert(in.topology_due == 0 && consumer.topology_started == 5000 && consumer.topology_sent == 5000);
    assert(image[3] == 0 && image[4] == 0 && image[5] == 0 && image[6] == 0);
    expect_begin();
    lumi_packet_large_bits(&expected, 1, 7);
    lumi_packet_large_bits(&expected, 1, 8);
    lumi_packet_large_bits(&expected, 2, 7);
    lumi_packet_large_bits(&expected, 1, 8);
    expect_record(0);
    expect_record(1);
    lumi_packet_large_bits(&expected, 0x7E, 7);
    lumi_packet_large_bits(&expected, 3, 5);
    lumi_packet_large_bits(&expected, 2, 7);
    lumi_packet_large_bits(&expected, 4, 5);
    expect_string(6, 0x7E, "Keys");
    expect_string(6, 2, "");
    expect_string(7, 0x7E, "1.3.9");
    expect_string(7, 2, "1.0");
    expect_sent();

    /* Again within a second: not yet. */
    in.topology_due = 1;
    env.tick = 5999;
    assert(run() == LUMI_KEYS_OK && sends == 0 && in.topology_due == 1);

    /* A record left: every 32 ms from the start, with header type 4. */
    image[LUMI_TOPOLOGY_SENT_RECORDS] = 1;
    in.topology_due = 0;
    env.tick = 5000 + 0x1F;
    assert(run() == LUMI_KEYS_OK && sends == 0);
    env.tick = 5000 + 0x20;
    assert(run() == LUMI_KEYS_OK && sends == 1);
    assert(consumer.topology_started == 5000 && consumer.topology_sent == 5000 + 0x20);
    assert(image[3] == 0 && image[4] == 0 && image[5] == 0 && image[6] == 0);
    expect_begin();
    lumi_packet_large_bits(&expected, 4, 7);
    lumi_packet_large_bits(&expected, 1, 8);
    lumi_packet_large_bits(&expected, 1, 7);
    lumi_packet_large_bits(&expected, 1, 8);
    expect_record(1);
    assert(sent_length > lumi_packet_large_length(&expected));
    assert(memcmp(sent, expected.data, (size_t)expected.index) == 0);

    /* Records past the image. */
    image[LUMI_TOPOLOGY_SENT_RECORDS] = 125;
    image[LUMI_TOPOLOGY_COUNT] = 130;
    env.tick += 0x20;
    assert(run() == LUMI_KEYS_UNSUPPORTED);

    /* A link's search stops at its match; one without runs past the image. */
    image[LUMI_TOPOLOGY_SENT_RECORDS] = 130;
    image[LUMI_TOPOLOGY_SENT_LINKS] = 0;
    env.tick += 0x20;
    assert(run() == LUMI_KEYS_OK && sends == 1 && image[LUMI_TOPOLOGY_SENT_LINKS] == 1);
    image[LUMI_TOPOLOGY_SENT_LINKS] = 0;
    image[LUMI_TOPOLOGY_SENT_NAME] = image[LUMI_TOPOLOGY_SENT_VERSION] = 0;
    store32(link + 4, 0x333);
    env.tick += 0x20;
    assert(run() == LUMI_KEYS_UNSUPPORTED);
}

static void test_config(void)
{
    unsigned int i, items, active = 0;

    reset();
    vm.api = 1;
    vm.image[INITIALISE] = 0;
    config.sync = 1;
    env.tick = 0x6A;
    assert(run() == LUMI_KEYS_OK && sends == 0 && config.sync_due == 0);

    /* Nothing active: the start and the end. */
    env.tick = 0x6B;
    assert(run() == LUMI_KEYS_OK && config.sync == 0 && config.sync_index == 0 && config.sync_due == 0x6B);
    expect_begin();
    lumi_packet_large_bits(&expected, 0x18, 7);
    lumi_packet_large_bits(&expected, 9, 4);
    lumi_packet_large_bits(&expected, 0x18, 7);
    lumi_packet_large_bits(&expected, 7, 4);
    expect_sent();

    /* Seven entries: 5, then 2, then the end. */
    for (i = 10; i < 17; ++i)
        config.table.entries[i].active = 1;
    lumi_config_table_flags(&config.table, 2, 0, 0);
    for (i = 0; i < LUMI_CONFIG_ENTRIES; ++i)
        active += config.table.entries[i].active != 0;
    assert(active >= 6);
    config.sync = 1;
    env.tick = 0x6B * 2;
    assert(run() == LUMI_KEYS_OK && config.sync_index == 5 && sends == 1);
    expect_begin();
    lumi_packet_large_bits(&expected, 0x18, 7);
    lumi_packet_large_bits(&expected, 9, 4);
    for (i = 10, items = 0; i < 17 && items < 5; ++i) {
        lumi_config_entry *entry = &config.table.entries[i];

        if (!entry->active)
            continue;
        lumi_packet_large_bits(&expected, 0x18, 7);
        lumi_packet_large_bits(&expected, 4, 4);
        lumi_packet_large_bits(&expected, entry->id, 8);
        lumi_packet_large_bits(&expected, (uint32_t)entry->value, 32);
        lumi_packet_large_bits(&expected, (uint32_t)entry->min, 32);
        lumi_packet_large_bits(&expected, (uint32_t)entry->max, 32);
        ++items;
    }
    expect_sent();
    env.tick += 0x6B;
    assert(run() == LUMI_KEYS_OK && config.sync_index == (int32_t)active && config.sync == 1 && sends == 1);
    env.tick += 0x6B;
    assert(run() == LUMI_KEYS_OK && config.sync_index == 0 && config.sync == 0 && sends == 1);

    /* A topology report takes the place of the config part. */
    config.sync = 1;
    env.tick = 2000;
    block(0, "LKB0000000000001", 0x111, 1, "", "");
    topology.image[LUMI_TOPOLOGY_COUNT] = 1;
    in.topology_due = 1;
    assert(run() == LUMI_KEYS_OK && config.sync == 1 && config.sync_due != env.tick);
}

int main(void)
{
    test_arguments();
    test_ring();
    test_brightness();
    test_ack_and_buttons();
    test_topology();
    test_config();
    puts("lumi_consumer: ok");
    return 0;
}
