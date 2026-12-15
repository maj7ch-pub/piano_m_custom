#include "lumi_control.h"

enum { IDLE, COLLECTING, DROPPING };

const uint8_t lumi_control_heartbeat[6] = {0xf0, 0x00, 0x21, 0x10, 0x50, 0xf7};

static const uint8_t version_query[6] = {0xf0, 0x00, 0x21, 0x10, 0x48, 0xf7};

void lumi_sysex_reset(lumi_sysex_assembler *assembler)
{
    assembler->length = 0;
    assembler->state = IDLE;
}

size_t lumi_sysex_feed(lumi_sysex_assembler *assembler, const lumi_link_event *event)
{
    size_t i;
    uint8_t byte;
    int complete;

    if (assembler == NULL || event == NULL || event->cin < 4 || event->cin > 7)
        return 0;
    for (i = 0; i < event->length; ++i) {
        byte = event->data[i];
        if (byte == 0xf0) {
            assembler->message[0] = byte;
            assembler->length = 1;
            assembler->state = COLLECTING;
        } else if (byte == 0xf7) {
            complete = assembler->state == COLLECTING;
            if (complete)
                assembler->message[assembler->length++] = byte;
            assembler->state = IDLE;
            if (complete)
                return assembler->length;
        } else if (assembler->state == COLLECTING) {
            /* Keep one byte free for the closing F7. */
            if (byte >= 0x80 || assembler->length + 1 >= LUMI_CONTROL_SYSEX_MAX)
                assembler->state = DROPPING;
            else
                assembler->message[assembler->length++] = byte;
        }
    }
    return 0;
}

size_t lumi_control_reply(const uint8_t *message, size_t length,
                          const uint8_t version[LUMI_CONTROL_VERSION_SIZE],
                          uint8_t *reply, size_t capacity)
{
    size_t i;

    if (message == NULL || version == NULL || reply == NULL ||
        length != sizeof version_query || capacity < LUMI_CONTROL_VERSION_REPLY_SIZE)
        return 0;
    for (i = 0; i < length; ++i)
        if (message[i] != version_query[i])
            return 0;
    for (i = 0; i < 5; ++i)
        reply[i] = version_query[i];
    for (i = 0; i < LUMI_CONTROL_VERSION_SIZE; ++i)
        reply[5 + i] = version[i] & 0x7f;
    reply[5 + LUMI_CONTROL_VERSION_SIZE] = 0xf7;
    return LUMI_CONTROL_VERSION_REPLY_SIZE;
}
