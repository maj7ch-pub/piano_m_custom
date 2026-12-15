/* SPI slave link to the Nordic. The Nordic selects through PB12 and clocks one
 * 64-byte block each way per select; this side arms the next block while the
 * select line is high (docs/STM32_CONTRACT.md, section 4).
 */
#include "board.h"
#include "lumi_link.h"
#include "lumi_queue.h"
#include "lumi_ring.h"
#include "regs.h"

#define SELECT_PIN 12u
#define SELECT_IRQ 40u /* EXTI15_10 */
#define QUEUE_SIZE 1024u

static uint8_t tx_storage[QUEUE_SIZE], rx_storage[QUEUE_SIZE];
/* Transmit as stock queues it (docs/STOCK_QUIRKS.md N2); receive not yet copied. */
static lumi_queue tx_queue;
static lumi_ring rx_queue;
static uint8_t tx_block[LUMI_LINK_BLOCK_SIZE], rx_block[LUMI_LINK_BLOCK_SIZE];
static volatile int running;

/* Slave, SPI mode 1, 8 bits, MSB first, software select starting deselected:
 * CR1 0x301 as in the stock image.
 */
static void spi_start(void)
{
    SPI1_CR1 = SPI_CR1_SSM | SPI_CR1_SSI | SPI_CR1_CPHA;
    SPI1_CR2 = 0;
    SPI1_CR1 |= SPI_CR1_SPE;
}

static void dma_stop(void)
{
    SPI1_CR2 = 0;
    DMA_CR(DMA2_STREAM0) &= ~DMA_CR_EN;
    DMA_CR(DMA2_STREAM3) &= ~DMA_CR_EN;
    while ((DMA_CR(DMA2_STREAM0) | DMA_CR(DMA2_STREAM3)) & DMA_CR_EN)
        ;
    DMA2_LIFCR = DMA_LIFCR_STREAM0 | DMA_LIFCR_STREAM3;
}

static void dma_start(void)
{
    DMA_NDTR(DMA2_STREAM0) = LUMI_LINK_BLOCK_SIZE;
    DMA_NDTR(DMA2_STREAM3) = LUMI_LINK_BLOCK_SIZE;
    SPI1_CR2 = SPI_CR2_RXDMAEN;
    DMA_CR(DMA2_STREAM0) |= DMA_CR_EN;
    DMA_CR(DMA2_STREAM3) |= DMA_CR_EN;
    SPI1_CR2 = SPI_CR2_RXDMAEN | SPI_CR2_TXDMAEN;
}

/* Whole queued words, at most one block, padded with FF. */
static void fill_tx_block(void)
{
    uint32_t length = lumi_queue_used(&tx_queue);

    if (length > LUMI_LINK_BLOCK_SIZE)
        length = LUMI_LINK_BLOCK_SIZE;
    length &= ~3u;
    lumi_queue_read(&tx_queue, tx_block, length);
    (void)lumi_link_make_block(tx_block, length, tx_block);
}

/* Event words start with a CIN below 16; padding words start with FF. */
static void take_rx_block(void)
{
    uint32_t length = 0;

    while (length < LUMI_LINK_BLOCK_SIZE && rx_block[length] != 0xff)
        length += LUMI_LINK_WORD_SIZE;
    (void)lumi_ring_put(&rx_queue, rx_block, length);
}

void link_select_handler(void)
{
    uint32_t received, i;

    if ((EXTI_PR & (1u << SELECT_PIN)) == 0)
        return;
    EXTI_PR = 1u << SELECT_PIN;
    if ((GPIO_IDR(GPIOB) & (1u << SELECT_PIN)) == 0) {
        SPI1_CR1 &= ~SPI_CR1_SSI; /* selected: shift the armed block */
        return;
    }
    SPI1_CR1 |= SPI_CR1_SSI;
    if (!running)
        return;

    received = LUMI_LINK_BLOCK_SIZE - DMA_NDTR(DMA2_STREAM0);
    dma_stop();
    for (i = 0; i < 100000u && (SPI1_SR & SPI_SR_BSY); ++i)
        ;
    if (received == LUMI_LINK_BLOCK_SIZE)
        take_rx_block();
    if (received != LUMI_LINK_BLOCK_SIZE || (SPI1_SR & (SPI_SR_BSY | SPI_SR_OVR))) {
        /* A partial or missed transfer can leave a byte in the data register.
         * Restart SPI1 so the next block starts on a word boundary.
         */
        RCC_APB2RSTR |= RCC_APB2_SPI1;
        RCC_APB2RSTR &= ~RCC_APB2_SPI1;
        spi_start();
    }
    /* Nothing left this side if nothing was clocked: send the same block again. */
    if (received != 0)
        fill_tx_block();
    dma_start();
}

