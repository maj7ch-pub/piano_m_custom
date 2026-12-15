#include "lumi_boot.h"
#include "lumi_checks.h"
#include "lumi_diag.h"
#include "lumi_fix.h"

#include <stddef.h>

#define SCB 0xE000ED00u
#define VTOR 0x08u
#define AIRCR 0x0Cu
#define CPACR 0x88u
#define SHPR3_SYSTICK 0x23u
#define SYSTICK 0xE000E010u
#define FLASH_ACR 0x40023C00u
#define RCC 0x40023800u
#define PWR_CR 0x40007000u
#define PWR_CSR 0x40007004u
#define RCC_BITBAND 0x42470000u
#define PWR_BITBAND 0x420E0000u
#define GPIOA 0x40020000u
#define GPIOB 0x40020400u
#define GPIOC 0x40020800u
#define ADC1 0x40012000u
#define ADC_CCR 0x40012304u
#define NVIC_ISER 0xE000E100u
#define NVIC_ICPR 0xE000E280u
#define NVIC_IPR 0xE000E400u
#define ADC_IRQ 18u

#define CTRL 0x00u
#define LOAD 0x04u
#define VAL 0x08u
#define CR 0x00u
#define PLLCFGR 0x04u
#define CFGR 0x08u
#define CIR 0x0Cu
#define AHB1ENR 0x30u
#define APB1ENR 0x40u
#define APB2ENR 0x44u
#define AHB1LPENR 0x50u
#define PLLSAICFGR 0x88u
#define DCKCFGR2 0x94u
#define PLLON 0x60u
#define PLLSAION 0x70u
#define ODEN 0x40u
#define ODSWEN 0x44u
#define MODER 0x00u
#define OTYPER 0x04u
#define OSPEEDR 0x08u
#define IDR 0x10u
#define BSRR 0x18u
#define AFRL 0x20u
#define AFRH 0x24u
#define ADC_CR1 0x04u
#define ADC_CR2 0x08u
#define SMPR1 0x0Cu
#define SMPR2 0x10u

#define HSERDY 0x20000u
#define PLLRDY 0x02000000u
#define PLLSAIRDY 0x20000000u
#define PLLSRC_HSE 0x400000u
#define ODRDY 0x10000u
#define ODSWRDY 0x20000u
#define SWS 0xCu

#define HSE 8000000u
#define HSI 16000000u

#define MARK 0xCADEBABAu
#define DATA_FIRST 0x12345678u
#define DATA_LAST 0x98765432u

const uint8_t lumi_boot_ahb_shifts[LUMI_BOOT_SHIFTS_SIZE] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 6, 7, 8, 9};
const uint8_t lumi_boot_systick_shifts[LUMI_BOOT_SHIFTS_SIZE] = {0, 0, 0, 0, 1, 2, 3, 4, 1, 2, 3, 4, 6, 7, 8, 9};

static int usable(const lumi_boot_env *env)
{
    return env != NULL && env->bus != NULL && env->bus->read != NULL && env->bus->write != NULL &&
           env->bus->write_byte != NULL && env->hooks != NULL;
}

/* The bus's word accesses, all the entry and the .data and .bss set-up use. */
static int words_usable(const lumi_boot_env *env)
{
    return env != NULL && env->bus != NULL && env->bus->read != NULL && env->bus->write != NULL;
}

/* On the device the accesses are made in place, as stock makes them: through
 * the bus each one came some 20 cycles after the previous, against stock's 3
 * or 4 (docs/C93C_BRINGUP.md, start-up spacing). */
static inline __attribute__((always_inline)) uint32_t get(const lumi_boot_env *env, uint32_t address)
{
    return LUMI_REG_READ(env->bus, address);
}

static inline __attribute__((always_inline)) void put(const lumi_boot_env *env, uint32_t address, uint32_t value)
{
    LUMI_REG_WRITE(env->bus, address, value);
}

static inline __attribute__((always_inline)) void put_byte(const lumi_boot_env *env, uint32_t address,
                                                           uint8_t value)
{
#if defined(LUMI_DEVICE) && !defined(LUMI_THROUGH_BUS)
    (void)env;
    *(volatile uint8_t *)(uintptr_t)address = value;
#else
    env->bus->write_byte(env->bus->context, address, value);
#endif
}

