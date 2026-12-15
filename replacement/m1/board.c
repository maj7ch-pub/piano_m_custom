#include "board.h"
#include "regs.h"

static volatile uint32_t ticks;

/* 84 MHz from the internal 16 MHz oscillator: no dependency on the board's
 * crystal, and no overdrive. APB1 42 MHz, APB2 84 MHz.
 */
void board_clock_init(void)
{
    RCC_CR |= RCC_CR_HSION;
    while ((RCC_CR & RCC_CR_HSIRDY) == 0)
        ;
    RCC_CFGR = 0;
    while ((RCC_CFGR & RCC_CFGR_SWS_MASK) != RCC_CFGR_SWS_HSI)
        ;
    RCC_CR &= ~RCC_CR_PLLON;
    while (RCC_CR & RCC_CR_PLLRDY)
        ;
    /* 16 MHz / M 8 * N 168 = 336 MHz VCO, / P 4 = 84 MHz. Q 7 and R 2 are unused. */
    RCC_PLLCFGR = 8u | (168u << 6) | (1u << 16) | (7u << 24) | (2u << 28);
    RCC_CR |= RCC_CR_PLLON;
    while ((RCC_CR & RCC_CR_PLLRDY) == 0)
        ;
    /* Two wait states cover 84 MHz at 2.7-3.6 V. */
    FLASH_ACR = FLASH_ACR_ICEN | FLASH_ACR_DCEN | FLASH_ACR_PRFTEN | 2u;
    while ((FLASH_ACR & FLASH_ACR_LATENCY) != 2u)
        ;
    /* APB1 must not exceed 45 MHz: set its divider before switching. */
    RCC_CFGR = RCC_CFGR_PPRE1_DIV2;
    RCC_CFGR = RCC_CFGR_PPRE1_DIV2 | RCC_CFGR_SW_PLL;
    while ((RCC_CFGR & RCC_CFGR_SWS_MASK) != RCC_CFGR_SWS_PLL)
        ;
}

void board_tick_init(void)
{
    SYST_CSR = 0;
    SYST_RVR = 84000u - 1u;
    SYST_CVR = 0;
    SCB_SHPR_SYSTICK = 0x70; /* below the link's select interrupt */
    SYST_CSR = 7u;           /* core clock, interrupt, enable */
}

void systick_handler(void)
{
    ticks = ticks + 1;
}

uint32_t board_ticks(void)
{
    return ticks;
}

/* Reload only. Harmless while the watchdog is stopped; needed if the option
 * bytes start it in hardware.
 */
void board_watchdog_refresh(void)
{
    IWDG_KR = 0xAAAAu;
}

void board_wait_for_interrupt(void)
{
    __asm__ volatile("wfi");
}
