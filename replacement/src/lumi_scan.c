#include "lumi_scan.h"
#include "lumi_diag.h"
#ifdef LUMI_DEVICE
#include "lumi_application_state.h"
#endif

#include <stddef.h>

#include <stdint.h>

/* The scan's register accesses. On the device (LUMI_DEVICE) the bus is the registers
 * themselves, as stock's are, so they are made in place; elsewhere through the bus. */
#ifdef LUMI_DEVICE
#define BUS_READ(bus, address) ((void)(bus), *(volatile uint32_t *)(uintptr_t)(address))
#define BUS_WRITE(bus, address, value) ((void)(bus), *(volatile uint32_t *)(uintptr_t)(address) = (value))
#else
#define BUS_READ(bus, address) (bus)->read((bus)->context, address)
#define BUS_WRITE(bus, address, value) (bus)->write((bus)->context, address, value)
#endif

#define SCAN_SWSTART 0x40000000u
#define SCAN_ROWS_LOW 0xFF000000u  /* BSRR: reset pins 8..15 */
#define SCAN_ROWS_HIGH 0x0000FF00u /* BSRR: set pins 8..15 */
#define SCAN_SENSE 0x3Fu           /* MODER: pins 0..2 */
#define SCAN_SENSE_OUTPUT 0x15u
#define SCAN_SENSE_LOW 0x70000u /* BSRR: reset pins 0..2 */

/* Stock's channel table 0x08030D14: ADC channels 10..12 (PC0..PC2), then 0..2
 * (PA0..PA2).
 */
static const uint8_t channel_table[6] = {10, 11, 12, 0, 1, 2};
/* The GPIOC pin of rows 0..7 (stock 0x08028FA0). */
static const uint16_t row_pin[8] = {0x8000, 0x4000, 0x2000, 0x0400, 0x0800, 0x1000, 0x0200, 0x0100};

/* Stock 0x08025D18. */
static int32_t load(int32_t *word)
{
    return __atomic_load_n(word, __ATOMIC_SEQ_CST);
}

/* Stock 0x0802CA0E. */
static void store(int32_t *word, int32_t value)
{
    __atomic_store_n(word, value, __ATOMIC_SEQ_CST);
}

static void increment(int32_t *word)
{
    __atomic_fetch_add(word, 1, __ATOMIC_SEQ_CST);
}

/* Stock 0x0802CA1A: 1 and the counter 0 once it has reached the limit, else 0
 * and the counter one higher.
 */
static int step(int32_t *counter, int32_t limit)
{
    if (load(counter) >= limit) {
        store(counter, 0);
        return 1;
    }
    increment(counter);
    return 0;
}

/* Stock 0x08028FA0: in phase 1 every row high but the selected one, else every
 * row low but the selected one.
 */
static void drive_row(lumi_scan *scan, const lumi_scan_bus *bus)
{
    int high = load(&scan->phase) == 1;
    uint32_t row;

    BUS_WRITE(bus, LUMI_SCAN_GPIOC_BSRR, high ? SCAN_ROWS_HIGH : SCAN_ROWS_LOW);
    row = (uint32_t)load(&scan->row);
    if (row <= 7)
        BUS_WRITE(bus, LUMI_SCAN_GPIOC_BSRR, high ? (uint32_t)row_pin[row] << 16 : row_pin[row]);
}

/* Stock 0x08028F08: in phase 2 every sense line an output driven low but the
 * sampled one, else all of them analog inputs.
 */
static void drive_sense(lumi_scan *scan, const lumi_scan_bus *bus)
{
    int32_t phase = load(&scan->phase);
    uint32_t mode = BUS_READ(bus, LUMI_SCAN_GPIOC_MODER), channel, port;

    if (phase != 2) {
        BUS_WRITE(bus, LUMI_SCAN_GPIOC_MODER, mode | SCAN_SENSE);
        mode = BUS_READ(bus, LUMI_SCAN_GPIOA_MODER);
        BUS_WRITE(bus, LUMI_SCAN_GPIOA_MODER, mode | SCAN_SENSE);
        return;
    }
    BUS_WRITE(bus, LUMI_SCAN_GPIOC_MODER, (mode & ~SCAN_SENSE) | SCAN_SENSE_OUTPUT);
    BUS_WRITE(bus, LUMI_SCAN_GPIOC_BSRR, SCAN_SENSE_LOW);
    mode = BUS_READ(bus, LUMI_SCAN_GPIOA_MODER);
    BUS_WRITE(bus, LUMI_SCAN_GPIOA_MODER, (mode & ~SCAN_SENSE) | SCAN_SENSE_OUTPUT);
    BUS_WRITE(bus, LUMI_SCAN_GPIOA_BSRR, SCAN_SENSE_LOW);
    channel = (uint32_t)load(&scan->channel);
    if (channel > 5)
        return;
    port = channel < 3 ? LUMI_SCAN_GPIOC_MODER : LUMI_SCAN_GPIOA_MODER;
    mode = BUS_READ(bus, port);
    BUS_WRITE(bus, port, mode | 3u << 2 * (channel % 3));
}

