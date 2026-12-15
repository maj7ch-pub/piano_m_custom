#include "lumi_nordic.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SPI1 0x40013000u
#define SPI2 0x40003800u
#define LIFCR 0x40026408u
#define HIFCR 0x4002640Cu
#define S0 0x40026410u
#define S2 0x40026440u
#define S3 0x40026458u
#define S5 0x40026488u
#define PR 0x40013C14u
#define GPIOB_IDR 0x40020410u

/* The register model: memory, but SPI SR and the select port's IDR read from
 * scripts (then 0 and idr), EXTI PR reads pr and keeps nothing written. */
typedef struct {
    char kind;
    uint32_t address, value;
} access;

static access trace[512];
static unsigned int traced;
static uint32_t addresses[64], values[64];
static unsigned int registers;
static uint32_t spi, idr_address, idr, pr;
static const uint32_t *sr_script, *idr_script;
static unsigned int sr_count, sr_next, idr_count, idr_next;

static uint32_t *reg(uint32_t address)
{
    unsigned int i;

    for (i = 0; i < registers; ++i)
        if (addresses[i] == address)
            return &values[i];
    assert(registers < sizeof addresses / sizeof addresses[0]);
    addresses[registers] = address;
    values[registers] = 0;
    return &values[registers++];
}

static void record(char kind, uint32_t address, uint32_t value)
{
    assert(traced < sizeof trace / sizeof trace[0]);
    trace[traced].kind = kind;
    trace[traced].address = address;
    trace[traced].value = value;
    ++traced;
}

static uint32_t model_read(void *context, uint32_t address)
{
    uint32_t value;

    (void)context;
    if (address == spi + 8u)
        value = sr_next < sr_count ? sr_script[sr_next++] : 0;
    else if (address == idr_address)
        value = idr_next < idr_count ? idr_script[idr_next++] : idr;
    else if (address == PR)
        value = pr;
    else
        value = *reg(address);
    record('r', address, value);
    return value;
}

static void model_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    record('w', address, value);
    if (address != PR)
        *reg(address) = value;
}

static void model_write_byte(void *context, uint32_t address, uint8_t value)
{
    (void)context;
    record('b', address, value);
}

static const lumi_nordic_bus bus = {NULL, model_read, model_write, model_write_byte};
static const lumi_nordic_env env = {LUMI_NORDIC_ADDRESS, &bus};

static void reset(void)
{
    traced = registers = 0;
    spi = SPI1;
    idr_address = GPIOB_IDR;
    idr = 0x1000u;
    pr = 0;
    sr_script = idr_script = NULL;
    sr_count = sr_next = idr_count = idr_next = 0;
}

static void expect(const access *want, unsigned int count)
{
    unsigned int i;

    for (i = 0; i < count && i < traced; ++i)
        if (trace[i].kind != want[i].kind || trace[i].address != want[i].address || trace[i].value != want[i].value)
            fprintf(stderr, "access %u: %c %08X %08X, want %c %08X %08X\n", i, trace[i].kind,
                    (unsigned int)trace[i].address, (unsigned int)trace[i].value, want[i].kind,
                    (unsigned int)want[i].address, (unsigned int)want[i].value);
    if (traced != count)
        fprintf(stderr, "%u accesses, want %u\n", traced, count);
    assert(traced == count);
    for (i = 0; i < count; ++i)
        assert(trace[i].kind == want[i].kind && trace[i].address == want[i].address &&
               trace[i].value == want[i].value);
}

static int seen(char kind, uint32_t address, uint32_t value)
{
    unsigned int i;

    for (i = 0; i < traced; ++i)
        if (trace[i].kind == kind && trace[i].address == address && trace[i].value == value)
            return 1;
    return 0;
}

static uint32_t load32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void store32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

/* Stock's block after main's link part, the trace cleared. */
static void started(lumi_nordic *n)
{
    lumi_nordic_init(n);
    reset();
    assert(lumi_nordic_start(n, &env) == LUMI_KEYS_OK);
    traced = 0;
}

