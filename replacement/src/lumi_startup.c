/* Stock baseline's ARM-specific glue, separate from the portable modules.
 * Compile/link tests use synthetic addresses and test-only adapters; no
 * production image or update package is built from this source yet.
 */
#include "lumi_startup.h"

#if !defined(__arm__) || !defined(__thumb__)
#error "lumi_startup.c requires ARM Thumb (not a portable host module)"
#endif

_Static_assert(sizeof(lumi_startup_table) == 113u * 4u, "32-bit vector layout");

#define D lumi_default_handler

__attribute__((section(".isr_vector"), used, aligned(512)))
const lumi_startup_table lumi_vectors = {
    (const void *)(uintptr_t)LUMI_STARTUP_STACK_TOP,
    {
        lumi_reset_handler, lumi_nmi_handler, lumi_hardfault_handler,
        lumi_memmanage_handler, lumi_busfault_handler, lumi_usagefault_handler,
        0, 0, 0, 0,
        lumi_svcall_handler, lumi_debugmon_handler, 0, lumi_pendsv_handler,
        lumi_systick_interrupt,
    },
    {
        D, D, D, D, D, D, D, D, D, D, /* 0-9 */
        D, D, D, D, D, D, D, D, lumi_adc_interrupt, D, /* 10-19 */
        D, D, D, D, D, D, D, D, D, D, /* 20-29 */
        D, D, D, D, D, D, D, D, D, D, /* 30-39 */
        lumi_link_select_interrupt, D, D, D, D, D, D, lumi_led_dma_interrupt, D, D, /* 40-49 */
        D, D, D, D, D, D, lumi_dma2_stream0_handler, D, D, D, /* 50-59 */
        D, 0, 0, D, D, D, D, lumi_usb_interrupt, D, lumi_dma2_stream6_handler, /* 60-69 */
        D, D, D, D, D, D, D, lumi_otg_hs_handler, D, 0, /* 70-79 */
        0, D, 0, 0, D, 0, 0, D, 0, 0, /* 80-89 */
        0, D, D, D, D, D, D, /* 90-96 */
    },
};

#undef D

/* Reset leaves the inherited stack pointers/selection and LR alone. Entry's
 * only stack change is its unpopped frame. Neither transfer uses BL or a C
 * prologue; reset overwrites r0 with the entry pointer, as stock does. */
__attribute__((naked)) void lumi_reset_handler(void)
{
    __asm__ volatile("ldr r0, =lumi_startup_entry\n\tbx r0");
}

__attribute__((naked)) void lumi_startup_entry(void)
{
    __asm__ volatile("push {r0-r7, r11, lr}\n\tb lumi_application_start");
}

#define SPIN(name) \
    __attribute__((naked)) void name(void) { __asm__ volatile("1: b 1b"); }

SPIN(lumi_nmi_handler)
SPIN(lumi_memmanage_handler)
SPIN(lumi_svcall_handler)
SPIN(lumi_debugmon_handler)
SPIN(lumi_pendsv_handler)
SPIN(lumi_default_handler)
SPIN(lumi_hardfault_stop)
SPIN(lumi_busfault_stop)
SPIN(lumi_usagefault_stop)

#undef SPIN

/* r0 = selected stack, r1 = LR; r2 holds the Thumb pointer to the distinct
 * stop for this fault. None reads or changes the stacked exception frame. */
#define FAULT(name, stop) \
    __attribute__((naked)) void name(void) \
    { \
        __asm__ volatile( \
            "tst lr, #4\n\t" \
            "ite eq\n\t" \
            "mrseq r0, msp\n\t" \
            "mrsne r0, psp\n\t" \
            "mov r1, lr\n\t" \
            "ldr r2, =" #stop "\n\t" \
            "bx r2"); \
    }

FAULT(lumi_hardfault_handler, lumi_hardfault_stop)
FAULT(lumi_busfault_handler, lumi_busfault_stop)
FAULT(lumi_usagefault_handler, lumi_usagefault_stop)

#undef FAULT

__attribute__((naked)) void lumi_dma2_stream0_handler(void)
{
    __asm__ volatile("b lumi_nordic_rearm_interrupt");
}

__attribute__((naked)) void lumi_dma2_stream6_handler(void)
{
    __asm__ volatile("bx lr");
}

__attribute__((naked)) void lumi_otg_hs_handler(void)
{
    __asm__ volatile("b lumi_usb_interrupt");
}
