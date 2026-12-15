/* Stock's key scan (docs/STM32_CONTRACT.md section 22). The ADC1
 * end-of-conversion interrupt (0x0802CA50) stores one sample per call, drives
 * the next row and sense line, and starts the next conversion. The first 48
 * samples are startup samples, for the consumer's references. After them each
 * frame of 3 phases x 48 samples (6 sense channels x 8 rows) goes to a 4-slot
 * ring that the 1 ms consumer reads.
 *
 * Every ADC and GPIO access goes through a bus at stock's addresses and in
 * stock's order. The counters are stock's atomic words: sequentially
 * consistent loads, stores and increments.
 *
 * Stock baseline (docs/STOCK_QUIRKS.md, T series):
 * - A startup sample of 15 or less is not stored; the count advances anyway.
 * - During startup the channel steps twice per sample: 0, 2, 4, 0, ...
 * - The switch to scanning resets the row pins twice (BSRR 0xFF000000).
 * - The producer index moves before the frame is copied into its slot.
 * - Boot fills the working frame's phase 1 with 0xFFFF; scanning overwrites
 *   it before the first frame is published.
 */
#ifndef LUMI_SCAN_H
#define LUMI_SCAN_H

#include "lumi_sensor.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_SCAN_RING 4

#define LUMI_SCAN_ADC_CR2 0x40012008u
#define LUMI_SCAN_ADC_SQR3 0x40012034u
#define LUMI_SCAN_ADC_DR 0x4001204Cu
#define LUMI_SCAN_GPIOA_MODER 0x40020000u
#define LUMI_SCAN_GPIOA_BSRR 0x40020018u
#define LUMI_SCAN_GPIOC_MODER 0x40020800u
#define LUMI_SCAN_GPIOC_BSRR 0x40020818u

/* Every register access the scan makes; all are 32-bit. */
typedef struct {
    void *context;
    uint32_t (*read)(void *context, uint32_t address);
    void (*write)(void *context, uint32_t address, uint32_t value);
} lumi_scan_bus;

/* Stock's scan state in its engine object (0x2000FC08), offsets as stock's up
 * to the ring. lumi_scan_eoc needs row 0..7, channel 0..5, sample 0..47,
 * phase 0..2 and startup at least 0, as scanning keeps them; out of these
 * stock reads or writes outside its state.
 */
typedef struct {
    lumi_sensor_frame frame;                 /* 0x2000FC08: the frame being scanned */
    int32_t row;                             /* 0x2000FD28 */
    int32_t channel;                         /* 0x2000FD2C: into stock's channel table */
    int32_t sample;                          /* 0x2000FD30: in the phase */
    int32_t phase;                           /* 0x2000FD34 */
    int32_t startup;                         /* 0x2000FD38: startup samples taken; 48 once scanning */
    volatile uint32_t consumer;              /* 0x2000FD3C: the consumer's slot */
    volatile uint32_t producer;              /* 0x2000FD40: the slot of the newest frame */
    lumi_sensor_frame ring[LUMI_SCAN_RING];  /* 0x2000FD44 */
    uint16_t reference[LUMI_SENSOR_SAMPLES]; /* 0x200101D0: the startup samples */
} lumi_scan;

/* Stock's state at its main loop. From the engine constructor (0x0802F684):
 * consumer 0 and producer 1, an empty ring. From boot (0x08020F0E,
 * 0x08021040): the frame's phases 0, 0xFFFF and 0, the startup samples and
 * the counters 0. The ring slots are 0, as stock's .bss.
 */
void lumi_scan_init(lumi_scan *scan);

/* Stock 0x0802A324: GPIOC pins 8..15, the rows, to outputs. Boot calls it too. */
void lumi_scan_rows_output(const lumi_scan_bus *bus);

/* Stock's ADC interrupt 0x0802CA50: one end of conversion. */
void lumi_scan_eoc(lumi_scan *scan, const lumi_scan_bus *bus);

#ifdef __cplusplus
}
#endif

#endif
