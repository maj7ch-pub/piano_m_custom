/* M1 board layer for the STM32F446 in the lightkey keyboards. */
#ifndef M1_BOARD_H
#define M1_BOARD_H

#include <stddef.h>
#include <stdint.h>

/* Version field of the installed-image metadata, which the Nordic bootloader
 * writes at 0x0803CFE4 when it installs the application.
 */
#define M1_INSTALLED_VERSION ((const uint8_t *)0x0803CFECu)

void board_clock_init(void);
void board_tick_init(void);
uint32_t board_ticks(void); /* milliseconds */
void board_watchdog_refresh(void);
void board_wait_for_interrupt(void);

void link_init(void);
/* Queue one SysEx message for the Nordic as stock does, unchecked; 0 when
 * stock's room check refuses it. */
int link_send(const uint8_t *message, size_t length);
/* Take one received event word; 0 when none is waiting. */
int link_receive_word(uint8_t word[4]);

void reset_handler(void);
void halt_handler(void);
void systick_handler(void);
void link_select_handler(void);

#endif
