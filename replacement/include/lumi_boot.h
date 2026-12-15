/* Stock's start-up outside the modules' own parts (docs/STM32_CONTRACT.md
 * sections 2 and 3; rea/stm32-asm/boot-notes.md): the entry's FPU, RCC reset
 * and VTOR (lumi_boot_entry) and its .data and .bss set-up
 * (lumi_boot_memory); the clock bring-up after them (lumi_boot_clocks), with
 * stock 0x0802C868's SystemCoreClock
 * and 1 kHz SysTick inside it, and the board set-up after the constructor
 * (lumi_boot_board): peripheral clocks, the board strap, pins and the 10 kHz
 * SysTick; and the late set-up before the main loop (lumi_boot_late): the
 * scan and consumer RAM, the ADC and its interrupt, a heartbeat, the task
 * registrations, output pins and the first conversion. Between the clocks and
 * the board set-up, the walk of the constructor arrays
 * (lumi_boot_constructors); after the late set-up, the main loop around
 * lumi_sched_run (lumi_boot_main_loop).
 *
 * Stock baseline (docs/STOCK_QUIRKS.md, B series):
 * - The entry writes CPACR and VTOR twice.
 * - The .data copy and the .bss zeroing mark their first and last words
 *   first and hang when a mark is not overwritten as expected.
 * - Every clock wait gives up silently after its ticks and goes on; some
 *   timeouts skip the steps after them.
 * - The ticks are SysTick's: none pass unless an earlier set-up started it.
 * - 0x0802C868 shifts by a table that differs from the AHB prescaler's for
 *   HPRE 4 to 7.
 * - The board set-up zeroes the task count and lumi_midi_in's 0x71 state and
 *   settings, which .bss has already cleared, and one byte past the settings.
 * - The late set-up stores the ADC sample times over SMPR1 and SMPR2 rather
 *   than merging them, and leaves the rows inputs again after 0x0802A324 made
 *   them outputs.
 *
 * All waits read the tick through the hooks, each read once per test, as
 * stock reads the word 0x20010478. A NULL pointer: LUMI_KEYS_INVALID, nothing
 * done.
 */
#ifndef LUMI_BOOT_H
#define LUMI_BOOT_H

#include "lumi_consumer.h"
#include "lumi_keys.h"
#include "lumi_midi_in.h"
#include "lumi_scan.h"
#include "lumi_sched.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Stock flash 0x08030908 and 0x08031B1E: the right shifts by HPRE that the
 * bring-up's SystemCoreClock and 0x0802C868's use. */
#define LUMI_BOOT_AHB_SHIFTS 0x08030908u
#define LUMI_BOOT_SYSTICK_SHIFTS 0x08031B1Eu
#define LUMI_BOOT_SHIFTS_SIZE 16
extern const uint8_t lumi_boot_ahb_shifts[LUMI_BOOT_SHIFTS_SIZE];
extern const uint8_t lumi_boot_systick_shifts[LUMI_BOOT_SHIFTS_SIZE];

#define LUMI_BOOT_CORE_CLOCK 0x2000005Cu    /* SystemCoreClock (.data) */
#define LUMI_BOOT_TICK 0x20010478u          /* lumi_sched's tick */
#define LUMI_BOOT_BOARD_VARIANT 0x20000063u /* the strap byte (.data 7) */
#define LUMI_BOOT_PAST_SETTINGS 0x2000FA6Cu /* the byte after lumi_midi_in's settings */

/* Every register access: 32-bit, but the byte writes. */
typedef struct {
    void *context;
    uint32_t (*read)(void *context, uint32_t address);
    void (*write)(void *context, uint32_t address, uint32_t value);
    void (*write_byte)(void *context, uint32_t address, uint8_t value);
} lumi_boot_bus;

/* What stock calls that lives elsewhere. */
typedef struct {
    void *context;
    /* The word 0x20010478 at each read, which the SysTick handler counts up. */
    uint32_t (*tick)(void *context);
    /* Stock 0x080211C0 with its argument: lumi_boot_delay. */
    void (*delay)(void *context, uint32_t n);
    /* Stock 0x0802A324: lumi_scan_rows_output on the scan's bus. */
    void (*rows_output)(void *context);
    /* Stock 0x08029130, task 8's function: lumi_periodic_heartbeat. */
    void (*heartbeat)(void *context);
    /* The main loop's WFI (0x08021170). Nonzero ends lumi_boot_main_loop,
     * which stock's never does: the device's returns 0. */
    int (*wait)(void *context);
    /* Stock's b . at address (0x0802028C or 0x080202C0) when a .data or .bss
     * check fails: the device's never returns. */
    void (*hang)(void *context, uint32_t address);
} lumi_boot_hooks;

/* A task stock's late set-up registers, as lumi_sched runs it, or a
 * constructor. */
typedef struct {
    lumi_sched_task task;
    void *context;
} lumi_boot_task;

typedef struct {
    uint32_t core_clock;   /* 0x2000005C */
    uint8_t board_variant; /* 0x20000063: the strap, 7 or 11 */
    uint8_t past_settings; /* 0x2000FA6C: no code but the board set-up's uses it */
} lumi_boot;

/* A .data copy entry (stock's table at 0x08021194, 12 bytes each): the words
 * of start..end from source on. */
typedef struct {
    uint32_t source, start, end;
} lumi_boot_copy;

/* A .bss zero entry (stock's table at 0x080211AC, 8 bytes each). */
typedef struct {
    uint32_t start, end;
} lumi_boot_zero;

/* Stock's .data and .bss set-up: its tables (.data 0x08033748 to
 * 0x20000000..0x2000021C, then an empty entry; .bss 0x20000220..0x200127B0,
 * then an empty entry) and the words each part marks and checks (literals
 * 0x08020480, 0x08020484, 0x080204A4 and 0x080204A8). */