void link_init(void)
{
    lumi_queue_init(&tx_queue, tx_storage, QUEUE_SIZE);
    (void)lumi_ring_init(&rx_queue, rx_storage, QUEUE_SIZE);

    RCC_AHB1ENR |= RCC_AHB1ENR_GPIOAEN | RCC_AHB1ENR_GPIOBEN | RCC_AHB1ENR_DMA2EN;
    RCC_APB2ENR |= RCC_APB2_SPI1 | RCC_APB2ENR_SYSCFGEN;
    (void)RCC_APB2ENR; /* let the clock enables land before the first access */

    /* PA5 SCK, PA6 MISO, PA7 MOSI: alternate function 5, high speed. */
    GPIO_AFRL(GPIOA) = (GPIO_AFRL(GPIOA) & ~(0xfffu << 20)) | (0x555u << 20);
    GPIO_OSPEEDR(GPIOA) = (GPIO_OSPEEDR(GPIOA) & ~(0x3fu << 10)) | (0x2au << 10);
    GPIO_MODER(GPIOA) = (GPIO_MODER(GPIOA) & ~(0x3fu << 10)) | (0x2au << 10);
    /* PB12, the select line: input without pull, as after reset. */
    GPIO_MODER(GPIOB) &= ~(3u << (2u * SELECT_PIN));
    GPIO_PUPDR(GPIOB) &= ~(3u << (2u * SELECT_PIN));

    /* DMA2 channel 3: stream 0 receives, stream 3 transmits; direct mode. */
    dma_stop();
    DMA_CR(DMA2_STREAM0) = DMA_CR_CHSEL(3) | DMA_CR_PL_HIGH | DMA_CR_MINC;
    DMA_CR(DMA2_STREAM3) = DMA_CR_CHSEL(3) | DMA_CR_PL_HIGH | DMA_CR_MINC | DMA_CR_DIR_M2P;
    DMA_FCR(DMA2_STREAM0) = 0;
    DMA_FCR(DMA2_STREAM3) = 0;
    DMA_PAR(DMA2_STREAM0) = (uint32_t)(uintptr_t)&SPI1_DR;
    DMA_PAR(DMA2_STREAM3) = (uint32_t)(uintptr_t)&SPI1_DR;
    DMA_M0AR(DMA2_STREAM0) = (uint32_t)(uintptr_t)rx_block;
    DMA_M0AR(DMA2_STREAM3) = (uint32_t)(uintptr_t)tx_block;

    /* EXTI line 12 from port B, both edges. */
    SYSCFG_EXTICR4 = (SYSCFG_EXTICR4 & ~0xfu) | 1u;
    EXTI_RTSR |= 1u << SELECT_PIN;
    EXTI_FTSR |= 1u << SELECT_PIN;
    EXTI_IMR |= 1u << SELECT_PIN;
    NVIC_IPR(SELECT_IRQ) = 0x10;

    /* As in the stock image, enable SPI1 only while the Nordic is not selecting.
     * A transfer that starts before the interrupt is enabled is caught by the
     * restart path above.
     */
    while ((GPIO_IDR(GPIOB) & (1u << SELECT_PIN)) == 0)
        board_watchdog_refresh();
    spi_start();
    fill_tx_block();
    dma_start();
    EXTI_PR = 1u << SELECT_PIN;
    NVIC_ICPR(SELECT_IRQ / 32u) = 1u << (SELECT_IRQ % 32u);
    running = 1;
    NVIC_ISER(SELECT_IRQ / 32u) = 1u << (SELECT_IRQ % 32u);
}

int link_send(const uint8_t *message, size_t length)
{
    return lumi_queue_push_sysex(&tx_queue, message, (uint16_t)length);
}

int link_receive_word(uint8_t word[4])
{
    return lumi_ring_get(&rx_queue, word, LUMI_LINK_WORD_SIZE) == LUMI_LINK_WORD_SIZE;
}
