/* Original control-message handling for the STM32 side of the Nordic link.
 * Pure functions: no hardware access.
 */
#ifndef LUMI_CONTROL_H
#define LUMI_CONTROL_H

#include "lumi_link.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    LUMI_CONTROL_SYSEX_MAX = 64,
    LUMI_CONTROL_VERSION_SIZE = 20,
    LUMI_CONTROL_VERSION_REPLY_SIZE = 26
};

/* F0 00 21 10 50 F7. Once it has seen one, the Nordic power-cycles the STM32
 * after 3 s without another.
 */
extern const uint8_t lumi_control_heartbeat[6];

typedef struct {
    uint8_t message[LUMI_CONTROL_SYSEX_MAX];
    size_t length;
    uint8_t state;
} lumi_sysex_assembler;

void lumi_sysex_reset(lumi_sysex_assembler *assembler);

/* Feed one decoded link event. Returns the length of a complete F0...F7 message,
 * now in assembler->message, or 0. Non-SysEx events are ignored. A message that
 * is too long or contains a stray status byte is dropped; F0 always restarts.
 */
size_t lumi_sysex_feed(lumi_sysex_assembler *assembler, const lumi_link_event *event);

/* Reply to one complete message from the Nordic; returns the reply length, or 0
 * for no reply. Only the version query F0 00 21 10 48 F7 is answered, with
 * F0 00 21 10 48 <version bytes masked to 7 bits> F7.
 */
size_t lumi_control_reply(const uint8_t *message, size_t length,
                          const uint8_t version[LUMI_CONTROL_VERSION_SIZE],
                          uint8_t *reply, size_t capacity);

#ifdef __cplusplus
}
#endif
#endif
