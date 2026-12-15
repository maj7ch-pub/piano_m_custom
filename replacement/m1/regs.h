/* STM32F446 registers used by M1, from the public reference manual (RM0390).
 * Deliberately absent: flash programming, option bytes, OTP and system reset.
 */
#ifndef M1_REGS_H
#define M1_REGS_H

#include <stdint.h>

#define REG32(address) (*(volatile uint32_t *)(address))
#define REG8(address) (*(volatile uint8_t *)(address))

#define RCC_CR               REG32(0x40023800u)
#define RCC_PLLCFGR          REG32(0x40023804u)
#define RCC_CFGR             REG32(0x40023808u)
#define RCC_APB2RSTR         REG32(0x40023824u)
#define RCC_AHB1ENR          REG32(0x40023830u)
#define RCC_APB2ENR          REG32(0x40023844u)
#define RCC_CR_HSION         (1u << 0)
#define RCC_CR_HSIRDY        (1u << 1)
#define RCC_CR_PLLON         (1u << 24)
#define RCC_CR_PLLRDY        (1u << 25)
#define RCC_CFGR_SW_PLL      2u
#define RCC_CFGR_SWS_MASK    (3u << 2)
#define RCC_CFGR_SWS_HSI     (0u << 2)
#define RCC_CFGR_SWS_PLL     (2u << 2)
#define RCC_CFGR_PPRE1_DIV2  (4u << 10)
#define RCC_AHB1ENR_GPIOAEN  (1u << 0)
#define RCC_AHB1ENR_GPIOBEN  (1u << 1)
#define RCC_AHB1ENR_DMA2EN   (1u << 22)
#define RCC_APB2_SPI1        (1u << 12)
#define RCC_APB2ENR_SYSCFGEN (1u << 14)

#define FLASH_ACR            REG32(0x40023C00u)
#define FLASH_ACR_LATENCY    0xfu
#define FLASH_ACR_PRFTEN     (1u << 8)
#define FLASH_ACR_ICEN       (1u << 9)
#define FLASH_ACR_DCEN       (1u << 10)

#define GPIOA                0x40020000u
#define GPIOB                0x40020400u
#define GPIO_MODER(port)     REG32((port) + 0x00u)
#define GPIO_OSPEEDR(port)   REG32((port) + 0x08u)
#define GPIO_PUPDR(port)     REG32((port) + 0x0Cu)
#define GPIO_IDR(port)       REG32((port) + 0x10u)
#define GPIO_AFRL(port)      REG32((port) + 0x20u)

#define SYSCFG_EXTICR4       REG32(0x40013814u)
#define EXTI_IMR             REG32(0x40013C00u)
#define EXTI_RTSR            REG32(0x40013C08u)
#define EXTI_FTSR            REG32(0x40013C0Cu)
#define EXTI_PR              REG32(0x40013C14u)

#define SPI1_CR1             REG32(0x40013000u)
#define SPI1_CR2             REG32(0x40013004u)
#define SPI1_SR              REG32(0x40013008u)
#define SPI1_DR              REG32(0x4001300Cu)
#define SPI_CR1_CPHA         (1u << 0)
#define SPI_CR1_SPE          (1u << 6)
#define SPI_CR1_SSI          (1u << 8)
#define SPI_CR1_SSM          (1u << 9)
#define SPI_CR2_RXDMAEN      (1u << 0)
#define SPI_CR2_TXDMAEN      (1u << 1)
#define SPI_SR_OVR           (1u << 6)
#define SPI_SR_BSY           (1u << 7)

#define DMA2_LIFCR           REG32(0x40026408u)
#define DMA2_STREAM0         0x40026410u
#define DMA2_STREAM3         0x40026458u
#define DMA_CR(stream)       REG32((stream) + 0x00u)
#define DMA_NDTR(stream)     REG32((stream) + 0x04u)
#define DMA_PAR(stream)      REG32((stream) + 0x08u)
#define DMA_M0AR(stream)     REG32((stream) + 0x0Cu)
#define DMA_FCR(stream)      REG32((stream) + 0x14u)
#define DMA_CR_EN            (1u << 0)
#define DMA_CR_DIR_M2P       (1u << 6)
#define DMA_CR_MINC          (1u << 10)
#define DMA_CR_PL_HIGH       (2u << 16)
#define DMA_CR_CHSEL(n)      ((uint32_t)(n) << 25)
#define DMA_LIFCR_STREAM0    0x0000003Du
#define DMA_LIFCR_STREAM3    0x0F400000u

#define IWDG_KR              REG32(0x40003000u)

#define SCB_VTOR             REG32(0xE000ED08u)
#define SCB_SHPR_SYSTICK     REG8(0xE000ED23u)
#define SYST_CSR             REG32(0xE000E010u)
#define SYST_RVR             REG32(0xE000E014u)
#define SYST_CVR             REG32(0xE000E018u)
#define NVIC_ISER(n)         REG32(0xE000E100u + 4u * (n))
#define NVIC_ICPR(n)         REG32(0xE000E280u + 4u * (n))
#define NVIC_IPR(irq)        REG8(0xE000E400u + (irq))

#endif