typedef struct {
    const lumi_boot_copy *copy;
    uint32_t copy_count;
    const lumi_boot_zero *zero;
    uint32_t zero_count;
    uint32_t data_first, data_last; /* 0x20000000, 0x20000218 */
    uint32_t bss_first, bss_last;   /* 0x20000220, 0x200127AC */
} lumi_boot_layout;

/* What stock reads and changes besides its own state. Each function needs
 * what it uses: lumi_boot_entry the bus; lumi_boot_memory the bus, hang and
 * layout; lumi_boot_clocks the bus and the tick; lumi_boot_board the
 * bus, delay, rows_output, sched and midi_in; lumi_boot_late the bus,
 * rows_output, heartbeat, sched, scan, consumer and every task;
 * lumi_boot_constructors each preinit and init entry; lumi_boot_main_loop
 * wait and sched. */
typedef struct {
    const lumi_boot_bus *bus;
    const lumi_boot_hooks *hooks;
    lumi_sched *sched;           /* its count, 0x20006785, and its tables */
    lumi_midi_in *midi_in;       /* its state71 and settings, 0x2000FA5A.. */
    lumi_scan *scan;             /* its frame, counters and reference */
    lumi_consumer *consumer;     /* its reference and ready */
    const lumi_boot_task *tasks; /* LUMI_SCHED_BOOT_TASKS, in lumi_sched_boot_period's order */
    /* Stock's preinit and init arrays (bounds at 0x08020930 and 0x08020938:
     * none, then 0x0802EA8C) and their lengths, signed as stock compares
     * them: none at or below 0. */
    const lumi_boot_task *preinit;
    int32_t preinit_count;
    const lumi_boot_task *init;
    int32_t init_count;
    const lumi_boot_layout *layout;
} lumi_boot_env;

/* Stock's state before main: the .data of SystemCoreClock, 16 MHz, and of
 * the strap byte, 7. */
void lumi_boot_init(lumi_boot *boot);

/* Stock start-up 0x08020218..0x08020274 after its push: CPACR's FPU access;
 * the RCC reset (HSION on, CFGR 0, HSEON, CSSON and PLLON off, PLLCFGR
 * 0x24003010, HSEBYP off, CIR 0); VTOR 0x08000000, then 0x08020000; CPACR's
 * FPU access again. */
int lumi_boot_entry(const lumi_boot_env *env);

/* Stock start-up 0x08020274..0x080202D4: 0xCADEBABA into the layout's first
 * and last .data words; each copy entry's words, a source read and then the
 * target written; the first .data word checked for 0x12345678, then the last
 * for 0x98765432. Then 0xCADEBABA into the .bss words, each zero entry's
 * words, and both checked for 0. A failed check calls hang with its b .
 * (0x0802028C, 0x080202C0), and nothing after it runs. */
int lumi_boot_memory(const lumi_boot_env *env);
/* The same on the device, where the bus's words are plain memory: the .data copy and .bss clear
 * are word loops on it, not calls of the bus per word. Same order, same words, same checks. */
int lumi_boot_memory_direct(const lumi_boot_env *env);

/* Stock start-up 0x080202D4..0x0802068A: HAL_Init's flash caches and
 * PRIGROUP, a 1 kHz SysTick, power, HSE, the PLL, overdrive, the switch to
 * the PLL with its prescalers and a second 1 kHz SysTick, PLLSAI, and
 * SystemCoreClock. */
int lumi_boot_clocks(lumi_boot *boot, const lumi_boot_env *env);

/* Stock start-up 0x080206A4..0x08020826 (and its strap tail 0x080208BC):
 * the GPIO, DMA, USB, timer, I2C, ADC, SPI and SYSCFG clocks; the strap
 * (PC6 following PC7 gives 11, else PA10 low 11 and high 7); the pins, with
 * 0x0802A324 between them; the task count; a 10 kHz SysTick from
 * SystemCoreClock; the MIDI-in bytes. */
int lumi_boot_board(lumi_boot *boot, const lumi_boot_env *env);

/* Stock start-up 0x08020F0E..0x080210B8: the scan's frame phases and
 * reference and the consumer's reference; PC0-2 and PA0-2 analog again and
 * 0x0802A324 again, then the rows low; the ADC clock, the sample times
 * stored over SMPR1 and SMPR2, the end-of-conversion interrupt (IRQ 18,
 * priority 0x40), ADON; one heartbeat; the nine registrations, the first
 * direct; the scan counters and the consumer's ready; PC1, PA0 and PA2
 * outputs, high; the rows inputs; SWSTART. Before any of it,
 * LUMI_KEYS_UNSUPPORTED when the nine tasks do not fit after sched's count:
 * stock 0x08021360 checks no capacity. */
int lumi_boot_late(const lumi_boot_env *env);

/* Stock start-up 0x0802068A..0x080206A4 and its bodies 0x080208A8..
 * 0x080208BC: each preinit entry's function, then each init entry's, in
 * order. */
int lumi_boot_constructors(const lumi_boot_env *env);

/* Stock's main loop 0x08021140..0x08021174, entered at 0x080210B4:
 * lumi_sched_run's pass, then the wait, again until the wait returns
 * nonzero (stock: for ever). LUMI_KEYS_UNSUPPORTED with more tasks than
 * LUMI_SCHED_TASKS, where stock's passes read past its tables. */
int lumi_boot_main_loop(const lumi_boot_env *env);

/* Stock 0x080211C0: n * 180 / 5 passes (32-bit) of a loop with two NOPs,
 * about n microseconds at 180 MHz; no other effect. context is unused. */
void lumi_boot_delay(void *context, uint32_t n);

#ifdef __cplusplus
}
#endif

#endif