static void test_init(void)
{
    static const uint8_t data[0x34] = {
        0x00, 0x30, 0x01, 0x40, 0x4C, 0x0A, 0x00, 0x20, 0x58, 0x0A, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00,
        0x61, 0x90, 0x02, 0x08, 0x00, 0x64, 0x02, 0x40, 0x03, 0x00, 0x00, 0x00, 0x58, 0x64, 0x02, 0x40,
        0x10, 0x64, 0x02, 0x40, 0x04, 0xFF, 0x00, 0x00, 0x00, 0x04, 0x02, 0x40, 0x00, 0x00, 0x00, 0x00,
        0x0C, 0x00, 0x00, 0x00,
    };
    static lumi_nordic n;
    unsigned int i;

    memset(&n, 0xA5, sizeof n);
    lumi_nordic_init(&n);
    assert(memcmp(n.block, data, sizeof data) == 0);
    for (i = sizeof data; i < LUMI_NORDIC_BLOCK_SIZE; ++i)
        assert(n.block[i] == 0);
    for (i = 0; i < 2; ++i)
        assert(n.rings[i].buffer == NULL && n.rings[i].size == 0 && n.rings[i].read == 0 && n.rings[i].write == 0);
    for (i = 0; i < LUMI_NORDIC_RING; ++i)
        assert(n.buffers[0][i] == 0 && n.buffers[1][i] == 0);
    assert(lumi_nordic_irqs[0] == 6 && lumi_nordic_irqs[4] == 10 && lumi_nordic_irqs[5] == 23 &&
           lumi_nordic_irqs[9] == 23);
    lumi_nordic_init(NULL);
}

static void test_start(void)
{
    static const uint32_t sr[] = {0x80, 0x80, 0, 0x40, 0x40, 0x40, 0};
    static const uint32_t low[] = {0, 0, 0, 0};
    static const access want[] = {
        {'r', 0x40013814u, 0}, {'w', 0x40013814u, 0}, {'r', 0x40013814u, 0}, {'w', 0x40013814u, 1},
        {'r', 0x40013C00u, 0}, {'w', 0x40013C00u, 0x1000}, {'r', 0x40013C08u, 0}, {'w', 0x40013C08u, 0x1000},
        {'r', 0x40013C0Cu, 0}, {'w', 0x40013C0Cu, 0x1000},
        {'w', 0xE000E284u, 0x100}, {'b', 0xE000E428u, 0x10}, {'w', 0xE000E104u, 0x100},
        {'w', SPI1, 0x301}, {'w', SPI1 + 4u, 3},
        {'r', SPI1 + 8u, 0x80}, {'r', SPI1 + 0xCu, 0}, {'r', SPI1 + 8u, 0x80}, {'r', SPI1 + 0xCu, 0},
        {'r', SPI1 + 8u, 0},
        {'w', S3, 0x07800400u}, {'w', S0, 0x07800400u}, {'w', S0 + 0x14u, 7}, {'w', S3 + 0x14u, 7},
        {'w', S0 + 8u, SPI1 + 0xCu}, {'w', S3 + 8u, SPI1 + 0xCu},
        {'w', S3 + 0xCu, 0x2000009Cu}, {'w', S3 + 4u, 64}, {'r', S3, 0x07800400u}, {'w', S3, 0x07830440u},
        {'w', S0 + 0xCu, 0x200000DCu}, {'w', S0 + 0x10u, 0x2000011Cu}, {'w', S0 + 4u, 64},
        {'r', S0, 0x07800400u}, {'w', S0, 0x07800401u}, {'r', S3, 0x07830440u}, {'w', S3, 0x07830441u},
        {'r', SPI1 + 8u, 0x40}, {'r', SPI1 + 0xCu, 0}, {'r', SPI1 + 8u, 0x40}, {'r', SPI1 + 0xCu, 0},
        {'r', SPI1 + 8u, 0x40}, {'r', SPI1 + 0xCu, 0}, {'r', SPI1 + 8u, 0},
        {'r', GPIOB_IDR, 0}, {'r', GPIOB_IDR, 0}, {'r', GPIOB_IDR, 0}, {'r', GPIOB_IDR, 0},
        {'r', GPIOB_IDR, 0x1000}, {'r', SPI1, 0x301}, {'w', SPI1, 0x341},
    };
    static lumi_nordic n;
    unsigned int i;

    lumi_nordic_init(&n);
    reset();
    sr_script = sr;
    sr_count = sizeof sr / sizeof sr[0];
    idr_script = low;
    idr_count = sizeof low / sizeof low[0];
    assert(lumi_nordic_start(&n, &env) == LUMI_KEYS_OK);
    expect(want, sizeof want / sizeof want[0]);
    assert(n.block[LUMI_NORDIC_ENABLED] == 1);
    for (i = 0; i < 2; ++i)
        assert(n.rings[i].buffer == n.buffers[i] && n.rings[i].size == LUMI_NORDIC_RING && n.rings[i].read == 0 &&
               n.rings[i].write == 0);
    for (i = 0; i < LUMI_NORDIC_TRANSFER; ++i)
        assert(n.block[LUMI_NORDIC_TX_BUFFER + i] == 0 && n.block[LUMI_NORDIC_RX_BUFFER + i] == 0xFF &&
               n.block[LUMI_NORDIC_SPARE + i] == 0xFF);
}

