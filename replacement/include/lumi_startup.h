/* ARM-only vector/reset/fault glue. Not a complete application or M1 startup.
 * The final application must provide the interrupt adapters and the no-return
 * continuation below; there are deliberately no weak fallback definitions.
 * See docs/STM32_CONTRACT.md sections 2 and 3.
 */
#ifndef LUMI_STARTUP_H
#define LUMI_STARTUP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_STARTUP_STACK_TOP 0x20020000u
#define LUMI_STARTUP_IRQS 97

typedef void (*lumi_startup_vector)(void);
typedef struct {
    const void *stack;
    lumi_startup_vector system[15];
    lumi_startup_vector irq[LUMI_STARTUP_IRQS];
} lumi_startup_table;

extern const lumi_startup_table lumi_vectors;

/* Boot/recovery loads MSP from the table. Reset itself does not reload it.
 * The entry saves r0-r7, r11 and lr and branches here without a call. Nothing
 * pops that frame. The continuation must enable the FPU and initialize memory
 * before using FP instructions or initialized globals. It does not exist yet.
 */
void lumi_application_start(void) __attribute__((noreturn));

/* Final application adapters, not direct calls to the portable bus/env APIs. */
void lumi_systick_interrupt(void);
void lumi_adc_interrupt(void);
void lumi_link_select_interrupt(void);
void lumi_led_dma_interrupt(void);
void lumi_nordic_rearm_interrupt(void);
void lumi_usb_interrupt(void);

void lumi_reset_handler(void);
void lumi_startup_entry(void);
void lumi_nmi_handler(void);
void lumi_hardfault_handler(void);
void lumi_memmanage_handler(void);
void lumi_busfault_handler(void);
void lumi_usagefault_handler(void);
void lumi_svcall_handler(void);
void lumi_debugmon_handler(void);
void lumi_pendsv_handler(void);
void lumi_default_handler(void);
void lumi_hardfault_stop(void);
void lumi_busfault_stop(void);
void lumi_usagefault_stop(void);
void lumi_dma2_stream0_handler(void);
void lumi_dma2_stream6_handler(void);
void lumi_otg_hs_handler(void);

#ifdef __cplusplus
}
#endif

#endif
