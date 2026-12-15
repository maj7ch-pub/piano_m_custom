/* M1: the smallest application for the lightkey STM32. It keeps the Nordic link
 * alive and answers the version query. No USB, key scanning or lights.
 */
#include "board.h"
#include "lumi_control.h"
#include "lumi_link.h"

#define HEARTBEAT_PERIOD_MS 100u

int main(void)
{
    lumi_sysex_assembler assembler;
    lumi_link_event event;
    uint8_t word[LUMI_LINK_WORD_SIZE], reply[LUMI_CONTROL_VERSION_REPLY_SIZE];
    uint32_t next_heartbeat;
    size_t length;

    board_clock_init();
    board_tick_init();
    link_init();
    lumi_sysex_reset(&assembler);
    (void)link_send(lumi_control_heartbeat, sizeof lumi_control_heartbeat);
    next_heartbeat = board_ticks() + HEARTBEAT_PERIOD_MS;

    for (;;) {
        board_watchdog_refresh();
        while (link_receive_word(word)) {
            if (lumi_link_decode_word(word, &event) != LUMI_LINK_OK)
                continue;
            length = lumi_sysex_feed(&assembler, &event);
            if (length != 0)
                length = lumi_control_reply(assembler.message, length,
                                            M1_INSTALLED_VERSION, reply, sizeof reply);
            if (length != 0)
                (void)link_send(reply, length);
        }
        if ((int32_t)(board_ticks() - next_heartbeat) >= 0) {
            next_heartbeat += HEARTBEAT_PERIOD_MS;
            (void)link_send(lumi_control_heartbeat, sizeof lumi_control_heartbeat);
        }
        board_wait_for_interrupt();
    }
}
