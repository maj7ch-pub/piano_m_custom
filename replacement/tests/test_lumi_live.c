/* Real typed modules, synthetic register model and disabled program. No stock
 * image, device access, interrupt delivery, program execution or timing claim.
 * LED driver selection and store buses remain explicit test seams. */
#include "lumi_live.h"
#include "lumi_tasks.h"

#include <stddef.h>

#if defined(LUMI_LIVE_ARM_FIXTURE)
volatile unsigned int fixture_failures;
volatile unsigned int fixture_stop_calls, fixture_stop_status, fixture_continued;
static unsigned int refusal_probe;
#define assert(x) do { if (!(x)) ++fixture_failures; } while (0)
#else
#include <assert.h>
#include <stdio.h>
#endif

static lumi_service service;
static lumi_vm vm;
static lumi_keys keys;
static lumi_config config;
static lumi_chord chord;
static lumi_topology topology;
static lumi_midi_in in;
static lumi_midi_out out;
static lumi_clock clock_state;
static lumi_store store;
static lumi_usb usb;
static lumi_consumer consumer;
static lumi_buttons buttons;
static lumi_lighting lighting;
static lumi_leds leds;
static lumi_queue nordic_in, nordic_out;
static uint8_t input_bytes[1024], output_bytes[1024], enabled = 1, board = 11;
static lumi_midi_out_config route;
static lumi_midi_in_env in_env;
static lumi_vm_env vm_env;
static lumi_live_binding binding;
static lumi_usb_env usb_env;
static lumi_event_queue events;
static unsigned int reads, writes, timer_resets;
static unsigned int usb_gate_reads, first_gate_only;
static uint8_t flash[LUMI_STORE_SIZE];
static uint32_t flash_cr, flash_key;
static unsigned int flash_writes, dma_completions, i2c_busy;
static lumi_leds_env leds_env;

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t value)
{
    unsigned int i;

    for (i = 0; i < 4; ++i)
        p[i] = (uint8_t)(value >> (8 * i));
}

/* Explicit logical-store/register model. Flash may only clear bits while
 * unlocked with PG set. This fixture does not reach a physical sector erase;
 * the full store family separately covers erasure and compaction. */
static uint32_t flash_read(void *context, uint32_t address, unsigned int size)
{
    uint32_t value = 0, i, offset = address - LUMI_STORE_BASE;

    (void)context;
    assert(size == 1 || size == 4);
    if (address == 0x40023C10u)
        return flash_cr;
    if (address == 0x40023C0Cu)
        return 0;
    assert(offset <= sizeof flash - size);
    if (offset > sizeof flash - size)
        return 0;
    for (i = 0; i < size; ++i)
        value |= (uint32_t)flash[offset + i] << (8 * i);
    return value;
}

static void flash_write(void *context, uint32_t address, uint32_t value)
{
    uint32_t offset = address - LUMI_STORE_BASE, i;

    (void)context;
    /* Every store write, including unlock, must follow the real LED drain.
     * No reply may already have been queued by the parser. */
    assert(leds.block[LUMI_LEDS_LATCHED] == 1 && dma_completions == 4);
    assert(in.saving == 1 && lumi_queue_used(&nordic_out) == 0);
    if (address == 0x40023C04u) {
        if (value == 0xCDEF89ABu && flash_key == 1)
            flash_cr &= ~0x80000000u;
        flash_key = value == 0x45670123u;
    } else if (address == 0x40023C10u) {
        assert(!(flash_cr & 0x80000000u) && !(value & 0x10000u));
        flash_cr = value;
    } else {
        assert(offset <= sizeof flash - 4 && !(address & 3));
        assert((flash_cr & 0x80000001u) == 1);
        if (offset > sizeof flash - 4)
            return;
        for (i = 0; i < 4; ++i)
            flash[offset + i] &= (uint8_t)(value >> (8 * i));
        ++flash_writes;
    }
}

static uint32_t led_read(void *context, uint32_t address)
{
    (void)context;
    switch (address) {
    case LUMI_LEDS_I2C1: return i2c_busy ? 0x101 : 1;
    case LUMI_LEDS_I2C1 + 0x14: return 0x83; /* SB, ADDR, TXE */
    case LUMI_LEDS_I2C1 + 0x18: return i2c_busy ? 2 : 0;
    case LUMI_LEDS_DMA1 + 0xC0: return LUMI_LEDS_I2C1 + 0x10;
    case LUMI_LEDS_DMA1 + 4: return 0x08000000u; /* stream 7 completed */
    default: return 0;
    }
}

