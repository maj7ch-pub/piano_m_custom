/* Connections between the typed scheduler modules, with one caller-owned VM,
 * configuration, MIDI state and pair array. No aggregate initialization or
 * delayed copy-back. This is not the constructor's address-to-typed-state map.
 * USB-active, topology and routing settings are resolved from the live USB,
 * topology and config objects where used, including after nested callbacks.
 * CPU/preemption, tick changes during a call and ordered memory access parity
 * are not established by this connection layer. */
#ifndef LUMI_LIVE_H
#define LUMI_LIVE_H

#include "lumi_frame.h"
#include "lumi_buttons.h"
#include "lumi_lighting.h"
#include "lumi_service.h"
#include "lumi_usb.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    lumi_service *service;
    lumi_vm *vm;
    const lumi_vm_env *env;
    lumi_usb *usb;
    const lumi_usb_env *usb_env;
    lumi_queue *nordic_input;
    const uint8_t *board_variant;
    void (*stop)(int status); /* frame output refusal: must not return */
    lumi_consumer *consumer;
    lumi_buttons *buttons;
    lumi_lighting *lighting;
    lumi_leds *leds;
    const lumi_leds_env *leds_env;
} lumi_live_binding;

/* lumi_service_hooks: phase B, gated Nordic parser, then real VM on both
 * phases. Only call-local environment views are copied; every state pointer
 * still refers to its original live object. Tick comes from the service. */
int lumi_live_usb(void *context);
int lumi_live_nordic(void *context, uint32_t tick);
int lumi_live_vm(void *context, uint32_t tick);

/* lumi_usb_hooks.input. The ring argument is passed through, not drained or
 * replaced here; the parser receives the service's current ms tick. */
int lumi_live_usb_input(void *context, lumi_queue *ring);

/* lumi_consumer_hooks and lumi_periodic_hooks.send. The frame and router use
 * a current ms tick rather than the template env's registration-time scalar.
 * Parser and VM nested envs likewise refer to the same live module objects.
 * The TIM4 read remains a required caller bus service, not a fake clock. */
int lumi_live_frame(void *context, lumi_consumer *consumer);
int lumi_live_send(void *context, const uint8_t *message, uint16_t length);
int lumi_live_usb_active(void *context, uint8_t *active);

/* Status entries for MIDI packet/button/save, and their void hook adapters.
 * The void adapters terminate on refusal, preserving effects already made.
 * Packet readability extends to the end of the actual shared parser buffer;
 * an external message exposes only its supplied length. Save runs the real
 * LED drain before the program and current-slot Block Config saves. It waits
 * for actual transfer progress (normally IRQ driven), never a fabricated ack.
 */
int lumi_live_packet(const lumi_live_binding *binding, const uint8_t *message, uint16_t length);
int lumi_live_button(const lumi_live_binding *binding, uint32_t button, uint32_t down);
int lumi_live_save(const lumi_live_binding *binding);
void lumi_live_packet_hook(void *context, const uint8_t *message, uint16_t length);
void lumi_live_button_hook(void *context, uint32_t button, uint32_t down);
void lumi_live_save_hook(void *context);

/* lumi_buttons_hooks and lumi_vm_hooks.ui_refresh. All use the same live VM,
 * configuration, consumer flags, input activity and lighting overlay. */
int lumi_live_event(void *context, uint32_t id, uint32_t a, uint32_t b, uint32_t c);
int lumi_live_factory_reset(void *context);
int lumi_live_overlay(void *context);
int lumi_live_ui(const lumi_live_binding *binding);
void lumi_live_ui_hook(void *context);

#ifdef __cplusplus
}
#endif
#endif