/* Port code, EXTICR word, IRQ and channel for other block values. */
static void test_start_ports(void)
{
    static lumi_nordic n;

    lumi_nordic_init(&n);
    reset();
    store32(n.block + LUMI_NORDIC_PORT, 0x40020800u); /* GPIOC: 2 */
    n.block[LUMI_NORDIC_PIN] = 3;
    n.block[LUMI_NORDIC_CHANNEL] = 0x7F;
    n.block[LUMI_NORDIC_FILLER] = 0x5A;
    idr_address = 0x40020810u;
    idr = 0x8;
    *reg(0x40013808u) = 0xFFFF;
    assert(lumi_nordic_start(&n, &env) == LUMI_KEYS_OK);
    assert(seen('w', 0x40013808u, 0x0FFF) && seen('w', 0x40013808u, 0x2FFF));
    assert(seen('w', 0x40013C00u, 0x8) && seen('w', 0x40013C0Cu, 0x8));
    assert(seen('w', 0xE000E280u, 0x200) && seen('b', 0xE000E409u, 0x10) && seen('w', 0xE000E100u, 0x200));
    assert(seen('w', S3, 0xFF800400u) && seen('w', S0, 0xFF800400u));
    assert(n.block[LUMI_NORDIC_RX_BUFFER] == 0x5A && n.block[LUMI_NORDIC_SPARE + 63] == 0x5A);

    lumi_nordic_init(&n);
    reset();
    store32(n.block + LUMI_NORDIC_PORT, 0x40020C00u); /* GPIOD: 3 */
    n.block[LUMI_NORDIC_PIN] = 9;
    idr_address = 0x40020C10u;
    idr = 0x200;
    assert(lumi_nordic_start(&n, &env) == LUMI_KEYS_OK);
    assert(seen('w', 0x40013810u, 0x30));
    assert(seen('w', 0xE000E280u, 0x800000) && seen('b', 0xE000E417u, 0x10) && seen('w', 0xE000E100u, 0x800000));

    lumi_nordic_init(&n);
    reset();
    store32(n.block + LUMI_NORDIC_PORT, 0x40020000u); /* GPIOA: 0 */
    n.block[LUMI_NORDIC_PIN] = 5;
    idr_address = 0x40020010u;
    idr = 0x20;
    *reg(0x4001380Cu) = 0xFFFF;
    assert(lumi_nordic_start(&n, &env) == LUMI_KEYS_OK);
    assert(seen('w', 0x4001380Cu, 0xFF0F) && !seen('w', 0x4001380Cu, 0xFF1F));
    assert(seen('b', 0xE000E417u, 0x10));
}

