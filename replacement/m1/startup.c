/* Vector table and entry for the application slot at 0x08020000. The boot
 * chain's sector-0 stub starts the application through this table.
 */
#include "board.h"
#include "regs.h"

extern uint32_t _stack_top, _data_load, _data_start, _data_end, _bss_start, _bss_end;

int main(void);
void m1_start(void);

typedef void (*vector)(void);

#define HALT4 halt_handler, halt_handler, halt_handler, halt_handler
#define HALT8 HALT4, HALT4

/* 16 system entries and the STM32F446's 97 interrupts, as in the stock image. */
__attribute__((section(".isr_vector"), used))
static const struct {
    void *stack;
    vector system[15];
    vector irq[97];
} vectors = {
    &_stack_top,
    {
        reset_handler,
        halt_handler, /* NMI */
        halt_handler, /* HardFault */
        halt_handler, /* MemManage */
        halt_handler, /* BusFault */
        halt_handler, /* UsageFault */
        0, 0, 0, 0,
        halt_handler, /* SVCall */
        halt_handler, /* DebugMonitor */
        0,
        halt_handler, /* PendSV */
        systick_handler,
    },
    {
        HALT8, HALT8, HALT8, HALT8, HALT8,           /* IRQ 0-39 */
        link_select_handler,                         /* IRQ 40: EXTI15_10, PB12 */
        HALT8, HALT8, HALT8, HALT8, HALT8, HALT8, HALT8, /* IRQ 41-96 */
    },
};

/* Load the stack pointer from the table whatever the entry path left in it. */
__attribute__((naked)) void reset_handler(void)
{
    __asm__ volatile(
        "movw r0, #:lower16:_stack_top\n\t"
        "movt r0, #:upper16:_stack_top\n\t"
        "msr msp, r0\n\t"
        "b m1_start");
}

void m1_start(void)
{
    const uint32_t *source = &_data_load;
    uint32_t *target;

    SCB_VTOR = (uint32_t)(uintptr_t)&vectors;
    for (target = &_data_start; target < &_data_end; ++target)
        *target = *source++;
    for (target = &_bss_start; target < &_bss_end; ++target)
        *target = 0;
    (void)main();
    halt_handler();
}

/* Stop without touching the hardware. The heartbeat stops and the Nordic
 * power-cycles the STM32. M1 never resets itself: the Nordic's select line also
 * decides ROM or flash boot at reset (docs/RECOVERY.md).
 */
void halt_handler(void)
{
    for (;;) {
    }
}
