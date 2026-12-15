/* Application orchestration and IRQ entries. These use caller-bound live state,
 * not a second set of module initializers or copy-back snapshots. A final link
 * must define lumi_application in read-only storage, with its boot bus/layout
 * and all pointees needed before .data/.bss initialization also in flash.
 * No weak defaults, proprietary default program, device image or installer.
 */
#ifndef LUMI_APPLICATION_H
#define LUMI_APPLICATION_H

#include "lumi_address_bus.h"
#include "lumi_boot.h"
#include "lumi_leds.h"
#include "lumi_nordic.h"
#include "lumi_usb.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* The live state's startup values (lumi_application_state_start). */
    void (*start)(void);
    lumi_boot *boot;
    const lumi_boot_env *boot_env;
    /* Stock's start-up constructor on the live state
     * (lumi_application_construct). Returns a native status. */
    int (*construct)(void);
    lumi_leds *leds;
    const lumi_leds_env *leds_env;
    lumi_nordic *nordic;
    const lumi_nordic_env *nordic_env;
    lumi_usb *usb;
    const lumi_usb_env *usb_env;
    /* The existing portable modules can refuse witnessed out-of-domain state.
     * A final device binding must not continue silently after that. Test
     * bindings may return, but the production no-return entry then spins. */
    void (*refusal)(int status);
} lumi_application_binding;

/* Required by the production continuation/IRQs, never defined weakly. The
 * concrete state/address map and linker layout are separate required work. */
extern const lumi_application_binding lumi_application;

/* From initialized memory: the state's startup values, clocks, the
 * constructor, board, LEDs, Nordic, USB, late setup and the main loop. The constructor walk is
 * one init entry and no preinit entries, as stock; never a caller's scripted
 * constructor. boot_env's tables are left untouched. Returns a native status
 * or OK when the test-only wait ends the main loop. Missing required module
 * top-level bindings refuse before effects. Nested module environments retain
 * each module's validation and prefix effects. It does not initialize .data/.bss. */
int lumi_application_run(const lumi_application_binding *binding);

/* Terminal native-domain refusal; no continuation when a binding's diagnostic
 * hook is absent or returns. Used only for unsupported/invalid native state,
 * not for stock's ordinary no-output/timeout paths. */
void lumi_application_stop(int status) __attribute__((noreturn));

/* Genuine USB boot wait: set sched->delay and busy-read it to zero. The
 * SysTick IRQ counts it down; no WFI, timeout, task dispatch or test clock. */
void lumi_application_usb_wait(void *context, uint32_t ticks);

#ifdef __cplusplus
}
#endif
#endif
