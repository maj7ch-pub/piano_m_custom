#include "lumi_scan.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>

typedef struct {
    int write;
    uint32_t address, value;
} access;

static lumi_scan scan;
static access accesses[64];
static unsigned int access_count;
static uint32_t adc_dr, adc_cr2, adc_sqr3, gpioa_moder, gpioa_bsrr, gpioc_moder, gpioc_bsrr;

static uint32_t *reg(uint32_t address)
{
    switch (address) {
    case LUMI_SCAN_ADC_DR:
        return &adc_dr;
    case LUMI_SCAN_ADC_CR2:
        return &adc_cr2;
    case LUMI_SCAN_ADC_SQR3:
        return &adc_sqr3;
    case LUMI_SCAN_GPIOA_MODER:
        return &gpioa_moder;
    case LUMI_SCAN_GPIOA_BSRR:
        return &gpioa_bsrr;
    case LUMI_SCAN_GPIOC_MODER:
        return &gpioc_moder;
    case LUMI_SCAN_GPIOC_BSRR:
        return &gpioc_bsrr;
    }
    assert(!"unexpected scan register");
    return NULL;
}

static void note(int write, uint32_t address, uint32_t value)
{
    assert(access_count < 64);
    accesses[access_count].write = write;
    accesses[access_count].address = address;
    accesses[access_count].value = value;
    ++access_count;
}

static uint32_t bus_read(void *context, uint32_t address)
{
    (void)context;
    note(0, address, 0);
    return *reg(address);
}

static void bus_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    note(1, address, value);
    *reg(address) = value;
}

static const lumi_scan_bus bus = {NULL, bus_read, bus_write};

static void eoc(uint32_t value)
{
    adc_dr = value;
    access_count = 0;
    lumi_scan_eoc(&scan, &bus);
}

static void expect(unsigned int i, int write, uint32_t address, uint32_t value)
{
    assert(i < access_count);
    assert(accesses[i].write == write && accesses[i].address == address);
    if (write)
        assert(accesses[i].value == value);
}

/* The tail of every end of conversion: SQR3, then SWSTART. */
static void expect_start(unsigned int i, uint32_t channel)
{
    expect(i, 1, LUMI_SCAN_ADC_SQR3, channel);
    expect(i + 1, 0, LUMI_SCAN_ADC_CR2, 0);
    expect(i + 2, 1, LUMI_SCAN_ADC_CR2, adc_cr2);
    assert(adc_cr2 & 0x40000000u);
    assert(access_count == i + 3);
}

static void boot(void)
{
    lumi_scan_init(&scan);
    adc_cr2 = 1;
    gpioa_moder = 0xA8000000u;
    gpioc_moder = 0x0000FFC0u;
}

static void startup(void)
{
    unsigned int i;

    for (i = 0; i < 48; ++i)
        eoc(100 + i);
    assert(scan.startup == 48);
}

static void test_init(void)
{
    unsigned int i;

    boot();
    for (i = 0; i < LUMI_SENSOR_SAMPLES; ++i) {
        assert(scan.frame.sample[0][i] == 0 && scan.frame.sample[1][i] == 0xFFFF && scan.frame.sample[2][i] == 0);
        assert(scan.reference[i] == 0 && scan.ring[3].sample[2][i] == 0);
    }
    assert(scan.consumer == 0 && scan.producer == 1);
    assert(!scan.row && !scan.channel && !scan.sample && !scan.phase && !scan.startup);
}

static void test_startup(void)
{
    static const uint8_t channel[3] = {12, 1, 10}; /* channels 2, 4, 0 */
    unsigned int i;
    uint32_t mode;

    boot();
    eoc(0xABCD0012u);
    assert(scan.reference[0] == 0x12 && scan.startup == 1 && scan.channel == 2);
    expect(0, 0, LUMI_SCAN_ADC_DR, 0);
    expect_start(1, channel[0]);
    eoc(15);
    assert(scan.reference[1] == 0 && scan.startup == 2 && scan.channel == 4);
    expect_start(1, channel[1]);
    for (i = 2; i < 47; ++i) {
        eoc(100 + i);
        assert(scan.reference[i] == 100 + i);
        expect_start(1, channel[i % 3]);
    }
    mode = gpioc_moder;
    eoc(147);
    assert(scan.startup == 48 && scan.channel == 0 && scan.row == 0);
    expect(1, 0, LUMI_SCAN_GPIOC_MODER, 0);
    expect(2, 1, LUMI_SCAN_GPIOC_MODER, (mode & 0xFFFFu) | 0x55550000u);
    expect(3, 1, LUMI_SCAN_GPIOC_BSRR, 0xFF000000u);
    expect(4, 1, LUMI_SCAN_GPIOC_BSRR, 0xFF000000u);
    expect(5, 1, LUMI_SCAN_GPIOC_BSRR, 0x8000u);
    expect(6, 0, LUMI_SCAN_GPIOC_MODER, 0);
    expect(7, 1, LUMI_SCAN_GPIOC_MODER, 0x5555FFFFu);
    expect(8, 0, LUMI_SCAN_GPIOA_MODER, 0);
    expect(9, 1, LUMI_SCAN_GPIOA_MODER, 0xA800003Fu);
    expect_start(10, 10);
}

static void test_frame(void)
{
    unsigned int k;

    boot();
    startup();
    for (k = 0; k < 144; ++k) {
        eoc(0x10000u | (1000 + k));
        if (k == 47) {
            /* The phase 1 rows: all high, then row 0 low. */
            expect(1, 1, LUMI_SCAN_GPIOC_BSRR, 0xFF00u);
            expect(2, 1, LUMI_SCAN_GPIOC_BSRR, 0x80000000u);
        } else if (k == 96) {
            /* Phase 2, channel 1: every sense line low, then PC1 analog. */
            expect(1, 0, LUMI_SCAN_GPIOC_MODER, 0);
            expect(2, 1, LUMI_SCAN_GPIOC_MODER, 0x5555FFD5u);
            expect(3, 1, LUMI_SCAN_GPIOC_BSRR, 0x70000u);
            expect(4, 0, LUMI_SCAN_GPIOA_MODER, 0);
            expect(5, 1, LUMI_SCAN_GPIOA_MODER, 0xA8000015u);
            expect(6, 1, LUMI_SCAN_GPIOA_BSRR, 0x70000u);
            expect(7, 0, LUMI_SCAN_GPIOC_MODER, 0);
            expect(8, 1, LUMI_SCAN_GPIOC_MODER, 0x5555FFDDu);
            expect_start(9, 11);
        }
        assert(scan.producer == (k == 143 ? 2u : 1u));
    }
    for (k = 0; k < 144; ++k)
        assert(scan.ring[2].sample[k / 48][k % 48] == 1000 + k);
    assert(!scan.row && !scan.channel && !scan.sample && !scan.phase);
}

static void test_ring_order(void)
{
    static const uint32_t slots[5] = {2, 3, 0, 1, 2};
    unsigned int frame, k;

    boot();
    startup();
    for (frame = 0; frame < 5; ++frame) {
        for (k = 0; k < 144; ++k)
            eoc(frame * 144 + k);
        assert(scan.producer == slots[frame]);
        assert(scan.ring[slots[frame]].sample[0][0] == frame * 144);
    }
    assert(scan.consumer == 0);
}

int main(void)
{
    test_init();
    test_startup();
    test_frame();
    test_ring_order();
    puts("lumi_scan: ok");
    return 0;
}