static void led_write(void *context, uint32_t address, uint32_t value)
{
    unsigned int i;

    (void)context;
    if (address == LUMI_LEDS_I2C1) {
        if (value & 0x200)
            i2c_busy = 0;
        else if (value & 0x100)
            i2c_busy = 1;
    } else if (address == LUMI_LEDS_I2C1 + 4 && (value & 0x800)) {
        /* Synthetic completion at DMA launch, through the real IRQ body.
         * All 24 black-key writes must already be visible to this bus. */
        for (i = 0; i < 72; ++i) {
            assert(leds.block[0x1B4 + 6 + i] == 0);
            assert(leds.block[0x228 + 6 + i] == 0);
        }
        for (i = 0; i < 36; ++i) {
            assert(leds.block[0x1B4 + 0x4F + i] == 0);
            assert(leds.block[0x228 + 0x4F + i] == 0);
        }
        for (i = 0; i < 24; ++i)
            assert(in.leds[0][i] == 0xAABBCCDDu); /* driver-only blackout */
        assert(flash_writes == 0 && in.saving == 1);
        assert(lumi_leds_irq(&leds, &leds_env) == LUMI_KEYS_OK);
        ++dma_completions;
        service.tick += 10;
        /* Emulate shared-state change while the synchronous drain runs: slot
         * and config must be taken at the actual save, not callback entry. */
        if (dma_completions == 4) {
            vm.image[0x200036B6u - LUMI_VM_OBJECT] = 3;
            lumi_config_table_set(&config.table, 5, 9);
        }
    }
}

static uint32_t read_word(void *context, uint32_t address)
{
    (void)context;
    ++reads;
    if (address == 0x40040940u) {
        ++usb_gate_reads;
        return first_gate_only && usb_gate_reads > 1 ? 0 : 0x8000;
    }
    if (address == 0x40040B20u) /* OUT1 enabled */
        return 0x8000;
    return 0;
}

static void write_word(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    ++writes;
    if (address == LUMI_SERVICE_TIM4_CNT) {
        assert(value == 0);
        ++timer_resets;
    }
}

static void write_byte(void *context, uint32_t address, uint8_t value)
{
    (void)context;
    (void)address;
    (void)value;
    ++writes;
}

static uint32_t read_in(void *context, uint32_t address, unsigned int size)
{
    assert(size == 1 || size == 4);
    return read_word(context, address);
}

static uint32_t timer(void *context)
{
    (void)context;
    return 0;
}

static void unexpected(void *context)
{
    (void)context;
    assert(!"unexpected test service");
}

static void wait_ticks(void *context, uint32_t ticks)
{
    (void)ticks;
    unexpected(context);
}

static void stop(int status)
{
#if defined(LUMI_LIVE_ARM_FIXTURE)
    if (refusal_probe) {
        fixture_stop_status = (unsigned int)status;
        ++fixture_stop_calls;
        return; /* the production adapter must remain terminal anyway */
    }
#endif
    (void)status;
    unexpected(NULL);
}

static const lumi_usb_bus usb_bus = {NULL, read_word, write_word, write_byte};
static const lumi_store_bus store_bus = {NULL, flash_read, flash_write, unexpected};
static const lumi_leds_bus leds_bus = {NULL, led_read, led_write, write_byte};
static const lumi_service_bus service_bus = {NULL, read_word, write_word, write_byte};
static const lumi_midi_in_bus in_bus = {NULL, read_in, write_word};
static const lumi_vm_hooks vm_hooks = {&binding, timer, lumi_live_ui_hook};
static lumi_midi_in_hooks in_hooks;
static const lumi_service_hooks service_hooks = {&binding, lumi_live_usb, lumi_live_nordic, lumi_live_vm};
static const lumi_usb_hooks usb_hooks = {&binding, wait_ticks, lumi_live_usb_input};

