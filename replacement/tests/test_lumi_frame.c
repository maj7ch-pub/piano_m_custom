#include "lumi_frame.h"
#include "lumi_tasks.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* All modules are real; synthetic inputs, no program/image or hardware. */
static lumi_vm vm;
static lumi_keys keys;
static lumi_config config;
static lumi_chord chord;
static lumi_midi_out out;
static lumi_topology topology;
static lumi_midi_in in;
static lumi_store store;
static lumi_consumer consumer;
static lumi_queue usb, nordic;
static uint8_t usb_bytes[1024], nordic_bytes[1024], board = 11;
static lumi_midi_out_config route;
static const lumi_midi_in_bus bus = {0};
static const lumi_midi_in_env in_env = {.bus = &bus};

static uint32_t timer(void *context)
{
    (void)context;
    return 0;
}

static void refresh(void *context)
{
    (void)context;
}

static void stop(int status)
{
    (void)status;
    assert(!"unexpected frame refusal");
}

static const lumi_vm_hooks hooks = {NULL, timer, refresh};
static const lumi_vm_env env = {&out, &route, &chord, &config, &keys, consumer.pairs,
                                 &topology, &in, &in_env, &store, &hooks, 0};
static const lumi_frame_binding binding = {&vm, &env, &board, stop};

static void setup(unsigned int handler)
{
    lumi_keys_config k;
    const float references[3] = {0};

    lumi_config_init(&config);
    lumi_config_table_set(&config.table, 15, 1);
    lumi_config_table_set(&config.table, 16, 80);
    lumi_config_table_set(&config.table, 102, 0);
    lumi_config_table_set(&config.table, 103, 0);
    lumi_keys_config_defaults(&k);
    k.key_handler = (uint8_t)handler;
    assert(lumi_keys_init(&keys, &k, references) == LUMI_KEYS_OK);
    lumi_vm_init(&vm);
    vm.api = 1;
    lumi_topology_init(&topology);
    lumi_chord_init(&chord);
    lumi_queue_init(&usb, usb_bytes, sizeof usb_bytes);
    lumi_queue_init(&nordic, nordic_bytes, sizeof nordic_bytes);
    lumi_midi_out_init(&out, &usb, &nordic, &chord);
    lumi_midi_out_config_defaults(&route);
    lumi_consumer_init(&consumer);
    consumer.packet.index = 11;
    consumer.packet.bit = 4;
    consumer.frames = 47;
    consumer.pairs[0].side[0] = consumer.pairs[0].side[1] = 1800.0f;
}

static void test_real_note_route(void)
{
    unsigned int i;
    uint8_t bytes[32];

    setup(0);
    lumi_config_table_set(&config.table, 24, 3);
    lumi_config_table_set(&config.table, 22, 3);
    lumi_config_table_set(&config.table, 27, 3);
    for (i = 0; i < 6; ++i)
        assert(lumi_frame_keys((void *)&binding, &consumer) == LUMI_KEYS_OK);
    assert(keys.config.board_variant == 11 && keys.config.fixed_velocity_value == 80);
    assert(keys.sounding_count == 1 && keys.key[0].state == LUMI_KEYS_HELD);
    assert(consumer.send == 1 && consumer.frames == 0);
    assert(lumi_queue_used(&usb) == 0 && lumi_queue_used(&nordic) == 20);
    lumi_queue_read(&nordic, bytes, 20);
    assert(memcmp(bytes, "\x09\x90\x30\x50", 4) == 0);
    assert(bytes[4] == 0x0B && bytes[8] == 9 && bytes[12] == 0x0B && bytes[16] == 9);
    assert(out.last_slide[0] == 255 && chord.slide[0] == 64); /* generated CCs bypass filter */
}

