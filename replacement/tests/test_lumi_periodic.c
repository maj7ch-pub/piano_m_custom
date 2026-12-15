#include "lumi_periodic.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint8_t sent[LUMI_PERIODIC_SIDES_LENGTH + 1];
static unsigned int sent_length, sends, usb_calls;
static int send_status, usb_status;
static uint8_t active;

static int send(void *context, const uint8_t *message, uint16_t length)
{
    (void)context;
    assert(length <= sizeof sent);
    memcpy(sent, message, length);
    sent_length = length;
    ++sends;
    return send_status;
}

static int usb_active(void *context, uint8_t *value)
{
    (void)context;
    ++usb_calls;
    *value = active;
    return usb_status;
}

static uint8_t state71;
static lumi_sensor_pair pairs[LUMI_SENSOR_KEYS];
static lumi_queue ring;
static uint8_t ring_buffer[64];
static const lumi_periodic_hooks hooks = {NULL, send, usb_active};
static const lumi_periodic_env env = {&state71, pairs, &ring, &hooks};

static void boot(uint16_t size)
{
    memset(pairs, 0, sizeof pairs);
    lumi_queue_init(&ring, ring_buffer, size);
    state71 = 0;
    active = 0;
    send_status = usb_status = LUMI_KEYS_OK;
    sent_length = sends = usb_calls = 0;
}

/* Asserts the ring's next bytes are these, and takes them. */
static void expect_ring(const uint8_t *bytes, uint16_t length)
{
    uint8_t taken[64];

    assert(lumi_queue_used(&ring) >= length);
    lumi_queue_read(&ring, taken, length);
    assert(memcmp(taken, bytes, length) == 0);
}

static void test_sides(void)
{
    static const float values[][3] = {
        /* side, then the two bytes */
        {0.0f, 0x00, 0x00},        {1.9f, 0x00, 0x01},          {127.0f, 0x00, 0x7F},
        {128.0f, 0x01, 0x00},      {16383.99f, 0x7F, 0x7F},     {16384.0f, 0x80, 0x00},
        {40000.0f, 0x38, 0x40},    {-5.0f, 0x00, 0x00},         {-0.0f, 0x00, 0x00},
        {1e10f, 0xFF, 0x7F},       {1e-40f, 0x00, 0x00},        {4294967040.0f, 0xFE, 0x00},
    };
    unsigned int i, n = sizeof values / sizeof values[0];

    boot(64);
    /* State 0: nothing. */
    pairs[0].side[0] = 5.0f;
    assert(lumi_periodic_sides(&env) == LUMI_KEYS_OK);
    assert(sends == 0);
    for (i = 0; i < n; ++i)
        pairs[i / 2].side[i % 2] = values[i][0];
    pairs[23].side[0] = NAN;
    pairs[23].side[1] = INFINITY;
    pairs[22].side[1] = -INFINITY;
    for (state71 = 1; state71 <= 5; state71 = (uint8_t)(state71 + 4)) {
        sends = 0;
        assert(lumi_periodic_sides(&env) == LUMI_KEYS_OK);
        assert(sends == 1 && sent_length == LUMI_PERIODIC_SIDES_LENGTH);
        assert(sent[0] == 0xF0 && sent[1] == 0x00 && sent[2] == 0x21 && sent[3] == 0x10 && sent[4] == 0x71 &&
               sent[5] == 0x40 && sent[6] == 0x00 && sent[103] == 0xF7);
        for (i = 0; i < n; ++i)
            assert(sent[7 + 2 * i] == (uint8_t)values[i][1] && sent[8 + 2 * i] == (uint8_t)values[i][2]);
        for (; i < 44; ++i)
            assert(sent[7 + 2 * i] == 0 && sent[8 + 2 * i] == 0);
        /* -inf, NaN: 0; +inf saturates. */
        assert(sent[7 + 2 * 45] == 0 && sent[8 + 2 * 45] == 0);
        assert(sent[7 + 2 * 46] == 0 && sent[8 + 2 * 46] == 0);
        assert(sent[7 + 2 * 47] == 0xFF && sent[8 + 2 * 47] == 0x7F);
    }
    /* The hook's status comes back. */
    send_status = LUMI_KEYS_UNSUPPORTED;
    assert(lumi_periodic_sides(&env) == LUMI_KEYS_UNSUPPORTED);
    assert(lumi_queue_used(&ring) == 0 && usb_calls == 0);
}

