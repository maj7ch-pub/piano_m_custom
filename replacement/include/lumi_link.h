/* Original, hardware-independent transport framing. Not a device driver. */
#ifndef LUMI_LINK_H
#define LUMI_LINK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { LUMI_LINK_WORD_SIZE = 4, LUMI_LINK_BLOCK_SIZE = 64 };

typedef enum {
    LUMI_LINK_OK = 0,
    LUMI_LINK_PADDING,
    LUMI_LINK_INVALID,
    LUMI_LINK_NO_SPACE
} lumi_link_status;

typedef struct {
    uint8_t cin;
    uint8_t length;
    uint8_t data[3];
} lumi_link_event;

/* Cable/header high nibble must be zero on the interprocessor link.
 * This decodes framing only, not MIDI status/data validity or SysEx state.
 * All-FF words are transport padding; other reserved headers are invalid.
 * Output is unchanged on non-OK status. word and event must not overlap.
 */
lumi_link_status lumi_link_decode_word(const uint8_t word[4], lumi_link_event *event);

/* Packetize one complete F0...F7 message without interleaved real-time bytes.
 * Input/output must not overlap. Output is unchanged on failure; written is
 * zeroed on entry. Does not send anything, queue events or touch hardware.
 */
lumi_link_status lumi_link_encode_sysex(const uint8_t *message, size_t length,
                                     uint8_t *output, size_t capacity,
                                     size_t *written);

/* Copy whole encoded words into one 64-byte block and fill the rest with FF.
 * For this helper only, exact in-place input/output is supported (other overlap
 * is not). A zero-length input is allowed and produces an all-FF block.
 */
lumi_link_status lumi_link_make_block(const uint8_t *words, size_t length,
                                   uint8_t block[LUMI_LINK_BLOCK_SIZE]);

#ifdef __cplusplus
}
#endif
#endif
