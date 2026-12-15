#include "lumi_link.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_startup_ready(void)
{
    const uint8_t message[] = {0xf0, 0x00, 0x21, 0x10, 0x50, 0xf7};
    const uint8_t expected[] = {4, 0xf0, 0x00, 0x21, 7, 0x10, 0x50, 0xf7};
    uint8_t output[8], block[64];
    size_t written, i;
    assert(lumi_link_encode_sysex(message, sizeof message, output,
                                 sizeof output, &written) == LUMI_LINK_OK);
    assert(written == sizeof expected);
    assert(memcmp(output, expected, sizeof expected) == 0);
    assert(lumi_link_make_block(output, written, block) == LUMI_LINK_OK);
    assert(memcmp(block, expected, sizeof expected) == 0);
    for (i = written; i < sizeof block; ++i)
        assert(block[i] == 0xff);
}

static void test_sysex_lengths(void)
{
    uint8_t message[257], output[344], restored[257];
    size_t length, i, written, restored_length;
    lumi_link_event event;
    for (length = 2; length <= sizeof message; ++length) {
        for (i = 0; i < length; ++i)
            message[i] = (uint8_t)((i * 37) & 127);
        message[0] = 0xf0;
        message[length - 1] = 0xf7;
        assert(lumi_link_encode_sysex(message, length, output, sizeof output,
                                     &written) == LUMI_LINK_OK);
        assert(written == ((length + 2) / 3) * 4);
        restored_length = 0;
        for (i = 0; i < written; i += 4) {
            assert(lumi_link_decode_word(output + i, &event) == LUMI_LINK_OK);
            assert(event.cin == (i + 4 < written ? 4 : 5 + (length - 1) % 3));
            memcpy(restored + restored_length, event.data, event.length);
            restored_length += event.length;
        }
        assert(restored_length == length);
        assert(memcmp(message, restored, length) == 0);
    }
}

static void test_event_types(void)
{
    const uint8_t sizes[] = {0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1};
    uint8_t word[4] = {0, 0x90, 60, 100};
    lumi_link_event event = {0};
    unsigned cin;
    for (cin = 0; cin < 16; ++cin) {
        word[0] = (uint8_t)cin;
        if (sizes[cin] == 0) {
            assert(lumi_link_decode_word(word, &event) == LUMI_LINK_INVALID);
        } else {
            assert(lumi_link_decode_word(word, &event) == LUMI_LINK_OK);
            assert(event.cin == cin && event.length == sizes[cin]);
        }
    }
    word[0] = 0x19; /* Nonzero USB cable nibble is not part of this link contract. */
    assert(lumi_link_decode_word(word, &event) == LUMI_LINK_INVALID);
    memset(word, 0xff, sizeof word);
    assert(lumi_link_decode_word(word, &event) == LUMI_LINK_PADDING);
    word[2] = 0;
    assert(lumi_link_decode_word(word, &event) == LUMI_LINK_INVALID);
}

static void test_failures_do_not_write(void)
{
    uint8_t message[] = {0xf0, 0x01, 0x02, 0xf7};
    uint8_t output[64], before[64];
    size_t written = 123;
    memset(output, 0xa5, sizeof output);
    memcpy(before, output, sizeof before);
    assert(lumi_link_encode_sysex(message, sizeof message, output, 7,
                                 &written) == LUMI_LINK_NO_SPACE);
    assert(written == 0 && memcmp(output, before, sizeof output) == 0);
    message[1] = 0x80;
    assert(lumi_link_encode_sysex(message, sizeof message, output, sizeof output,
                                 &written) == LUMI_LINK_INVALID);
    assert(written == 0 && memcmp(output, before, sizeof output) == 0);
    assert(lumi_link_make_block(message, 3, output) == LUMI_LINK_INVALID);
    assert(memcmp(output, before, sizeof output) == 0);
    assert(lumi_link_decode_word(NULL, NULL) == LUMI_LINK_INVALID);
    assert(lumi_link_encode_sysex(NULL, 0, output, sizeof output, &written)
           == LUMI_LINK_INVALID);
}

static void test_block_boundaries(void)
{
    uint8_t words[68], block[64];
    size_t length, i;
    memset(words, 0x11, sizeof words);
    for (length = 0; length <= sizeof block; length += 4) {
        assert(lumi_link_make_block(words, length, block) == LUMI_LINK_OK);
        for (i = 0; i < sizeof block; ++i)
            assert(block[i] == (i < length ? 0x11 : 0xff));
    }
    assert(lumi_link_make_block(words, sizeof words, block) == LUMI_LINK_INVALID);
    assert(lumi_link_make_block(NULL, 0, block) == LUMI_LINK_OK);
    memset(block, 0x55, 8);
    assert(lumi_link_make_block(block, 8, block) == LUMI_LINK_OK);
    for (i = 0; i < sizeof block; ++i)
        assert(block[i] == (i < 8 ? 0x55 : 0xff));
}

int main(void)
{
    test_startup_ready();
    test_sysex_lengths();
    test_event_types();
    test_failures_do_not_write();
    test_block_boundaries();
    puts("5 host test groups passed (256 SysEx lengths); no hardware accessed.");
    return 0;
}