static void set(const lumi_boot_env *env, uint32_t address, uint32_t bits)
{
    put(env, address, get(env, address) | bits);
}

static void modify(const lumi_boot_env *env, uint32_t address, uint32_t clear, uint32_t bits)
{
    put(env, address, (get(env, address) & ~clear) | bits);
}

static uint32_t tick(const lumi_boot_env *env)
{
    return env->hooks->tick(env->hooks->context);
}

/* Waits while the register's bits are all clear (while_set 0) or any is set
 * (1); 0 once more than limit ticks have passed since it began. */
static int wait(const lumi_boot_env *env, uint32_t address, uint32_t bits, int while_set, uint32_t limit)
{
    uint32_t start = tick(env);

    while (((get(env, address) & bits) != 0) == while_set)
        if (tick(env) - start > limit)
            return 0;
    return 1;
}

/* Waits for SWS = PLL; 0 after 5000 ticks. */
static int switched(const lumi_boot_env *env)
{
    uint32_t start = tick(env);

    while ((get(env, RCC + CFGR) & SWS) != 8u)
        if (tick(env) - start > 5000u)
            return 0;
    return 1;
}

/* Cortex-M's udiv gives 0 for a divisor of 0. */
static uint32_t divide(uint32_t n, uint32_t d)
{
    return d ? n / d : 0;
}

void lumi_boot_init(lumi_boot *boot)
{
    if (boot == NULL)
        return;
    boot->core_clock = HSI;
    boot->board_variant = 7;
    boot->past_settings = 0;
}

int lumi_boot_entry(const lumi_boot_env *env)
{
    if (!words_usable(env))
        return LUMI_KEYS_INVALID;
    set(env, SCB + CPACR, 0xF00000u);
    set(env, RCC + CR, 1u);
    put(env, RCC + CFGR, 0);
    modify(env, RCC + CR, 0x01090000u, 0);
    put(env, RCC + PLLCFGR, 0x24003010u);
    modify(env, RCC + CR, 0x40000u, 0);
    put(env, RCC + CIR, 0);
    put(env, SCB + VTOR, 0x08000000u);
    put(env, SCB + VTOR, 0x08020000u);
    set(env, SCB + CPACR, 0xF00000u);
    return LUMI_KEYS_OK;
}

/* direct: the bus's words are the device's own memory, so the two word loops run on it in place. */
static int memory(const lumi_boot_env *env, int direct)
{
    const lumi_boot_layout *layout;
    uint32_t i, at;

    if (!words_usable(env) || env->hooks == NULL || env->hooks->hang == NULL || env->layout == NULL)
        return LUMI_KEYS_INVALID;
    layout = env->layout;
    if ((layout->copy_count != 0 && layout->copy == NULL) || (layout->zero_count != 0 && layout->zero == NULL))
        return LUMI_KEYS_INVALID;
    put(env, layout->data_first, MARK);
    put(env, layout->data_last, MARK);
    for (i = 0; i < layout->copy_count; ++i) {
        if (direct) {
            volatile uint32_t *to = (volatile uint32_t *)(uintptr_t)layout->copy[i].start;
            const volatile uint32_t *from = (const volatile uint32_t *)(uintptr_t)layout->copy[i].source;
            volatile uint32_t *last = (volatile uint32_t *)(uintptr_t)layout->copy[i].end;

            while (to < last)
                *to++ = *from++;
            continue;
        }
        for (at = layout->copy[i].start; at < layout->copy[i].end; at += 4u)
            put(env, at, get(env, layout->copy[i].source + (at - layout->copy[i].start)));
    }
    if (get(env, layout->data_first) != DATA_FIRST || get(env, layout->data_last) != DATA_LAST) {
        env->hooks->hang(env->hooks->context, 0x0802028Cu);
        return LUMI_KEYS_OK;
    }
    put(env, layout->bss_first, MARK);
    put(env, layout->bss_last, MARK);
    for (i = 0; i < layout->zero_count; ++i) {
        if (direct) {
            volatile uint32_t *to = (volatile uint32_t *)(uintptr_t)layout->zero[i].start;
            volatile uint32_t *last = (volatile uint32_t *)(uintptr_t)layout->zero[i].end;

            while (to < last)
                *to++ = 0;
            continue;
        }
        for (at = layout->zero[i].start; at < layout->zero[i].end; at += 4u)
            put(env, at, 0);
    }
    if (get(env, layout->bss_first) != 0 || get(env, layout->bss_last) != 0)
        env->hooks->hang(env->hooks->context, 0x080202C0u);
    return LUMI_KEYS_OK;
}