static void test_select(void)
{
    static const access low[] = {
        {'r', PR, 0x1000}, {'w', PR, 0x1000}, {'r', GPIOB_IDR, 0}, {'r', SPI1, 0x341}, {'w', SPI1, 0x241},
    };
    static const access high[] = {
        {'r', PR, 0x1000}, {'w', PR, 0x1000}, {'r', GPIOB_IDR, 0x1000}, {'r', SPI1, 0x241}, {'w', SPI1, 0x341},
        {'r', LIFCR, 0}, {'w', LIFCR, 0x0F400000u}, {'r', LIFCR, 0x0F400000u}, {'w', LIFCR, 0x0F40003Du},
    };
    static const access far[] = {
        {'r', PR, 0}, {'w', PR, 0}, {'r', GPIOB_IDR, 0xFFFFFFFFu}, {'r', SPI1, 0x341}, {'w', SPI1, 0x241},
    };
    static lumi_nordic n;

    lumi_nordic_init(&n);
    reset();
    pr = 0x1001; /* another line pending too */
    assert(lumi_nordic_select(&n, &env) == LUMI_KEYS_OK);
    assert(traced == 1 && trace[0].address == PR);

    reset();
    pr = 0x1000;
    idr = 0;
    *reg(SPI1) = 0x341;
    assert(lumi_nordic_select(&n, &env) == LUMI_KEYS_OK);
    expect(low, sizeof low / sizeof low[0]);

    /* Rising: the re-arm, which only clears flags while not enabled. */
    traced = 0;
    idr = 0x1000;
    assert(lumi_nordic_select(&n, &env) == LUMI_KEYS_OK);
    expect(high, sizeof high / sizeof high[0]);

    /* Pin 40: the bit is 0, so PR 0 matches and the level is always low. */
    reset();
    n.block[LUMI_NORDIC_PIN] = 40;
    idr = 0xFFFFFFFFu;
    *reg(SPI1) = 0x341;
    assert(lumi_nordic_select(&n, &env) == LUMI_KEYS_OK);
    expect(far, sizeof far / sizeof far[0]);
}

static void test_rearm(void)
{
    static const uint32_t overrun[] = {0x40, 0};
    static const access want[] = {
        {'r', LIFCR, 0}, {'w', LIFCR, 0x0F400000u}, {'r', LIFCR, 0x0F400000u}, {'w', LIFCR, 0x0F40003Du},
        {'r', SPI1 + 4u, 3}, {'w', SPI1 + 4u, 1}, {'r', SPI1 + 4u, 1}, {'w', SPI1 + 4u, 0},
        {'r', S3, 0x07830441u}, {'w', S3, 0x07830440u}, {'r', S0, 0x07800401u}, {'w', S0, 0x07800400u},
        {'r', SPI1 + 8u, 0x40}, {'r', SPI1 + 0xCu, 0}, {'r', SPI1 + 8u, 0},
        {'w', S0 + 4u, 64}, {'w', S3 + 4u, 64},
        {'r', S0, 0x07800400u}, {'w', S0, 0x07800401u}, {'r', S3, 0x07830440u}, {'w', S3, 0x07830441u},
        {'r', SPI1 + 4u, 0}, {'w', SPI1 + 4u, 1}, {'r', SPI1 + 4u, 1}, {'w', SPI1 + 4u, 3},
    };
    static lumi_nordic n;
    uint8_t out[100];
    unsigned int i;

    started(&n);
    for (i = 0; i < LUMI_NORDIC_TRANSFER; ++i)
        n.block[LUMI_NORDIC_RX_BUFFER + i] = i < 5 ? (uint8_t)(i + 1) : i == 5 ? 0xFF : 7;
    for (i = 0; i < sizeof out; ++i)
        out[i] = (uint8_t)(0x10 + i);
    lumi_queue_append(&n.rings[0], out, 10);
    sr_script = overrun;
    sr_count = 2;
    assert(lumi_nordic_dma(&n, &env) == LUMI_KEYS_OK);
    expect(want, sizeof want / sizeof want[0]);
    assert(n.rings[1].write == 5 && memcmp(n.buffers[1], "\1\2\3\4\5", 5) == 0);
    assert(n.rings[0].read == 8 && memcmp(n.block + LUMI_NORDIC_TX_BUFFER, out, 8) == 0);
    for (i = 8; i < LUMI_NORDIC_TRANSFER; ++i)
        assert(n.block[LUMI_NORDIC_TX_BUFFER + i] == 0xFF);

    /* Input starting with the filler: none. Two output bytes, under the unit:
     * none, all filler. */
    n.block[LUMI_NORDIC_RX_BUFFER] = 0xFF;
    assert(lumi_nordic_dma(&n, &env) == LUMI_KEYS_OK);
    assert(n.rings[1].write == 5 && n.rings[0].read == 8 && n.block[LUMI_NORDIC_TX_BUFFER] == 0xFF);

    /* No filler: all 64. 102 output bytes: 64. */
    memset(n.block + LUMI_NORDIC_RX_BUFFER, 0x22, LUMI_NORDIC_TRANSFER);
    lumi_queue_append(&n.rings[0], out, 100);
    assert(lumi_nordic_dma(&n, &env) == LUMI_KEYS_OK);
    assert(n.rings[1].write == 69 && n.buffers[1][68] == 0x22 && n.rings[0].read == 72);
    assert(n.block[LUMI_NORDIC_TX_BUFFER] == 0x18 && n.block[LUMI_NORDIC_TX_BUFFER + 1] == 0x19 &&
           n.block[LUMI_NORDIC_TX_BUFFER + 63] == out[61]);

    /* 38 left, whole words: 36; the input is the same 64 bytes again. */
    assert(lumi_nordic_dma(&n, &env) == LUMI_KEYS_OK);
    assert(n.rings[1].write == 133 && n.rings[0].read == 108 && n.block[LUMI_NORDIC_TX_BUFFER + 35] == out[97] &&
           n.block[LUMI_NORDIC_TX_BUFFER + 36] == 0xFF);
}

