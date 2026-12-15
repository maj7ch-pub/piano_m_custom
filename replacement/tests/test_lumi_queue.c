#include "lumi_queue.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_room_and_wrap(void)
{
    uint8_t storage[6], data[6] = {1, 2, 3, 4, 5, 6}, out[6];
    lumi_queue queue;

    assert(!lumi_queue_room(NULL, 1));
    lumi_queue_init(&queue, storage, 0);
    assert(!lumi_queue_room(&queue, 0));
    lumi_queue_init(&queue, storage, sizeof storage);
    assert(lumi_queue_used(&queue) == 0);
    assert(lumi_queue_room(&queue, 5) && !lumi_queue_room(&queue, 6)); /* one byte stays free */
    lumi_queue_append(&queue, data, 5);
    assert(lumi_queue_used(&queue) == 5 && !lumi_queue_room(&queue, 1));
    lumi_queue_read(&queue, out, 3);
    assert(memcmp(out, data, 3) == 0 && queue.read == 3);
    lumi_queue_append(&queue, data, 3); /* the write offset wraps to 2 */
    assert(queue.write == 2 && lumi_queue_used(&queue) == 5);
    lumi_queue_read(&queue, out, 5);
    assert(queue.read == 2 && lumi_queue_used(&queue) == 0);
    assert(out[0] == 4 && out[1] == 5 && out[2] == 1 && out[3] == 2 && out[4] == 3);
    lumi_queue_append(&queue, data, 6); /* unchecked: a full lap reads as empty */
    assert(queue.write == 2 && lumi_queue_used(&queue) == 0);
}

static void test_events(void)
{
    uint8_t storage[9];
    lumi_queue queue;

    lumi_queue_init(&queue, storage, 8);
    assert(!lumi_queue_push_event(&queue, 1, 0x90, 60, 100)); /* held */
    assert(lumi_queue_push_event(&queue, 0, 0x93, 60, 100));
    assert(memcmp(storage, "\x09\x93\x3c\x64", 4) == 0);
    assert(!lumi_queue_push_event(&queue, 0, 0x80, 60, 0)); /* 4 + 4 is not below 8 */
    queue.size = 9;
    assert(lumi_queue_push_event(&queue, 0, 0xE1, 0, 64));
    assert(memcmp(storage + 4, "\x0e\xe1\x00\x40", 4) == 0 && lumi_queue_used(&queue) == 8);
}

static void test_sysex(void)
{
    static const uint8_t message[] = {0xF0, 0x00, 0x21, 0x10, 0x77, 0x01, 0xF7};
    uint8_t storage[64];
    lumi_queue queue;

    lumi_queue_init(&queue, storage, sizeof storage);
    assert(lumi_queue_push_sysex(&queue, message + 4, 1));
    assert(memcmp(storage, "\x07\xf0\x77\xf7", 4) == 0);
    lumi_queue_init(&queue, storage, sizeof storage);
    assert(lumi_queue_push_sysex(&queue, message, 7));
    assert(queue.write == 12 && memcmp(storage, "\x04\xf0\x00\x21\x04\x10\x77\x01\x05\xf7\x00\x00", 12) == 0);
    lumi_queue_init(&queue, storage, sizeof storage);
    assert(lumi_queue_push_sysex(&queue, message, 5));
    assert(queue.write == 8 && memcmp(storage, "\x04\xf0\x00\x21\x06\x10\x77\x00", 8) == 0);
    lumi_queue_init(&queue, storage, sizeof storage);
    assert(lumi_queue_push_sysex(&queue, message, 6));
    assert(queue.write == 8 && memcmp(storage, "\x04\xf0\x00\x21\x07\x10\x77\x01", 8) == 0);
    /* The room check asks for (6 + 2) * 4 / 3 = 10 bytes, though 8 are written. */
    lumi_queue_init(&queue, storage, 10);
    assert(!lumi_queue_push_sysex(&queue, message, 6) && queue.write == 0);
    lumi_queue_init(&queue, storage, 11);
    assert(lumi_queue_push_sysex(&queue, message, 6) && queue.write == 8);
    lumi_queue_init(&queue, storage, sizeof storage);
    assert(lumi_queue_push_sysex(&queue, message, 0) && queue.write == 0);
}

static void test_unread(void)
{
    uint8_t storage[6], data[4] = {1, 2, 3, 4}, out[4];
    lumi_queue queue;

    lumi_queue_init(&queue, storage, sizeof storage);
    lumi_queue_append(&queue, data, 4);
    lumi_queue_read(&queue, out, 3);
    lumi_queue_unread(&queue, 2);
    assert(queue.read == 1 && lumi_queue_used(&queue) == 3);
    lumi_queue_read(&queue, out, 3);
    assert(out[0] == 2 && out[1] == 3 && out[2] == 4);
    /* Back past offset 0. */
    queue.read = queue.write = 1;
    lumi_queue_unread(&queue, 3);
    assert(queue.read == 4);
    /* Refused as a push of that length would be. */
    queue.write = 3;
    assert(lumi_queue_used(&queue) == 5);
    lumi_queue_unread(&queue, 1);
    assert(queue.read == 4);
}

int main(void)
{
    test_room_and_wrap();
    test_events();
    test_sysex();
    test_unread();
    puts("lumi_queue tests passed");
    return 0;
}
