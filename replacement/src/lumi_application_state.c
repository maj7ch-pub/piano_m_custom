#include "lumi_application_state.h"

#include <stddef.h>

/* Zero until lumi_application_state_start, as .bss. A static initializer
 * would put each whole object in .data: about 27 KB of flash where stock's
 * .data is 540 bytes. */
lumi_vm lumi_state_vm;
lumi_midi_out lumi_state_out;
lumi_midi_in lumi_state_in;
lumi_chord lumi_state_chord;
lumi_config lumi_state_config;
lumi_keys lumi_state_keys;
lumi_sensor_pair lumi_state_sides[LUMI_SENSOR_KEYS];
lumi_topology lumi_state_topology;
lumi_store lumi_state_store;
lumi_leds lumi_state_leds;
lumi_lighting lumi_state_lighting;
lumi_nordic lumi_state_nordic;
lumi_scan lumi_state_scan;
lumi_consumer lumi_state_consumer;
lumi_buttons lumi_state_buttons;
lumi_usb lumi_state_usb;
lumi_service lumi_state_service;
lumi_clock lumi_state_clock;
lumi_sched lumi_state_sched;
lumi_boot lumi_state_boot;

void lumi_application_state_start(void)
{
    /* Stock's .data. These inits leave nothing else nonzero. */
    lumi_usb_init(&lumi_state_usb);           /* 0x20000004..0x2000005B, usb.age 0x20000061 */
    lumi_boot_init(&lumi_state_boot);         /* 0x2000005C, board_variant 0x20000063 */
    lumi_state_vm.repaint = 2;                /* 0x20000060 */
    lumi_state_in.mode = 5;                   /* 0x20000062 */
    lumi_consumer_init(&lumi_state_consumer); /* brightness 0x20000064 */
    lumi_nordic_init(&lumi_state_nordic);     /* 0x20000068 */
    /* 0x2000015C and 0x20000198: the parsers on 0x2001078E and 0x2001047C */
    lumi_state_in.nordic.offset = LUMI_MIDI_IN_BUFFER;
    lumi_state_in.nordic.capacity = LUMI_MIDI_IN_BUFFER;
    lumi_state_in.usb.capacity = LUMI_MIDI_IN_BUFFER;
    lumi_state_in.usb.source = 1;
    lumi_clock_init(&lumi_state_clock); /* 0x20000170 */

    /* Where no view of stock's layout shows a module init's value: the keys'
     * config. Every other init value is stock's .bss zero until the
     * constructor (scripts/application_state_check.py). The handler is seen
     * only through the key records' derived flags (0x20004654 + 0x160 k),
     * which stock's constructor writes 1 over its zero; the map takes that
     * write only from the default handler. */
    lumi_keys_config_defaults(&lumi_state_keys.config);

    /* The wiring. */
    lumi_state_out.usb = &lumi_state_usb.rings[1];
    lumi_state_out.nordic = &lumi_state_nordic.rings[0];
    lumi_state_out.chord = &lumi_state_chord;
    lumi_state_store.bus = &lumi_state_store_bus;
}

static uint32_t timer(void *context)
{
    (void)context;
    return lumi_state_service_bus.read(lumi_state_service_bus.context, LUMI_SERVICE_TIM4_CNT);
}

/* The USB start's waits; its hooks' context is the live binding. */
static void usb_wait(void *context, uint32_t ticks)
{
    (void)context;
    lumi_application_usb_wait(&lumi_state_sched, ticks);
}

