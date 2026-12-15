/* The application's live state and its connections: every object the running
 * application, its IRQs and the constructor share, and the envs, hooks and
 * bindings over them. The objects are .bss; the envs, hooks and bindings are
 * static const. Production runs no module init and copies nothing back.
 *
 * lumi_application_state_start gives the zeroed objects their startup values,
 * per typed byte: where stock's layout shows the byte (the test-only
 * constructor map or a stock-layout projection), stock's RAM after its .data
 * and .bss set-up;
 * elsewhere what the module's init and its wiring give it.
 * scripts/application_state_check.py checks both.
 *
 * Device-specific pieces are the externs at the end, which the device
 * binding defines (host checks define their own).
 */
#ifndef LUMI_APPLICATION_STATE_H
#define LUMI_APPLICATION_STATE_H

#include "lumi_address_bus.h"
#include "lumi_application.h"
#include "lumi_clock.h"
#include "lumi_live.h"
#include "lumi_tasks.h"

#ifdef __cplusplus
extern "C" {
#endif

extern lumi_vm lumi_state_vm;
extern lumi_midi_out lumi_state_out;
extern lumi_midi_in lumi_state_in;
extern lumi_chord lumi_state_chord;
extern lumi_config lumi_state_config;
extern lumi_keys lumi_state_keys;
extern lumi_sensor_pair lumi_state_sides[LUMI_SENSOR_KEYS]; /* the VM's split copy */
extern lumi_topology lumi_state_topology;
extern lumi_store lumi_state_store;
extern lumi_leds lumi_state_leds;
extern lumi_lighting lumi_state_lighting;
extern lumi_nordic lumi_state_nordic;
extern lumi_scan lumi_state_scan;
extern lumi_consumer lumi_state_consumer;
extern lumi_buttons lumi_state_buttons;
extern lumi_usb lumi_state_usb;
extern lumi_service lumi_state_service;
extern lumi_clock lumi_state_clock;
extern lumi_sched lumi_state_sched;
extern lumi_boot lumi_state_boot;

/* After the memory set-up, before anything reads the objects: once. */
void lumi_application_state_start(void);

/* Stock's start-up constructor (0x0802EA8C) as typed calls on the objects
 * above, after lumi_application_state_start (lumi_application_construct.c).
 * bus serves its one register read, GPIOB's BSRR. builtin is the built-in
 * program, LUMI_VM_BUILTIN_SIZE bytes. store_flash is the Block Config sectors
 * (0x08004000) as memory, or NULL: the stored program is then read through
 * lumi_state_store_bus. Returns a native status. */
int lumi_application_construct(const lumi_boot_bus *bus, const uint8_t *builtin,
                               const volatile uint8_t *store_flash);

/* The routing template: the live view supplies the inputs at each call. */
extern const lumi_midi_out_config lumi_state_route;
extern const lumi_midi_in_hooks lumi_state_in_hooks;
extern const lumi_midi_in_env lumi_state_in_env;
extern const lumi_vm_hooks lumi_state_vm_hooks;
extern const lumi_vm_env lumi_state_vm_env;
extern const lumi_service_hooks lumi_state_service_hooks;
extern const lumi_service_env lumi_state_service_env;
extern const lumi_usb_hooks lumi_state_usb_hooks;
extern const lumi_usb_env lumi_state_usb_env;
extern const lumi_consumer_hooks lumi_state_consumer_hooks;
extern const lumi_consumer_env lumi_state_consumer_env;
extern const lumi_lighting_env lumi_state_lighting_env; /* the pointers; tasks sample the scalars */
extern const lumi_periodic_hooks lumi_state_periodic_hooks;
extern const lumi_periodic_env lumi_state_periodic_env;
extern const lumi_live_binding lumi_state_live;
extern const lumi_tasks_binding lumi_state_tasks_binding;
extern const lumi_boot_task lumi_state_tasks[LUMI_SCHED_BOOT_TASKS];

/* Defined by the device binding. */
extern const lumi_midi_in_bus lumi_state_in_bus;      /* serial, OTP, FLASH, OTG, tick, built-in program */
extern const lumi_store_bus lumi_state_store_bus;     /* the Block Config sectors and FLASH */
extern const lumi_usb_bus lumi_state_usb_bus;
extern const lumi_service_bus lumi_state_service_bus; /* TIM4 and the NVIC; also the VM's timer */
extern const lumi_leds_env lumi_state_leds_env;       /* frame: lumi_state_in.leds */
extern const lumi_nordic_env lumi_state_nordic_env;

#ifdef __cplusplus
}
#endif
#endif