static void setup(void)
{
    lumi_keys_config k;
    const float reference[3] = {0};

    lumi_service_init(&service);
    lumi_config_init(&config);
    lumi_chord_init(&chord);
    lumi_topology_init(&topology);
    lumi_clock_init(&clock_state);
    lumi_vm_init(&vm);
    lumi_midi_in_init(&in);
    lumi_usb_init(&usb);
    /* Explicit post-start ring seam; this fixture does not execute boot. */
    lumi_queue_init(&usb.rings[0], usb.buffers[0], LUMI_USB_RING);
    lumi_queue_init(&usb.rings[1], usb.buffers[1], LUMI_USB_RING);
    lumi_consumer_init(&consumer);
    lumi_buttons_init(&buttons);
    lumi_lighting_init(&lighting);
    lumi_leds_init(&leds);
    lumi_keys_config_defaults(&k);
    assert(lumi_keys_init(&keys, &k, reference) == LUMI_KEYS_OK);
    lumi_queue_init(&nordic_in, input_bytes, sizeof input_bytes);
    lumi_queue_init(&nordic_out, output_bytes, sizeof output_bytes);
    lumi_midi_out_init(&out, &usb.rings[1], &nordic_out, &chord);
    lumi_midi_out_config_defaults(&route);
    lumi_vm_events(&vm, &events);
    in_hooks = (lumi_midi_in_hooks){events, &binding, lumi_live_packet_hook, lumi_live_button_hook,
                                   lumi_live_save_hook};
    in_env = (lumi_midi_in_env){&out, &route, &topology, &clock_state, &config.table,
                               &in_bus, &in_hooks, 0xDEADBEEFu};
    vm_env = (lumi_vm_env){&out, &route, &chord, &config, &keys, consumer.pairs,
                           &topology, &in, &in_env, &store, &vm_hooks, 0xDEADBEEFu};
    usb_env = (lumi_usb_env){&in.usb_base, &in.usb_connected, &in.usb_word,
                            &nordic_out, &usb_bus, &usb_hooks};
    binding = (lumi_live_binding){.service = &service, .vm = &vm, .env = &vm_env, .usb = &usb,
                                  .usb_env = &usb_env, .nordic_input = &nordic_in, .board_variant = &board,
                                  .stop = stop, .consumer = &consumer, .buttons = &buttons,
                                  .lighting = &lighting, .leds = &leds};
    reads = writes = timer_resets = 0;
    usb_gate_reads = first_gate_only = 0;
    flash_writes = flash_key = dma_completions = i2c_busy = 0;
}

static void test_service_real_modules(void)
{
    const lumi_service_env env = {&clock_state, &events, &nordic_in, &enabled, &service_bus, &service_hooks};
    const lumi_tasks_binding tasks = {.service = &service, .service_env = &env};
    const uint8_t note[] = {9, 0x90, 60, 80};
    const uint8_t *count = vm.image + (0x20003801u - LUMI_VM_OBJECT);

    setup();
    lumi_queue_append(&nordic_in, note, sizeof note);
    assert(lumi_tasks_run(&tasks, 3, 0) == LUMI_KEYS_OK);
    assert(lumi_queue_used(&nordic_in) == 0 && in.activity == 1);
    assert(*count != 0 && vm.glide_divider == 31); /* real queue and VM leave */
    assert(service.tick == 1 && service.phase == 1 && service.timer_set == 1);
    assert(timer_resets == 1 && in.usb_word == 0);
    assert(lumi_tasks_run(&tasks, 3, 0) == LUMI_KEYS_OK);
    assert(service.tick == 1 && service.phase == 0 && vm.glide_divider == 30);
    assert(timer_resets == 2 && in.usb_word == 1 && usb.age == 10);
    assert(in_env.tick == 0xDEADBEEFu && vm_env.tick == 0xDEADBEEFu);
}

static void test_usb_input_and_tick(void)
{
    const uint8_t note[] = {9, 0x90, 61, 88};
    uint8_t active = 99;

    setup();
    /* Explicit synthetic master topology; USB input otherwise gets dropped. */
    topology.image[LUMI_TOPOLOGY_COUNT] = 1;
    topology.image[LUMI_TOPOLOGY_RECORD + LUMI_TOPOLOGY_MASTER] = 1;
    service.tick = 4321;
    usb.input_set = 1;
    usb.age = 0; /* synthetic SOF before this service call */
    lumi_queue_append(&usb.rings[0], note, sizeof note);
    assert(lumi_live_usb(&binding) == LUMI_KEYS_OK);
    assert(lumi_queue_used(&usb.rings[0]) == 0 && in.activity == 4321);
    assert(lumi_live_usb_active(&binding, &active) == LUMI_KEYS_OK && active == 1);
    assert(writes != 0 && reads != 0);
}