int lumi_boot_memory(const lumi_boot_env *env)
{
    return memory(env, 0);
}

int lumi_boot_memory_direct(const lumi_boot_env *env)
{
    return memory(env, 1);
}

/* Stock 0x0802C868: SystemCoreClock from the clock tree (PLLCFGR read for M,
 * the source, N, then P or R), a 1 kHz SysTick when its reload fits, and
 * SysTick's priority from PRIGROUP. */
static void clock_update(lumi_boot *boot, const lumi_boot_env *env)
{
    uint32_t sws = get(env, RCC + CFGR) & SWS, clock, m, source, n, group, preempt, sub, load;

    if (sws == 8u || sws == 0xCu) {
        m = get(env, RCC + PLLCFGR) & 0x3Fu;
        source = get(env, RCC + PLLCFGR) & PLLSRC_HSE ? HSE : HSI;
        n = (get(env, RCC + PLLCFGR) & 0x7FC0u) >> 6;
        clock = n * divide(source, m);
        if (sws == 8u)
            clock = clock / ((((get(env, RCC + PLLCFGR) & 0x30000u) >> 16) + 1u) * 2u);
        else
            clock = divide(clock, (get(env, RCC + PLLCFGR) & 0x70000000u) >> 28);
    } else {
        clock = sws == 4u ? HSE : HSI;
    }
    clock >>= lumi_boot_systick_shifts[(get(env, RCC + CFGR) & 0xF0u) >> 4];
    boot->core_clock = clock;
    load = clock / 1000u - 1u;
    if (load < 0x1000000u) {
        put(env, SYSTICK + LOAD, load);
        put_byte(env, SCB + SHPR3_SYSTICK, 0xF0);
        put(env, SYSTICK + VAL, 0);
        put(env, SYSTICK + CTRL, 7);
    }
    group = get(env, SCB + AIRCR) >> 8 & 7u;
    preempt = 7u - group < 4u ? 7u - group : 4u;
    sub = group + 4u > 6u ? group - 3u : 0;
    put_byte(env, SCB + SHPR3_SYSTICK, (uint8_t)((~(0xFFFFFFFFu << preempt) << sub) << 4));
}

/* 0x0802032E: whether HSE already drives SYSCLK, directly or through the
 * PLL. */
static int hse_in_use(const lumi_boot_env *env)
{
    if ((get(env, RCC + CFGR) & SWS) == 4u)
        return 1;
    if ((get(env, RCC + CFGR) & SWS) == 8u && get(env, RCC + PLLCFGR) & PLLSRC_HSE)
        return 1;
    return (get(env, RCC + CFGR) & SWS) == 0xCu && get(env, RCC + PLLCFGR) & PLLSRC_HSE;
}

/* 0x080203DA: HSE off, then on; 0 when either wait times out. */
static int hse_restart(const lumi_boot_env *env)
{
    put_byte(env, RCC + CR + 2u, 0);
    if (!wait(env, RCC + CR, HSERDY, 1, 100u))
        return 0;
    put_byte(env, RCC + CR + 2u, 1);
    return wait(env, RCC + CR, HSERDY, 0, 100u);
}

/* 0x0802035C: unless SYSCLK is the PLL, the PLL off, 0x22405A08 (HSE, M 8,
 * N 360, P 2, Q 2, R 2) and on. A timeout ends it. */
static void pll(const lumi_boot_env *env)
{
    if ((get(env, RCC + CFGR) & SWS) == 8u)
        return;
    put(env, RCC_BITBAND + PLLON, 0);
    if (!wait(env, RCC + CR, PLLRDY, 1, 100u))
        return;
    put(env, RCC + PLLCFGR, 0x22405A08u);
    put(env, RCC_BITBAND + PLLON, 1);
    (void)wait(env, RCC + CR, PLLRDY, 0, 100u);
}

