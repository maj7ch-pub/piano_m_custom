/* TEST ONLY. These stops satisfy the startup object's required adapters at a
 * synthetic address. They do not initialize or service any device hardware.
 */
#include "lumi_startup.h"

#define STOP(name) \
    __attribute__((naked)) void name(void) { __asm__ volatile("1: b 1b"); }

STOP(lumi_application_start)
STOP(lumi_systick_interrupt)
STOP(lumi_adc_interrupt)
STOP(lumi_link_select_interrupt)
STOP(lumi_led_dma_interrupt)
STOP(lumi_nordic_rearm_interrupt)
STOP(lumi_usb_interrupt)