static void test_frame_tick_and_validation(void)
{
    lumi_live_binding bad;
    lumi_midi_in_env split;
    lumi_vm_env bad_env;
    const uint8_t note[] = {0x90, 64, 88};
    unsigned int step;

    setup();
    lumi_config_table_set(&config.table, 102, 0);
    lumi_config_table_set(&config.table, 103, 0);
    consumer.pairs[0].side[0] = consumer.pairs[0].side[1] = 1800;
    service.tick = 987;
    for (step = 0; step < 6; ++step)
        assert(lumi_live_frame(&binding, &consumer) == LUMI_KEYS_OK);
    assert(keys.sounding_count == 1);
    assert(lumi_live_send(&binding, note, sizeof note) == LUMI_KEYS_OK);
    assert(lumi_live_nordic(NULL, 1) == LUMI_KEYS_INVALID);
    assert(lumi_live_vm(NULL, 1) == LUMI_KEYS_INVALID);
    assert(lumi_live_usb(NULL) == LUMI_KEYS_INVALID);
    assert(lumi_live_usb_input(NULL, &nordic_in) == LUMI_KEYS_INVALID);
    assert(lumi_live_frame(NULL, &consumer) == LUMI_KEYS_INVALID);
    assert(lumi_live_send(NULL, note, sizeof note) == LUMI_KEYS_INVALID);
    assert(lumi_live_usb_active(NULL, NULL) == LUMI_KEYS_INVALID);
    bad = binding;
    bad.service = NULL;
    assert(lumi_live_vm(&bad, 1) == LUMI_KEYS_INVALID);
    bad = binding;
    split = in_env;
    split.table = NULL;
    bad_env = vm_env;
    bad_env.in_env = &split;
    bad.env = &bad_env;
    lumi_queue_append(&nordic_in, note, sizeof note);
    assert(lumi_live_nordic(&bad, 1) == LUMI_KEYS_INVALID);
    assert(lumi_queue_used(&nordic_in) == sizeof note);
}

static void test_packet_and_same_call_config(void)
{
    lumi_packet packet;
    const uint8_t note[] = {9, 0x90, 53, 88};

    setup();
    service.tick = 900;
    /* Set transpose through the real packet decoder, then a short message in
     * the SAME parser callback must track the key using that new setting. */
    lumi_packet_begin(&packet, 0);
    lumi_packet_bits(&packet, 0x10, 7);
    lumi_packet_bits(&packet, 0, 4);
    lumi_packet_bits(&packet, 5, 8);
    lumi_packet_bits(&packet, 5, 32);
    lumi_packet_bits(&packet, 0, 7);
    lumi_packet_finish(&packet);
    assert(lumi_queue_push_sysex(&nordic_in, packet.data, lumi_packet_length(&packet)));
    lumi_queue_append(&nordic_in, note, sizeof note);
    assert(lumi_live_nordic(&binding, service.tick) == LUMI_KEYS_OK);
    assert(lumi_config_table_value(&config.table, 5) == 5);
    assert(out.key_note[0] == 53 && out.key_note[5] == 255);
    assert(in.activity == 900 && lumi_queue_used(&nordic_in) == 0);
    assert(lumi_live_packet(NULL, packet.data, lumi_packet_length(&packet)) == LUMI_KEYS_INVALID);
    assert(lumi_live_packet(&binding, NULL, 0) == LUMI_KEYS_INVALID);
}

static void test_gate_changes_inside_parser(void)
{
    const uint8_t notes[] = {9, 0x90, 60, 80, 9, 0x90, 61, 81};
    const uint8_t *count = vm.image + (0x20003801u - LUMI_VM_OBJECT);

    setup();
    topology.image[LUMI_TOPOLOGY_COUNT] = 1;
    topology.image[LUMI_TOPOLOGY_RECORD + LUMI_TOPOLOGY_MASTER] = 1;
    usb.age = 0;
    first_gate_only = 1; /* explicit register seam: active for the first gate */
    lumi_queue_append(&nordic_in, notes, sizeof notes);
    assert(lumi_live_nordic(&binding, 77) == LUMI_KEYS_OK);
    assert(usb_gate_reads == 2 && lumi_queue_used(&usb.rings[1]) == 4);
    assert(*count == 1); /* first forwarded only, second processed by VM */
    assert(in.activity == 77 && out.key_note[13] == 61);
}

