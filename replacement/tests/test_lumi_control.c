#include "lumi_control.h"
#include "lumi_ring.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t query[] = {0xf0, 0x00, 0x21, 0x10, 0x48, 0xf7};

static size_t feed_words(lumi_sysex_assembler *assembler, const uint8_t *words, size_t length)
{
    lumi_link_event event;
    size_t i, complete = 0;
    for (i = 0; i < length; i += 4) {
        assert(lumi_link_decode_word(words + i, &event) == LUMI_LINK_OK);
        complete = lumi_sysex_feed(assembler, &event);
        assert(complete == 0 || i + 4 == length);
    }
    return complete;
}

static size_t feed_message(lumi_sysex_assembler *assembler, const uint8_t *message, size_t length)
{
    uint8_t words[128];
    size_t written;
    assert(lumi_link_encode_sysex(message, length, words, sizeof words, &written) == LUMI_LINK_OK);
    return feed_words(assembler, words, written);
}

static void test_ring(void)
{
    uint8_t storage[8], data[8], out[8];
    lumi_ring ring;
    uint32_t i;
    assert(!lumi_ring_init(&ring, storage, 6));
    assert(!lumi_ring_init(&ring, storage, 0));
    assert(lumi_ring_init(&ring, storage, sizeof storage));
    assert(lumi_ring_get(&ring, out, sizeof out) == 0);
    ring.head = ring.tail = 0xfffffffeu; /* the free-running indices wrap */
    for (i = 0; i < 100; ++i) {
        data[0] = (uint8_t)i;
        data[1] = (uint8_t)(i + 1);
        data[2] = (uint8_t)(i + 2);
        assert(lumi_ring_put(&ring, data, 3));
        assert(lumi_ring_used(&ring) == 3);
        assert(lumi_ring_get(&ring, out, 2) == 2 && memcmp(out, data, 2) == 0);
        assert(lumi_ring_get(&ring, out, sizeof out) == 1 && out[0] == data[2]);
    }
    memset(data, 0x5a, sizeof data);
    assert(lumi_ring_put(&ring, data, sizeof data));
    assert(!lumi_ring_put(&ring, data, 1)); /* all or nothing when full */
    assert(lumi_ring_used(&ring) == sizeof data);
    assert(lumi_ring_get(&ring, out, sizeof out) == sizeof out);
    assert(memcmp(out, data, sizeof out) == 0);
}

static void test_version_query(void)
{
    uint8_t version[LUMI_CONTROL_VERSION_SIZE], reply[LUMI_CONTROL_VERSION_REPLY_SIZE];
    uint8_t words[64];
    lumi_sysex_assembler assembler;
    size_t i, length, written;
    memset(version, 0xff, sizeof version); /* erased flash after the string */
    memcpy(version, "1.3.9", 5);
    lumi_sysex_reset(&assembler);
    length = feed_message(&assembler, query, sizeof query);
    assert(length == sizeof query && memcmp(assembler.message, query, length) == 0);
    length = lumi_control_reply(assembler.message, length, version, reply, sizeof reply);
    assert(length == sizeof reply);
    assert(memcmp(reply, query, 5) == 0 && reply[25] == 0xf7);
    assert(memcmp(reply + 5, "1.3.9", 5) == 0);
    for (i = 10; i < 25; ++i)
        assert(reply[i] == 0x7f);
    assert(lumi_link_encode_sysex(reply, length, words, sizeof words, &written) == LUMI_LINK_OK);
    assert(lumi_control_reply(query, sizeof query, version, reply, sizeof reply - 1) == 0);
}

static void test_no_reply_to_other_messages(void)
{
    const uint8_t identity[] = {0xf0, 0x7e, 0x7f, 0x06, 0x01, 0xf7};
    const uint8_t longer[] = {0xf0, 0x00, 0x21, 0x10, 0x48, 0x00, 0xf7};
    uint8_t version[LUMI_CONTROL_VERSION_SIZE] = {0}, reply[64];
    assert(lumi_control_reply(lumi_control_heartbeat, sizeof lumi_control_heartbeat,
                              version, reply, sizeof reply) == 0);
    assert(lumi_control_reply(identity, sizeof identity, version, reply, sizeof reply) == 0);
    assert(lumi_control_reply(longer, sizeof longer, version, reply, sizeof reply) == 0);
}

static void test_assembler_recovers(void)
{
    const uint8_t note_on[] = {9, 0x90, 60, 100};
    const uint8_t unfinished[] = {4, 0xf0, 0x01, 0x02};
    const uint8_t stray_status[] = {4, 0xf0, 0x01, 0x90, 5, 0xf7, 0, 0};
    uint8_t long_message[LUMI_CONTROL_SYSEX_MAX + 1];
    lumi_sysex_assembler assembler;
    lumi_link_event event;
    lumi_sysex_reset(&assembler);

    assert(lumi_link_decode_word(note_on, &event) == LUMI_LINK_OK);
    assert(lumi_sysex_feed(&assembler, &event) == 0);
    assert(feed_message(&assembler, query, sizeof query) == sizeof query);

    assert(feed_words(&assembler, unfinished, sizeof unfinished) == 0);
    assert(feed_message(&assembler, query, sizeof query) == sizeof query);

    assert(feed_words(&assembler, stray_status, sizeof stray_status) == 0);

    memset(long_message, 0x01, sizeof long_message);
    long_message[0] = 0xf0;
    long_message[sizeof long_message - 1] = 0xf7;
    assert(feed_message(&assembler, long_message, sizeof long_message) == 0);
    long_message[sizeof long_message - 2] = 0xf7; /* the longest message that fits */
    assert(feed_message(&assembler, long_message, sizeof long_message - 1) ==
           LUMI_CONTROL_SYSEX_MAX);
    assert(feed_message(&assembler, lumi_control_heartbeat, sizeof lumi_control_heartbeat) ==
           sizeof lumi_control_heartbeat);
}

int main(void)
{
    test_ring();
    test_version_query();
    test_no_reply_to_other_messages();
    test_assembler_recovers();
    puts("lumi_ring and lumi_control tests passed");
    return 0;
}