/* 0x08020408: overdrive on, then the switch to it; the first wait's timeout
 * skips the switch. */
static void overdrive(const lumi_boot_env *env)
{
    set(env, RCC + APB1ENR, 0x10000000u);
    (void)get(env, RCC + APB1ENR);
    put(env, PWR_BITBAND + ODEN, 1);
    if (!wait(env, PWR_CSR, ODRDY, 0, 1000u))
        return;
    put(env, PWR_BITBAND + ODSWEN, 1);
    (void)wait(env, PWR_CSR, ODSWRDY, 0, 1000u);
}

/* 0x080204D6: flash latency 5 and SW = PLL, in the order the old latency
 * asks; then APB1 /4, APB2 /2 and 0x0802C868. A timeout or a failed check
 * skips the rest. */
static void clock_config(lumi_boot *boot, const lumi_boot_env *env)
{
    if ((get(env, FLASH_ACR) & 0xFu) > 4u) {
        if (!(get(env, RCC + CR) & PLLRDY))
            return;
        put(env, RCC + CFGR, (get(env, RCC + CFGR) & ~3u) | 2u);
        if (!switched(env))
            return;
        put_byte(env, FLASH_ACR, 5);
        if ((get(env, FLASH_ACR) & 0xFu) != 5u)
            return;
    } else {
        put_byte(env, FLASH_ACR, 5);
        if ((get(env, FLASH_ACR) & 0xFu) != 5u)
            return;
        if (!(get(env, RCC + CR) & PLLRDY))
            return;
        put(env, RCC + CFGR, (get(env, RCC + CFGR) & ~3u) | 2u);
        if (!switched(env))
            return;
    }
    put(env, RCC + CFGR, (get(env, RCC + CFGR) & ~0x1C00u) | 0x1400u);
    put(env, RCC + CFGR, (get(env, RCC + CFGR) & ~0xE000u) | 0x8000u);
    clock_update(boot, env);
}

/* 0x08020570: the 48 MHz clock from PLLSAI P, PLLSAI off, M 4, N 192, P /8
 * with the old Q bits kept, and on. The off wait's timeout skips the rest. */
static void pllsai(const lumi_boot_env *env)
{
    set(env, RCC + DCKCFGR2, 0x08000000u);
    put(env, RCC_BITBAND + PLLSAION, 0);
    if (!wait(env, RCC + CR, PLLSAIRDY, 1, 100u))
        return;
    put(env, RCC + PLLSAICFGR, (get(env, RCC + PLLSAICFGR) & 0x0F000000u) | 0x33004u);
    put(env, RCC_BITBAND + PLLSAION, 1);
    (void)wait(env, RCC + CR, PLLSAIRDY, 0, 100u);
}

/* 0x0802060A: SystemCoreClock (PLLCFGR read for the source, M, N, then P);
 * any SWS but 4 and 8 counts as 16 MHz. */
static void core_clock(lumi_boot *boot, const lumi_boot_env *env)
{
    uint32_t sws = get(env, RCC + CFGR) & SWS, hse, m, n;

    if (sws == 4u) {
        boot->core_clock = HSE;
    } else if (sws == 8u) {
        hse = get(env, RCC + PLLCFGR) & PLLSRC_HSE;
        m = get(env, RCC + PLLCFGR) & 0x3Fu;
        n = get(env, RCC + PLLCFGR) >> 6 & 0x1FFu;
        boot->core_clock = n * divide(hse ? HSE : HSI, m) / (((get(env, RCC + PLLCFGR) >> 16 & 3u) + 1u) * 2u);
    } else {
        boot->core_clock = HSI;
    }
    boot->core_clock >>= lumi_boot_ahb_shifts[get(env, RCC + CFGR) >> 4 & 0xFu];
}

int lumi_boot_clocks(lumi_boot *boot, const lumi_boot_env *env)
{
    if (boot == NULL || !usable(env) || env->hooks->tick == NULL)
        return LUMI_KEYS_INVALID;
    set(env, FLASH_ACR, 0x200u);
    set(env, FLASH_ACR, 0x400u);
    set(env, FLASH_ACR, 0x100u);
    put(env, SCB + AIRCR, 0x05FA0300u | (get(env, SCB + AIRCR) & 0xF8FFu));
    clock_update(boot, env);
    set(env, RCC + APB1ENR, 0x10000000u);
    (void)get(env, RCC + APB1ENR);
    set(env, PWR_CR, 0xC000u);
    (void)get(env, PWR_CR);
    if (hse_in_use(env)) {
        (void)get(env, RCC + CR);
        pll(env);
    } else if (hse_restart(env)) {
        pll(env);
    }
    overdrive(env);
    clock_config(boot, env);
    pllsai(env);
    core_clock(boot, env);
    return LUMI_KEYS_OK;
}