/* Stock 0x0802CB08: the channel's conversion next, then start it. */
static void start(lumi_scan *scan, const lumi_scan_bus *bus)
{
    uint32_t control;

    BUS_WRITE(bus, LUMI_SCAN_ADC_SQR3, channel_table[load(&scan->channel)]);
    control = BUS_READ(bus, LUMI_SCAN_ADC_CR2);
    BUS_WRITE(bus, LUMI_SCAN_ADC_CR2, control | SCAN_SWSTART);
}

void lumi_scan_init(lumi_scan *scan)
{
    unsigned int i, phase, slot;

    for (i = 0; i < LUMI_SENSOR_SAMPLES; ++i) {
        for (phase = 0; phase < LUMI_SENSOR_PHASES; ++phase) {
            scan->frame.sample[phase][i] = phase == 1 ? 0xFFFF : 0;
            for (slot = 0; slot < LUMI_SCAN_RING; ++slot)
                scan->ring[slot].sample[phase][i] = 0;
        }
        scan->reference[i] = 0;
    }
    scan->row = 0;
    scan->channel = 0;
    scan->sample = 0;
    scan->phase = 0;
    scan->startup = 0;
    scan->consumer = 0;
    scan->producer = 1;
}

void lumi_scan_rows_output(const lumi_scan_bus *bus)
{
    uint32_t mode = BUS_READ(bus, LUMI_SCAN_GPIOC_MODER);

    BUS_WRITE(bus, LUMI_SCAN_GPIOC_MODER, (mode & 0xFFFFu) | 0x55550000u);
}

__attribute__((always_inline)) static inline void eoc(lumi_scan *scan, const lumi_scan_bus *bus)
{
    uint16_t value = (uint16_t)BUS_READ(bus, LUMI_SCAN_ADC_DR);
    lumi_sensor_frame copy;
    uint32_t slot;
    int32_t phase;

    if (load(&scan->startup) <= 47) {
        if (value > 15)
            scan->reference[load(&scan->startup)] = value;
        increment(&scan->startup);
        increment(&scan->channel);
        step(&scan->channel, 5);
        if (load(&scan->startup) <= 47) {
            start(scan, bus);
            return;
        }
        lumi_scan_rows_output(bus);
        BUS_WRITE(bus, LUMI_SCAN_GPIOC_BSRR, SCAN_ROWS_LOW);
        store(&scan->channel, 0);
        drive_row(scan, bus);
    } else {
        phase = load(&scan->phase);
        scan->frame.sample[phase][load(&scan->sample)] = value;
        if ((uint32_t)load(&scan->sample) + 1 <= 47) {
            increment(&scan->sample);
        } else {
            store(&scan->sample, 0);
            if (step(&scan->phase, 2)) {
                copy = scan->frame;
                slot = (scan->producer + 1) & 3;
                scan->producer = slot;
                scan->ring[slot] = copy;
                LUMI_DIAG_RAW_STAMP(slot);
                LUMI_DIAG_DROP(LUMI_DIAG_FRAMES);
                LUMI_DIAG_SCHED_COUNT(frames);
            }
        }
        if (step(&scan->channel, 5)) {
            step(&scan->row, 7);
            drive_row(scan, bus);
        }
    }
    drive_sense(scan, bus);
    start(scan, bus);
}

void lumi_scan_eoc(lumi_scan *scan, const lumi_scan_bus *bus)
{
    eoc(scan, bus);
}

#ifdef LUMI_DEVICE
/* The device's ADC interrupt (vector 34) is the conversion's code itself, on
 * the one static state, the data register read first; the registers are
 * accessed in place, so there is no bus (lumi_application.c has the handler
 * for every other build). */
void lumi_adc_interrupt(void)
{
    eoc(&lumi_state_scan, NULL);
}
#endif