static void test_button_ui_and_save_refusals(void)
{
    uint8_t message[] = {0xF0, 0, 0x21, 0x10, 0x78, 0x3D, 0x3C, 1, 0xF7};
    const uint8_t *count = vm.image + (0x20003801u - LUMI_VM_OBJECT);

    setup();
    service.tick = 199;
    assert(lumi_live_button(&binding, 1, 1) == LUMI_KEYS_OK && buttons.down[1] == 0);
    service.tick = 345;
    assert(lumi_queue_push_sysex(&nordic_in, message, sizeof message));
    assert(lumi_live_nordic(&binding, service.tick) == LUMI_KEYS_OK);
    assert(buttons.down[1] == 1 && consumer.button_down[1] == 1 && consumer.button_changed[1] == 1);
    assert(in.activity == 345 && *count == 1 && lighting.ui_guard == 1);
    assert(lumi_live_button(&binding, 0, 1) == LUMI_KEYS_OK && *count == 3);
    assert(lumi_live_ui(&binding) == LUMI_KEYS_OK);
    assert(lighting.ui_guard == 1);
    assert(lumi_live_button(&binding, 3, 1) == LUMI_KEYS_UNSUPPORTED);
    assert(lumi_live_save(&binding) == LUMI_KEYS_INVALID); /* unbound LED env/store bus */
    assert(lumi_live_save(NULL) == LUMI_KEYS_INVALID);
    assert(lumi_live_ui(NULL) == LUMI_KEYS_INVALID);
    assert(lumi_live_button(NULL, 0, 1) == LUMI_KEYS_INVALID);
    assert(lumi_live_event(NULL, 0, 0, 0, 0) == LUMI_KEYS_INVALID);
    assert(lumi_live_overlay(NULL) == LUMI_KEYS_INVALID);
    assert(lumi_live_factory_reset(NULL) == LUMI_KEYS_INVALID);
}

static void test_live_output_route(void)
{
    const uint8_t note[] = {0x90, 60, 88};

    setup();
    topology.image[LUMI_TOPOLOGY_COUNT] = 1;
    topology.image[LUMI_TOPOLOGY_RECORD + LUMI_TOPOLOGY_MASTER] = 1;
    topology.image[LUMI_TOPOLOGY_RECORD + LUMI_TOPOLOGY_RANGE] = 0; /* no remap */
    usb.age = 0;
    assert(lumi_live_send(&binding, note, sizeof note) == LUMI_KEYS_OK);
    assert(lumi_queue_used(&usb.rings[1]) == 4 && lumi_queue_used(&nordic_out) == 4);
    usb.age = 10;
    assert(lumi_live_send(&binding, note, sizeof note) == LUMI_KEYS_OK);
    assert(lumi_queue_used(&usb.rings[1]) == 4 && lumi_queue_used(&nordic_out) == 8);
    assert(route.usb_active == 0 && route.master == 0); /* template unchanged */
}