/* 0x080206D6: PA10 and PC6 inputs, PC7 an output; 11 when PC6 reads high
 * while PC7 is high and low after it goes low, else 11 for PA10 low and 7
 * for high. */
static uint8_t strap(const lumi_boot_env *env)
{
    uint32_t high, low;

    modify(env, GPIOA + MODER, 0x300000u, 0);
    modify(env, GPIOC + MODER, 0x3000u, 0);
    modify(env, GPIOC + MODER, 0xC000u, 0x4000u);
    put(env, GPIOC + BSRR, 0x80u);
    env->hooks->delay(env->hooks->context, 100);
    high = get(env, GPIOC + IDR);
    put(env, GPIOC + BSRR, 0x800000u);
    env->hooks->delay(env->hooks->context, 100);
    low = get(env, GPIOC + IDR);
    if (high & 0x40u && !(low & 0x40u))
        return 11;
    return get(env, GPIOA + IDR) & 0x400u ? 7 : 11;
}

int lumi_boot_board(lumi_boot *boot, const lumi_boot_env *env)
{
    unsigned int i;

    if (boot == NULL || !usable(env) || env->hooks->delay == NULL || env->hooks->rows_output == NULL ||
        env->sched == NULL || env->midi_in == NULL)
        return LUMI_KEYS_INVALID;
    set(env, RCC + AHB1ENR, 0x2060000Fu);
    LUMI_DIAG_MARK(0x40);
    LUMI_DIAG_WORD(LUMI_DIAG_REG(0xE0001004u));
    LUMI_DIAG_MARK(LUMI_DIAG_REG(0x40020410u) >> 6);
    set(env, RCC + APB1ENR, 0x0020000Cu);
    LUMI_DIAG_I2C(0x41);
    set(env, RCC + APB2ENR, 0x5700u);
    set(env, RCC + AHB1LPENR, 0x20000000u);
    modify(env, RCC + AHB1LPENR, 0x40000000u, 0);
    LUMI_DIAG_I2C(0x42);
    boot->board_variant = strap(env);
    LUMI_DIAG_I2C(0x43);
    /* SPI1 on PA5-7, OTG HS on PB14/15, I2C1 on PB6/7, PC0-2 analog. */
    modify(env, GPIOA + MODER, 0xFC00u, 0xA800u);
    modify(env, GPIOA + AFRL, 0xFFF00000u, 0x55500000u);
    modify(env, GPIOA + OSPEEDR, 0xFC00u, 0xA800u);
    modify(env, GPIOB + MODER, 0xF0000000u, 0xA0000000u);
    modify(env, GPIOB + AFRH, 0xFF000000u, 0xCC000000u);
    set(env, GPIOB + OSPEEDR, 0xF0000000u);
#ifdef LUMI_DEVICE
    {
        /* PB6 and PB7 become I2C1's in three writes, stock's six and five cycles from write to
         * write. The spacing is part of the behaviour: I2C1 reads BUSY from its clock's enable,
         * and these writes clear it on the device only when they come this close together; 30
         * cycles apart they leave it set and the LED start waits for ever (docs/C93C_BRINGUP.md,
         * diag-7 against diag-9). */
        volatile uint32_t *b = (volatile uint32_t *)GPIOB;
        uint32_t value;

        /* The clear and the set stay two instructions, as in stock: merged into one bit-field
         * insert the write comes a cycle sooner. */
        value = b[MODER / 4] & ~0xF000u;
        __asm__ volatile("" : "+r"(value));
        b[MODER / 4] = value | 0xA000u;
        value = b[AFRL / 4] & ~0xFF000000u;
        __asm__ volatile("" : "+r"(value));
        b[AFRL / 4] = value | 0x44000000u;
        b[OTYPER / 4] |= 0xC0u;
    }
#else
    modify(env, GPIOB + MODER, 0xF000u, 0xA000u);
    modify(env, GPIOB + AFRL, 0xFF000000u, 0x44000000u);
    set(env, GPIOB + OTYPER, 0xC0u);
#endif
    modify(env, GPIOB + OSPEEDR, 0xF000u, 0xA000u);
    LUMI_DIAG_I2C(0x44);
    set(env, GPIOC + MODER, 0x3Fu);
    env->hooks->rows_output(env->hooks->context);
    /* PA11 and PA15 outputs, PA8/9 and PC4/5 inputs, PA0-2 analog, PB12 input. */
    modify(env, GPIOA + MODER, 0xC00000u, 0x400000u);
    modify(env, GPIOA + MODER, 0xC0000000u, 0x40000000u);
    modify(env, GPIOA + MODER, 0xF0000u, 0);
    modify(env, GPIOC + MODER, 0xF00u, 0);
    set(env, GPIOA + MODER, 0x3Fu);
    modify(env, GPIOB + MODER, 0x3000000u, 0);
    env->sched->count = 0;
    put(env, SYSTICK + LOAD, boot->core_clock / 10000u / 8u - 1u);
    put(env, SYSTICK + VAL, 0);
    put(env, SYSTICK + CTRL, 2);
    set(env, SYSTICK + CTRL, 1);
    put_byte(env, SCB + SHPR3_SYSTICK, 0x70);
    env->midi_in->state71 = 0;
    for (i = 0; i < sizeof env->midi_in->settings; ++i)
        env->midi_in->settings[i] = 0;
    boot->past_settings = 0;
    LUMI_DIAG_I2C(0x45);
    return LUMI_KEYS_OK;
}