static void test_poll(void)
{
    static const uint8_t both[24] = {0x04, 0xF0, 0x00, 0x21, 0x04, 0x10, 0x78, 0x3C, 0x06, 0x2D, 0xF7, 0x00,
                                     0x04, 0xF0, 0x00, 0x21, 0x04, 0x10, 0x51, 0x01, 0x05, 0xF7, 0x00, 0x00};
    static const uint8_t inactive[12] = {0x04, 0xF0, 0x00, 0x21, 0x04, 0x10, 0x51, 0x00, 0x05, 0xF7, 0x00, 0x00};

    boot(64);
    active = 1;
    assert(lumi_periodic_poll(&env) == LUMI_KEYS_OK);
    assert(usb_calls == 1 && sends == 0);
    expect_ring(both, 24);
    assert(lumi_queue_used(&ring) == 0);
    active = 0;
    assert(lumi_periodic_poll(&env) == LUMI_KEYS_OK);
    expect_ring(both, 12);
    expect_ring(inactive, 12);
    assert(lumi_queue_used(&ring) == 0);
    /* Room for the first message (13 checked) but not then the second (12). */
    boot(14);
    assert(lumi_periodic_poll(&env) == LUMI_KEYS_OK);
    assert(usb_calls == 1);
    expect_ring(both, 12);
    assert(lumi_queue_used(&ring) == 0);
    /* No room for the first: dropped, the second still goes. */
    boot(13);
    active = 1;
    assert(lumi_periodic_poll(&env) == LUMI_KEYS_OK);
    expect_ring(both + 12, 12);
    assert(lumi_queue_used(&ring) == 0);
    /* The hook's failure: the first message queued, the second not. */
    boot(64);
    usb_status = LUMI_KEYS_UNSUPPORTED;
    assert(lumi_periodic_poll(&env) == LUMI_KEYS_UNSUPPORTED);
    expect_ring(both, 12);
    assert(lumi_queue_used(&ring) == 0);
}

static void test_heartbeat(void)
{
    static const uint8_t heartbeat[8] = {0x04, 0xF0, 0x00, 0x21, 0x07, 0x10, 0x50, 0xF7};

    boot(64);
    assert(lumi_periodic_heartbeat(&env) == LUMI_KEYS_OK);
    assert(lumi_periodic_heartbeat(&env) == LUMI_KEYS_OK);
    assert(lumi_queue_used(&ring) == 16);
    expect_ring(heartbeat, 8);
    expect_ring(heartbeat, 8);
    /* 10 checked: a ring of 10 takes nothing, of 11 one. */
    boot(10);
    assert(lumi_periodic_heartbeat(&env) == LUMI_KEYS_OK);
    assert(lumi_queue_used(&ring) == 0);
    boot(11);
    assert(lumi_periodic_heartbeat(&env) == LUMI_KEYS_OK);
    expect_ring(heartbeat, 8);
    assert(lumi_queue_used(&ring) == 0 && sends == 0 && usb_calls == 0);
}

static void test_null(void)
{
    lumi_periodic_env broken = env;

    boot(64);
    state71 = 1;
    assert(lumi_periodic_sides(NULL) == LUMI_KEYS_INVALID);
    assert(lumi_periodic_poll(NULL) == LUMI_KEYS_INVALID);
    assert(lumi_periodic_heartbeat(NULL) == LUMI_KEYS_INVALID);
    broken.pairs = NULL;
    assert(lumi_periodic_sides(&broken) == LUMI_KEYS_INVALID);
    broken = env;
    broken.state71 = NULL;
    assert(lumi_periodic_sides(&broken) == LUMI_KEYS_INVALID);
    broken = env;
    broken.hooks = NULL;
    assert(lumi_periodic_sides(&broken) == LUMI_KEYS_INVALID);
    assert(lumi_periodic_poll(&broken) == LUMI_KEYS_INVALID);
    /* The heartbeat uses no hook. */
    assert(lumi_periodic_heartbeat(&broken) == LUMI_KEYS_OK);
    expect_ring((const uint8_t[]){0x04, 0xF0, 0x00, 0x21, 0x07, 0x10, 0x50, 0xF7}, 8);
    broken = env;
    broken.nordic = NULL;
    assert(lumi_periodic_poll(&broken) == LUMI_KEYS_INVALID);
    assert(lumi_periodic_heartbeat(&broken) == LUMI_KEYS_INVALID);
    /* Task 5 uses no ring. */
    assert(lumi_periodic_sides(&broken) == LUMI_KEYS_OK && sends == 1);
    assert(usb_calls == 0 && lumi_queue_used(&ring) == 0);
}

int main(void)
{
    test_sides();
    test_poll();
    test_heartbeat();
    test_null();
    puts("lumi_periodic: ok");
    return 0;
}