static void test_rearm_unit(void)
{
    static lumi_nordic n;
    uint8_t out[100] = {0};

    /* Unit 0: two bytes round down to none. */
    started(&n);
    n.block[LUMI_NORDIC_UNIT] = 0;
    n.block[LUMI_NORDIC_RX_BUFFER] = 0xFF;
    lumi_queue_append(&n.rings[0], out, 2);
    assert(lumi_nordic_dma(&n, &env) == LUMI_KEYS_OK);
    assert(n.rings[0].read == 0);

    /* Unit 80: 70 bytes wait, 90 send 64. */
    started(&n);
    n.block[LUMI_NORDIC_UNIT] = 80;
    n.block[LUMI_NORDIC_RX_BUFFER] = 0xFF;
    lumi_queue_append(&n.rings[0], out, 70);
    assert(lumi_nordic_dma(&n, &env) == LUMI_KEYS_OK);
    assert(n.rings[0].read == 0);
    lumi_queue_append(&n.rings[0], out, 20);
    assert(lumi_nordic_dma(&n, &env) == LUMI_KEYS_OK);
    assert(n.rings[0].read == 64);

    /* Filler 0: the input ends at the first 0, the output is padded with 0. */
    started(&n);
    n.block[LUMI_NORDIC_FILLER] = 0;
    memset(n.block + LUMI_NORDIC_RX_BUFFER, 0x33, LUMI_NORDIC_TRANSFER);
    n.block[LUMI_NORDIC_RX_BUFFER + 2] = 0;
    memset(n.block + LUMI_NORDIC_TX_BUFFER, 0x44, LUMI_NORDIC_TRANSFER);
    assert(lumi_nordic_dma(&n, &env) == LUMI_KEYS_OK);
    assert(n.rings[1].write == 2 && n.block[LUMI_NORDIC_TX_BUFFER] == 0 && n.block[LUMI_NORDIC_TX_BUFFER + 63] == 0);
}