/* Stock 0x0802CA0E, as lumi_scan's. */
static void store(int32_t *word, int32_t value)
{
    __atomic_store_n(word, value, __ATOMIC_SEQ_CST);
}

int lumi_boot_late(const lumi_boot_env *env)
{
    /* Stock's channel table 0x08030D14, as lumi_scan's. */
    static const uint8_t channels[6] = {10, 11, 12, 0, 1, 2};
    uint32_t smpr[2] = {0, 0}; /* SMPR1 and SMPR2, on stock's stack */
    unsigned int i, first;
    lumi_scan *scan;

    if (!usable(env) || env->hooks->rows_output == NULL || env->hooks->heartbeat == NULL || env->sched == NULL ||
        env->scan == NULL || env->consumer == NULL || env->tasks == NULL)
        return LUMI_KEYS_INVALID;
    for (i = 0; i < LUMI_SCHED_BOOT_TASKS; ++i)
        if (env->tasks[i].task == NULL)
            return LUMI_KEYS_INVALID;
    if (env->sched->count > LUMI_SCHED_TASKS - LUMI_SCHED_BOOT_TASKS)
        return LUMI_KEYS_UNSUPPORTED;
    scan = env->scan;
    for (i = 0; i < LUMI_SENSOR_SAMPLES; ++i) {
        scan->frame.sample[0][i] = 0;
        scan->frame.sample[1][i] = 0xFFFF;
        scan->frame.sample[2][i] = 0;
        scan->reference[i] = 0;
    }
    for (i = 0; i < 3; ++i)
        env->consumer->reference[i] = 0;
    set(env, GPIOC + MODER, 0x3Fu);
    set(env, GPIOA + MODER, 0x3Fu);
    env->hooks->rows_output(env->hooks->context);
    put(env, GPIOC + BSRR, 0xFF000000u);
    /* ADCCLK PCLK2 / 4; sample time 5 for each channel. */
    modify(env, ADC_CCR, 0x30000u, 0x10000u);
    for (i = 0; i < sizeof channels; ++i) {
        if (channels[i] > 9)
            smpr[0] |= 5u << 3 * (channels[i] - 10);
        else
            smpr[1] |= 5u << 3 * channels[i];
    }
    if (smpr[0] != 0)
        put(env, ADC1 + SMPR1, smpr[0]);
    if (smpr[1] != 0)
        put(env, ADC1 + SMPR2, smpr[1]);
    set(env, ADC1 + ADC_CR1, 0x20u);
    put(env, NVIC_ICPR, 1u << ADC_IRQ);
    put_byte(env, NVIC_IPR + ADC_IRQ, 0x40);
    put(env, NVIC_ISER, 1u << ADC_IRQ);
    set(env, ADC1 + ADC_CR2, 1u);
    env->hooks->heartbeat(env->hooks->context);
    first = lumi_sched_register(env->sched, lumi_sched_boot_period[0], env->tasks[0].task, env->tasks[0].context);
    env->sched->direct[first] = 1;
    for (i = 1; i < LUMI_SCHED_BOOT_TASKS; ++i)
        (void)lumi_sched_register(env->sched, lumi_sched_boot_period[i], env->tasks[i].task, env->tasks[i].context);
    store(&scan->row, 0);
    store(&scan->channel, 0);
    store(&scan->sample, 0);
    store(&scan->phase, 0);
    store(&scan->startup, 0);
    env->consumer->ready = 0;
    modify(env, GPIOC + MODER, 0xCu, 0x4u);
    put(env, GPIOC + BSRR, 0x2u);
    modify(env, GPIOA + MODER, 0x3u, 0x1u);
    put(env, GPIOA + BSRR, 0x1u);
    modify(env, GPIOA + MODER, 0x30u, 0x10u);
    put(env, GPIOA + BSRR, 0x4u);
    modify(env, GPIOC + MODER, 0xFFFF0000u, 0);
    set(env, ADC1 + ADC_CR2, 0x40000000u);
    return LUMI_KEYS_OK;
}