static void test_real_vm_queue_and_unused_chord(void)
{
    unsigned int i;
    const unsigned int events = 0x20003804u - LUMI_VM_OBJECT;
    const unsigned int count = 0x20003750u + 0xB1 - LUMI_VM_OBJECT;

    setup(1);
    lumi_config_table_range(&config.table, 24, 0, 65536);
    lumi_config_table_set(&config.table, 24, 65536);
    for (i = 0; i < 6; ++i)
        assert(lumi_frame_keys((void *)&binding, &consumer) == LUMI_KEYS_OK);
    assert(lumi_queue_used(&nordic) == 0 && keys.sounding_count == 0);
    assert(vm.image[count] == 1 && vm.image[events + 12] == 9);
    assert(vm.image[events + 4] == 0 && vm.image[events + 8] == 80);
    assert(consumer.send == 1 && consumer.frames == 0);
}

static void test_send_and_validation(void)
{
    const uint8_t message[] = {0x90, 64, 80};
    lumi_frame_binding bad = binding;
    lumi_keys saved;
    unsigned int i;

    setup(0);
    assert(lumi_frame_send((void *)&binding, message, sizeof message) == LUMI_KEYS_OK);
    assert(memcmp(message, "\x90\x40\x50", 3) == 0);
    assert(lumi_queue_used(&nordic) == 4);
    assert(lumi_frame_send((void *)&binding, message, 257) == LUMI_KEYS_INVALID);
    saved = keys;
    for (i = 0; i < 3; ++i) {
        bad = binding;
        if (i == 0)
            bad.board_variant = NULL;
        else if (i == 1)
            bad.stop = NULL;
        else
            bad.env = NULL;
        assert(lumi_frame_keys(&bad, &consumer) == LUMI_KEYS_INVALID);
        assert(memcmp(&keys, &saved, sizeof keys) == 0);
    }
}

static void test_real_task_to_consumer_to_frame(void)
{
    static lumi_scan scan;
    lumi_service service = {0};
    const lumi_consumer_hooks consumer_hooks = {(void *)&binding, lumi_frame_keys, lumi_frame_send};
    const lumi_consumer_env consumer_env = {&scan, &topology, &config, &vm, &in, &keys,
                                           consumer.pairs, &consumer_hooks, 0xDEADBEEFu};
    const lumi_tasks_binding tasks = {.consumer = &consumer, .consumer_env = &consumer_env,
                                      .service = &service};
    uint8_t bytes[4];
    unsigned int slot, step;

    setup(0);
    vm.api = 0;
    lumi_consumer_init(&consumer);
    consumer.ready = 1; /* explicit synthetic zero references, not a capture */
    lumi_scan_init(&scan);
    for (slot = 0; slot < LUMI_SCAN_RING; ++slot) {
        memset(&scan.ring[slot], 0, sizeof scan.ring[slot]);
        scan.ring[slot].sample[0][0] = scan.ring[slot].sample[0][1] = 1800;
        scan.ring[slot].sample[2][0] = scan.ring[slot].sample[2][1] = 1000;
    }
    for (step = 0; step < 6; ++step) {
        /* One backlog frame each call, including the stock index wrap. */
        scan.producer = (scan.consumer + 2) & 3;
        service.tick = 100 + step;
        assert(lumi_tasks_run(&tasks, 2, 0) == LUMI_KEYS_OK);
    }
    assert(consumer_env.tick == 0xDEADBEEFu && consumer.frames == 6);
    assert(keys.key[0].state == LUMI_KEYS_HELD && keys.sounding_count == 1);
    assert(in.activity == 105 && scan.consumer == 2);
    assert(lumi_queue_used(&nordic) == 4);
    lumi_queue_read(&nordic, bytes, sizeof bytes);
    assert(memcmp(bytes, "\x09\x90\x30\x50", sizeof bytes) == 0);
}

int main(void)
{
    test_real_note_route();
    test_real_vm_queue_and_unused_chord();
    test_send_and_validation();
    test_real_task_to_consumer_to_frame();
    puts("lumi_frame: real task/consumer/frame, chord/filter/router/VM queue, live settings and validation pass");
    return 0;
}