/* Before main: the flags only, by SPI and streams. */
static void test_flags(void)
{
    static const access other[] = {
        {'r', HIFCR, 0}, {'w', HIFCR, 0xF40}, {'r', LIFCR, 0}, {'w', LIFCR, 0x3D0000},
    };
    static const access second[] = {
        {'r', LIFCR, 0}, {'w', LIFCR, 0x0F400000u}, {'r', HIFCR, 0}, {'w', HIFCR, 0x3D},
    };
    static lumi_nordic n;

    lumi_nordic_init(&n);
    reset();
    assert(lumi_nordic_dma(&n, &env) == LUMI_KEYS_OK);
    assert(traced == 4 && trace[3].value == 0x0F40003Du);

    reset();
    store32(n.block + LUMI_NORDIC_TX, S5);
    store32(n.block + LUMI_NORDIC_RX, S2);
    assert(lumi_nordic_dma(&n, &env) == LUMI_KEYS_OK);
    expect(other, sizeof other / sizeof other[0]);

    reset();
    store32(n.block + LUMI_NORDIC_TX, 0);
    store32(n.block + LUMI_NORDIC_RX, 0);
    assert(lumi_nordic_dma(&n, &env) == LUMI_KEYS_OK);
    assert(traced == 0);

    /* SPI2 ignores the streams. */
    reset();
    store32(n.block + LUMI_NORDIC_SPI, SPI2);
    assert(lumi_nordic_dma(&n, &env) == LUMI_KEYS_OK);
    expect(second, sizeof second / sizeof second[0]);

    reset();
    store32(n.block + LUMI_NORDIC_SPI, 0);
    store32(n.block + LUMI_NORDIC_TX, S3);
    assert(lumi_nordic_dma(&n, &env) == LUMI_KEYS_OK);
    assert(traced == 0);

    /* The controller is not compared. */
    reset();
    store32(n.block + LUMI_NORDIC_SPI, SPI1);
    store32(n.block + LUMI_NORDIC_DMA, 0x40026000u);
    assert(lumi_nordic_dma(&n, &env) == LUMI_KEYS_OK);
    assert(seen('w', 0x40026008u, 0x0F400000u) && load32(n.block + LUMI_NORDIC_TX) == S3);
}

static void test_invalid(void)
{
    static lumi_nordic n;
    lumi_nordic_bus broken_bus;
    lumi_nordic_env broken = env;

    lumi_nordic_init(&n);
    reset();
    assert(lumi_nordic_start(NULL, &env) == LUMI_KEYS_INVALID);
    assert(lumi_nordic_select(NULL, &env) == LUMI_KEYS_INVALID);
    assert(lumi_nordic_dma(NULL, &env) == LUMI_KEYS_INVALID);
    assert(lumi_nordic_start(&n, NULL) == LUMI_KEYS_INVALID);
    assert(lumi_nordic_select(&n, NULL) == LUMI_KEYS_INVALID);
    assert(lumi_nordic_dma(&n, NULL) == LUMI_KEYS_INVALID);
    broken.bus = NULL;
    assert(lumi_nordic_start(&n, &broken) == LUMI_KEYS_INVALID);
    broken.bus = &broken_bus;
    broken_bus = bus;
    broken_bus.read = NULL;
    assert(lumi_nordic_dma(&n, &broken) == LUMI_KEYS_INVALID);
    broken_bus = bus;
    broken_bus.write = NULL;
    assert(lumi_nordic_select(&n, &broken) == LUMI_KEYS_INVALID);
    broken_bus = bus;
    broken_bus.write_byte = NULL;
    assert(lumi_nordic_start(&n, &broken) == LUMI_KEYS_INVALID);
    assert(traced == 0 && n.block[LUMI_NORDIC_ENABLED] == 0 && n.rings[0].buffer == NULL);

    /* Enabled without the rings. */
    n.block[LUMI_NORDIC_ENABLED] = 1;
    pr = 0x1000;
    assert(lumi_nordic_select(&n, &env) == LUMI_KEYS_INVALID);
    assert(lumi_nordic_dma(&n, &env) == LUMI_KEYS_INVALID);
    lumi_queue_init(&n.rings[0], n.buffers[0], LUMI_NORDIC_RING);
    assert(lumi_nordic_dma(&n, &env) == LUMI_KEYS_INVALID);
    assert(traced == 0);
}

int main(void)
{
    test_init();
    test_start();
    test_start_ports();
    test_select();
    test_rearm();
    test_rearm_unit();
    test_flags();
    test_invalid();
    puts("lumi_nordic: ok");
    return 0;
}
