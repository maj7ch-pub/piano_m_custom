/* TEST ONLY: oracle. Stock's start-up constructor through the address map, or
 * one of its callees: not in the image (build_application.py's ORACLE).
 * scripts/construct_direct_differential.py checks lumi_application_construct.c
 * against it. */
#include "lumi_queue_shared.h"

#include <stddef.h>

static uint32_t read_at(const lumi_address_bus *bus, uint32_t at, unsigned int size)
{
    return bus->read(bus->context, at, size);
}

static void write_at(const lumi_address_bus *bus, uint32_t at, unsigned int size, uint32_t value)
{
    bus->write(bus->context, at, size, value);
}

/* Stock 0x08022A78 and 0x08022A5C. The count read unconditionally enables
 * interrupts afterwards, as stock does; delivery/interleaving is not modeled
 * by the address bus. The low halfword arithmetic also applies to dirty RAM. */
static int room(const lumi_address_bus *bus, uint32_t queue, uint32_t length)
{
    uint32_t read, write, used;

    if (queue == 0 || read_at(bus, queue + 4, 2) == 0)
        return 0;
#if defined(__arm__)
    __asm volatile("cpsid i" ::: "memory");
#endif
    read = read_at(bus, queue + 6, 2);
    write = read_at(bus, queue + 8, 2);
#if defined(__arm__)
    __asm volatile("cpsie i" ::: "memory");
#endif
    used = (write - read) & 0xFFFFu;
    if (used & 0x8000u)
        used = (read_at(bus, queue + 4, 2) + used) & 0xFFFFu;
    return used + length < read_at(bus, queue + 4, 2);
}

/* The single-byte and multi-byte append have different metadata read orders
 * and both reread the producer after writing the buffer (which may alias it).
 * Stock 0x08022A1A and 0x080229F0. */
static void put(const lumi_address_bus *bus, uint32_t queue, uint8_t value)
{
    uint32_t write = read_at(bus, queue + 8, 2);
    uint32_t size = read_at(bus, queue + 4, 2);
    uint32_t buffer = read_at(bus, queue, 4);

    write_at(bus, buffer + write, 1, value);
    write = (read_at(bus, queue + 8, 2) + 1) & 0xFFFFu;
    write_at(bus, queue + 8, 2, write < size ? write : 0);
}

static void append(const lumi_address_bus *bus, uint32_t queue, const uint8_t *data, uint32_t length)
{
    uint32_t size = read_at(bus, queue + 4, 2);
    uint32_t buffer = read_at(bus, queue, 4), write, i;

    for (i = 0; i < length; ++i) {
        write = read_at(bus, queue + 8, 2);
        write_at(bus, buffer + write, 1, data[i]);
        write = (read_at(bus, queue + 8, 2) + 1) & 0xFFFFu;
        write_at(bus, queue + 8, 2, write < size ? write : 0);
    }
}

int lumi_queue_sysex_shared(const lumi_address_bus *bus, uint32_t queue,
                            const uint8_t *message, uint16_t length)
{
    int32_t left = length < 0x8000 ? length : (int32_t)length - 0x10000;

    if (bus == NULL || bus->read == NULL || bus->write == NULL || message == NULL)
        return 0;
    if (!room(bus, queue, ((uint32_t)length + 2) * 4 / 3 & 0xFFFFu))
        return 0;
    if (length == 1) {
        put(bus, queue, 7);
        put(bus, queue, 0xF0);
        put(bus, queue, message[0]);
        put(bus, queue, 0xF7);
        return 1;
    }
    for (; left > 3; left -= 3, message += 3) {
        put(bus, queue, 4);
        append(bus, queue, message, 3);
    }
    if (left == 3) {
        put(bus, queue, 7);
        append(bus, queue, message, 3);
    } else if (left == 2) {
        put(bus, queue, 6);
        append(bus, queue, message, 2);
        put(bus, queue, 0);
    } else if (left == 1) {
        put(bus, queue, 5);
        put(bus, queue, message[0]);
        put(bus, queue, 0);
        put(bus, queue, 0);
    }
    return 1;
}