static int callable(const lumi_boot_task *table, int32_t count)
{
    int32_t i;

    if (count > 0 && table == NULL)
        return 0;
    for (i = 0; i < count; ++i)
        if (table[i].task == NULL)
            return 0;
    return 1;
}

int lumi_boot_constructors(const lumi_boot_env *env)
{
    int32_t i;

    if (env == NULL || !callable(env->preinit, env->preinit_count) || !callable(env->init, env->init_count))
        return LUMI_KEYS_INVALID;
    for (i = 0; i < env->preinit_count; ++i)
        env->preinit[i].task(env->preinit[i].context);
    for (i = 0; i < env->init_count; ++i)
        env->init[i].task(env->init[i].context);
    return LUMI_KEYS_OK;
}

int lumi_boot_main_loop(const lumi_boot_env *env)
{
    if (env == NULL || env->hooks == NULL || env->hooks->wait == NULL || env->sched == NULL)
        return LUMI_KEYS_INVALID;
    /* Stock's passes would read past its tables. */
    if (env->sched->count > LUMI_SCHED_TASKS)
        return LUMI_KEYS_UNSUPPORTED;
#ifdef LUMI_DEVICE
    /* The device's wait is the WFI (stock 0x08021170) and never returns nonzero: the loop is
     * the test of any, the pass if it is set, and the WFI. */
    lumi_sched *sched = env->sched;

    for (;;) {
        /* LUMI_FIX_T10: a task marked during the pass runs in another pass at once; the wait
         * is entered only with no mark set. */
        if (sched->any) {
            do
                (void)lumi_sched_run_pending(sched);
            while (LUMI_FIX_T10 && sched->any);
        }
#if defined(LUMI_DIAG_SCHED)
        LUMI_DIAG_SCHED_COUNT(waits);
        if (sched->any) {
            lumi_diag_sched_wait();
            continue;
        }
#endif
        __asm__ volatile("wfi");
    }
#else
    do {
        (void)lumi_sched_run(env->sched);
        while (LUMI_FIX_T10 && env->sched->any)
            (void)lumi_sched_run_pending(env->sched);
    } while (env->hooks->wait(env->hooks->context) == 0);
    return LUMI_KEYS_OK;
#endif
}

/* The wait: a volatile counter loop, its test at the bottom, whose pass costs what the wait
 * was calibrated to (two nops, the counter's load, add and store, then its reload for the test). */
void lumi_boot_delay(void *context, uint32_t n)
{
    volatile uint32_t passes = n * 180u / 5u, pass = 0;

    (void)context;
    if (passes == 0)
        return;
    do {
#if defined(__arm__)
        __asm volatile("nop\n\tnop");
#endif
        pass = pass + 1;
    } while (pass < passes);
}
