#include "lumi_link.h"

lumi_link_status lumi_link_decode_word(const uint8_t word[4], lumi_link_event *event)
{
    static const uint8_t sizes[16] = {
        0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1
    };
    lumi_link_event decoded;
    size_t i;

    if (word == NULL || event == NULL)
        return LUMI_LINK_INVALID;
    if (word[0] == 0xff && word[1] == 0xff &&
        word[2] == 0xff && word[3] == 0xff)
        return LUMI_LINK_PADDING;
    if (word[0] >= 16 || sizes[word[0]] == 0)
        return LUMI_LINK_INVALID;

    decoded.cin = word[0];
    decoded.length = sizes[decoded.cin];
    for (i = 0; i < 3; ++i)
        decoded.data[i] = i < decoded.length ? word[i + 1] : 0;
    *event = decoded;
    return LUMI_LINK_OK;
}

lumi_link_status lumi_link_encode_sysex(const uint8_t *message, size_t length,
                                     uint8_t *output, size_t capacity,
                                     size_t *written)
{
    size_t packets, offset, cursor, count, i;
    uint8_t cin;

    if (written == NULL)
        return LUMI_LINK_INVALID;
    *written = 0;
    if (message == NULL || output == NULL || length < 2)
        return LUMI_LINK_INVALID;
    if (message[0] != 0xf0 || message[length - 1] != 0xf7)
        return LUMI_LINK_INVALID;
    for (i = 1; i + 1 < length; ++i)
        if (message[i] >= 0x80)
            return LUMI_LINK_INVALID;

    packets = length / 3 + (length % 3 != 0);
    if (packets > SIZE_MAX / LUMI_LINK_WORD_SIZE ||
        packets * LUMI_LINK_WORD_SIZE > capacity)
        return LUMI_LINK_NO_SPACE;

    cursor = 0;
    for (offset = 0; offset < length; offset += count) {
        count = length - offset;
        if (count > 3) {
            count = 3;
            cin = 4;
        } else {
            cin = (uint8_t)(4 + count);
        }
        output[cursor++] = cin;
        for (i = 0; i < 3; ++i)
            output[cursor++] = i < count ? message[offset + i] : 0;
    }
    *written = cursor;
    return LUMI_LINK_OK;
}

lumi_link_status lumi_link_make_block(const uint8_t *words, size_t length,
                                   uint8_t block[LUMI_LINK_BLOCK_SIZE])
{
    size_t i;
    if (block == NULL || (words == NULL && length != 0) ||
        length > LUMI_LINK_BLOCK_SIZE || length % LUMI_LINK_WORD_SIZE != 0)
        return LUMI_LINK_INVALID;
    for (i = 0; i < length; ++i)
        block[i] = words[i];
    for (; i < LUMI_LINK_BLOCK_SIZE; ++i)
        block[i] = 0xff;
    return LUMI_LINK_OK;
}
