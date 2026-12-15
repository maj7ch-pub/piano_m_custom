/* Stock's SPI link to the Nordic (docs/STM32_CONTRACT.md sections 4 and 25):
 * the link block, its two rings, main's link part (lumi_nordic_start), and
 * the two interrupts that re-arm the transfer, the select line's
 * (lumi_nordic_select) and DMA2 stream 0's (lumi_nordic_dma). A re-arm
 * appends what the Nordic sent to the input ring and loads the next output
 * from the output ring. lumi_usb's nordic is rings[0]; lumi_service's nordic
 * is rings[1] and its nordic_enabled the block's enabled byte.
 *
 * Stock baseline (docs/STOCK_QUIRKS.md, N series):
 * - Main's three waits have no bound: SPI busy, overrun, the select pin high.
 * - The select interrupt acts only when EXTI PR is exactly the pin's bit.
 * - The input buffer gets the filler only in main; a transfer's input ends at
 *   its first filler byte after the first byte.
 * - Nothing enables stream 0's transfer-complete interrupt or IRQ 56.
 *
 * The block keeps stock's byte layout. Its ring words (+0x04, +0x08) keep
 * stock's addresses; the native uses rings[0] and rings[1]. The DMA buffer
 * addresses are env->address plus the buffers' offsets. A block marked
 * enabled without its rings set up (never in stock: main sets the byte after
 * them): LUMI_KEYS_INVALID, nothing done; also for a NULL pointer.
 */
#ifndef LUMI_NORDIC_H
#define LUMI_NORDIC_H

#include "lumi_keys.h"
#include "lumi_queue.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The block, stock 0x20000068 (.data), and its fields. */
#define LUMI_NORDIC_ADDRESS 0x20000068u
#define LUMI_NORDIC_BLOCK_SIZE 0xF4
#define LUMI_NORDIC_SPI 0x00       /* word: SPI1 */
#define LUMI_NORDIC_OUTPUT 0x04    /* word: 0x20000A4C, the output ring */
#define LUMI_NORDIC_INPUT 0x08     /* word: 0x20000A58, the input ring */
#define LUMI_NORDIC_ENABLED 0x0C   /* byte: main sets it last */
#define LUMI_NORDIC_CALLBACK 0x10  /* word: 0x08029061, task 3's input parser */
#define LUMI_NORDIC_DMA 0x14       /* word: DMA2 */
#define LUMI_NORDIC_CHANNEL 0x18   /* byte: 3 */
#define LUMI_NORDIC_TX 0x1C        /* word: DMA2 stream 3 */
#define LUMI_NORDIC_RX 0x20        /* word: DMA2 stream 0 */
#define LUMI_NORDIC_UNIT 0x24      /* byte: 4, the smallest output */
#define LUMI_NORDIC_FILLER 0x25    /* byte: 0xFF */
#define LUMI_NORDIC_PORT 0x28      /* word: GPIOB, the select line's port */
#define LUMI_NORDIC_PIN 0x30       /* byte: 12 */
#define LUMI_NORDIC_TX_BUFFER 0x34 /* 64 bytes */
#define LUMI_NORDIC_RX_BUFFER 0x74 /* 64 bytes */
#define LUMI_NORDIC_SPARE 0xB4     /* 64 bytes: stream 0's M1AR, not used */
#define LUMI_NORDIC_TRANSFER 64

#define LUMI_NORDIC_RINGS 0x20000A4Cu /* output, then input */
#define LUMI_NORDIC_BUFFERS 0x20000A64u
#define LUMI_NORDIC_RING 0x400

/* Stock flash 0x08030918..0x08030921: the IRQ numbers of EXTI lines 0 to 9. */
#define LUMI_NORDIC_IRQS 0x08030918u
#define LUMI_NORDIC_IRQS_SIZE 10
extern const uint8_t lumi_nordic_irqs[LUMI_NORDIC_IRQS_SIZE];

/* Every register access: 32-bit, but the priority byte. */
typedef struct {
    void *context;
    uint32_t (*read)(void *context, uint32_t address);
    void (*write)(void *context, uint32_t address, uint32_t value);
    void (*write_byte)(void *context, uint32_t address, uint8_t value);
} lumi_nordic_bus;

typedef struct {
    uint8_t block[LUMI_NORDIC_BLOCK_SIZE]; /* 0x20000068, stock layout */
    lumi_queue rings[2];                   /* 0x20000A4C: output, input */
    uint8_t buffers[2][LUMI_NORDIC_RING];  /* 0x20000A64 */
} lumi_nordic;

/* What stock reads and changes besides its own state. All are required. */
typedef struct {
    uint32_t address; /* the block's bus address: the DMA buffers */
    const lumi_nordic_bus *bus;
} lumi_nordic_env;

/* Stock's state before main: the block's .data, the rings zero. */
void lumi_nordic_init(lumi_nordic *nordic);

/* Stock main's link part, 0x08020ADE..0x08020C5A: the rings, the select
 * line's EXTI and NVIC set-up, SPI, both streams, the wait for the select pin
 * high, then SPI on and the block enabled. */
int lumi_nordic_start(lumi_nordic *nordic, const lumi_nordic_env *env);

/* Stock 0x08029664: EXTI15_10 (vector 56). On either edge, the select pin
 * read high re-arms (0x080294E8). */
int lumi_nordic_select(lumi_nordic *nordic, const lumi_nordic_env *env);

/* Stock 0x08029660: DMA2 stream 0 (vector 72), the re-arm. */
int lumi_nordic_dma(lumi_nordic *nordic, const lumi_nordic_env *env);

#ifdef __cplusplus
}
#endif

#endif