const lumi_midi_out_config lumi_state_route = {.usb_channels = 0xF1, .slide_cc = 74};
const lumi_midi_in_hooks lumi_state_in_hooks = {
    {&lumi_state_vm, lumi_vm_event_push}, (void *)&lumi_state_live,
    lumi_live_packet_hook, lumi_live_button_hook, lumi_live_save_hook,
};
const lumi_midi_in_env lumi_state_in_env = {
    &lumi_state_out, &lumi_state_route, &lumi_state_topology, &lumi_state_clock,
    &lumi_state_config.table, &lumi_state_in_bus, &lumi_state_in_hooks, 0,
};
const lumi_vm_hooks lumi_state_vm_hooks = {(void *)&lumi_state_live, timer, lumi_live_ui_hook};
const lumi_vm_env lumi_state_vm_env = {
    &lumi_state_out, &lumi_state_route, &lumi_state_chord, &lumi_state_config, &lumi_state_keys,
    lumi_state_sides, &lumi_state_topology, &lumi_state_in, &lumi_state_in_env, &lumi_state_store,
    &lumi_state_vm_hooks, 0,
};
const lumi_service_hooks lumi_state_service_hooks = {
    (void *)&lumi_state_live, lumi_live_usb, lumi_live_nordic, lumi_live_vm,
};
const lumi_service_env lumi_state_service_env = {
    &lumi_state_clock, &lumi_state_in_hooks.events, &lumi_state_nordic.rings[1],
    &lumi_state_nordic.block[LUMI_NORDIC_ENABLED], &lumi_state_service_bus, &lumi_state_service_hooks,
#if LUMI_FIX_T27_STATE
    &lumi_state_sched.lost[3],
#endif
};
const lumi_usb_hooks lumi_state_usb_hooks = {(void *)&lumi_state_live, usb_wait, lumi_live_usb_input};
const lumi_usb_env lumi_state_usb_env = {
    &lumi_state_in.usb_base, &lumi_state_in.usb_connected, &lumi_state_in.usb_word,
    &lumi_state_nordic.rings[0], &lumi_state_usb_bus, &lumi_state_usb_hooks,
};
const lumi_consumer_hooks lumi_state_consumer_hooks = {(void *)&lumi_state_live, lumi_live_frame, lumi_live_send};
const lumi_consumer_env lumi_state_consumer_env = {
    &lumi_state_scan, &lumi_state_topology, &lumi_state_config, &lumi_state_vm, &lumi_state_in,
    &lumi_state_keys, lumi_state_sides, &lumi_state_consumer_hooks, 0,
};
const lumi_lighting_env lumi_state_lighting_env = {
    .leds = &lumi_state_leds,
    .leds_env = &lumi_state_leds_env,
    .config = &lumi_state_config.table,
    .keys = &lumi_state_keys,
    .nordic = &lumi_state_nordic.rings[0],
    .key_note = lumi_state_out.key_note,
    .notes = lumi_state_out.notes,
    .repaint = &lumi_state_vm.repaint,
    .brightness = &lumi_state_consumer.brightness,
    .activity = &lumi_state_in.activity,
};
const lumi_periodic_hooks lumi_state_periodic_hooks = {
    (void *)&lumi_state_live, lumi_live_send, lumi_live_usb_active,
};
const lumi_periodic_env lumi_state_periodic_env = {
    &lumi_state_in.state71, lumi_state_consumer.pairs, &lumi_state_nordic.rings[0],
    &lumi_state_periodic_hooks,
};
const lumi_live_binding lumi_state_live = {
    .service = &lumi_state_service,
    .vm = &lumi_state_vm,
    .env = &lumi_state_vm_env,
    .usb = &lumi_state_usb,
    .usb_env = &lumi_state_usb_env,
    .nordic_input = &lumi_state_nordic.rings[1],
    .board_variant = &lumi_state_boot.board_variant,
    .stop = lumi_application_stop,
    .consumer = &lumi_state_consumer,
    .buttons = &lumi_state_buttons,
    .lighting = &lumi_state_lighting,
    .leds = &lumi_state_leds,
    .leds_env = &lumi_state_leds_env,
};
const lumi_tasks_binding lumi_state_tasks_binding = {
    .clock = &lumi_state_clock,
    .leds = &lumi_state_leds,
    .leds_env = &lumi_state_leds_env,
    .consumer = &lumi_state_consumer,
    .consumer_env = &lumi_state_consumer_env,
    .service = &lumi_state_service,
    .service_env = &lumi_state_service_env,
    .lighting = &lumi_state_lighting,
    .lighting_env = &lumi_state_lighting_env,
    .periodic_env = &lumi_state_periodic_env,
    .config = &lumi_state_config.table,
    .vm = &lumi_state_vm,
    .in = &lumi_state_in,
    .usb = &lumi_state_usb,
    .buttons = &lumi_state_buttons,
    .stop = lumi_application_stop,
};
const lumi_boot_task lumi_state_tasks[LUMI_SCHED_BOOT_TASKS] = {LUMI_TASKS_ENTRIES(&lumi_state_tasks_binding)};