static void test_save_real_drain_store_and_reply(unsigned int valid_program)
{
    const uint8_t message[] = {0xF0, 0, 0x21, 0x10, 0x52, 0xF7};
    const uint8_t reply[] = {4, 0xF0, 0, 0x21, 7, 0x10, 0x52, 0xF7};
    lumi_config_table restored;
    uint32_t i, checksum, block;

    setup();
    for (i = 0; i < sizeof flash; ++i)
        flash[i] = 0xFF;
    flash_cr = 0x80000000u;
    lumi_store_init(&store, &store_bus);
    leds_env = (lumi_leds_env){LUMI_LEDS_ADDRESS, &in.leds[0][0], &leds_bus};
    binding.leds_env = &leds_env;
    /* Explicit post-probe driver selection, configuration 3. The real step
     * machine sends two banks through two DMA drivers, then latches both. */
    leds.block[LUMI_LEDS_CONFIGURATION] = 3;
    put32(leds.block + LUMI_LEDS_DRIVERS, LUMI_LEDS_ADDRESS + 0x1B4);
    put32(leds.block + LUMI_LEDS_DRIVERS + 4, 0);
    put32(leds.block + LUMI_LEDS_DRIVERS + 8, LUMI_LEDS_ADDRESS + 0x228);
    for (i = 0; i < 72; ++i)
        leds.block[0x1B4 + 6 + i] = leds.block[0x228 + 6 + i] = 0xEE;
    for (i = 0; i < 36; ++i)
        leds.block[0x1B4 + 0x4F + i] = leds.block[0x228 + 0x4F + i] = 0xEE;
    for (i = 0; i < 24; ++i)
        in.leds[0][i] = 0xAABBCCDDu;
    vm.image[0x200036B6u - LUMI_VM_OBJECT] = 2;
    lumi_config_table_flags(&config.table, 5, 1, 1);
    vm.image[0x20004014u - LUMI_VM_OBJECT] = 1; /* dirty, invalid program: cleared, not stored */
    if (valid_program) {
        /* Independent synthetic checksum-valid data, never executed. */
        for (i = 0; i < 40; ++i)
            vm.image[i] = (uint8_t)(3 * i + 1);
        vm.image[2] = 40;
        vm.image[3] = 0;
        checksum = 40;
        for (i = 2; i < 40; ++i)
            checksum = (vm.image[i] + 3 * checksum) & 0xFFFFu;
        vm.image[0] = (uint8_t)checksum;
        vm.image[1] = (uint8_t)(checksum >> 8);
    }
    service.tick = 100;
    assert(lumi_queue_push_sysex(&nordic_in, message, sizeof message));
    assert(lumi_live_nordic(&binding, service.tick) == LUMI_KEYS_OK);
    assert(dma_completions == 4 && service.tick == 140 && leds.block[LUMI_LEDS_LATCHED] == 1);
    assert(vm.image[0x20004014u - LUMI_VM_OBJECT] == 0 && flash_writes != 0);
    assert(get32(flash) == 0x31534642u); /* BFS1 */
    block = 8;
    if (valid_program) {
        assert(flash[8] == 'L' && flash[9] == 'F' && flash[10] == 'F');
        assert(get32(flash + 12) == 40);
        for (i = 0; i < 40; ++i)
            assert(flash[8 + 0x28 + i] == vm.image[i]);
        block += 0x28 + 40;
    }
    assert(flash[block] == 'L' && flash[block + 1] == 'F' && flash[block + 2] == 'C');
    assert(flash[block + 0x10 + 13] == '3'); /* current slot, not old slot 2 */
    lumi_config_table_reset(&restored);
    lumi_store_load_block(&store, &restored, 3);
    assert(lumi_config_table_value(&restored, 5) == 9);
    assert(lumi_queue_used(&nordic_out) == sizeof reply);
    for (i = 0; i < sizeof reply; ++i)
        assert(output_bytes[i] == reply[i]);
}

#if defined(LUMI_LIVE_ARM_FIXTURE)
/* Separate bounded Unicorn probes: these must never return even though the
 * diagnostic stop hook does. They are not invoked by main or on hardware. */
static void probe(void)
{
    setup();
    refusal_probe = 1;
    fixture_stop_calls = fixture_stop_status = fixture_continued = 0;
}

void fixture_packet_refusal(void)
{
    probe();
    lumi_live_packet_hook(&binding, NULL, 0);
    fixture_continued = 1;
}

void fixture_button_refusal(void)
{
    const uint8_t message[] = {0xF0, 0, 0x21, 0x10, 0x78, 0x3D, 0x3C, 3, 0xF7};
    const uint8_t note[] = {9, 0x90, 60, 88};

    probe();
    service.tick = 345;
    assert(lumi_queue_push_sysex(&nordic_in, message, sizeof message));
    lumi_queue_append(&nordic_in, note, sizeof note);
    (void)lumi_live_nordic(&binding, service.tick);
    fixture_continued = 1;
}

void fixture_save_refusal(void)
{
    const uint8_t message[] = {0xF0, 0, 0x21, 0x10, 0x52, 0xF7};

    probe();
    assert(lumi_queue_push_sysex(&nordic_in, message, sizeof message));
    (void)lumi_live_nordic(&binding, 0);
    fixture_continued = 1;
}

void fixture_ui_refusal(void)
{
    probe();
    binding.lighting = NULL;
    lumi_live_ui_hook(&binding);
    fixture_continued = 1;
}

/* Called only after a refusal probe has stopped in its terminal loop. */
uint32_t fixture_refusal_effects(void)
{
    return lumi_queue_used(&nordic_out) | (uint32_t)in.saving << 16 |
           (uint32_t)lumi_queue_used(&nordic_in) << 24;
}
#endif

int main(void)
{
    test_service_real_modules();
    test_usb_input_and_tick();
    test_frame_tick_and_validation();
    test_packet_and_same_call_config();
    test_gate_changes_inside_parser();
    test_button_ui_and_save_refusals();
    test_live_output_route();
    test_save_real_drain_store_and_reply(0);
    test_save_real_drain_store_and_reply(1);
#if !defined(LUMI_LIVE_ARM_FIXTURE)
    puts("lumi_live: real task/service/USB/Nordic/VM/frame/packet/button/UI, call-time route and refusal checks pass");
#endif
    return 0;
}
