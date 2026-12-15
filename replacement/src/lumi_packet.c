#include "lumi_packet.h"

#define HEADER_SIZE 6

/* One encoder for both buffer sizes; stock has a copy of it per size. */
typedef struct {
    uint8_t *data;
    int32_t size;
    int32_t *index, *bit;
} cursor;

static inline __attribute__((always_inline)) cursor small(lumi_packet *packet)
{
    cursor at = {packet->data, LUMI_PACKET_SIZE, &packet->index, &packet->bit};

    return at;
}

static inline __attribute__((always_inline)) cursor large(lumi_packet_large *packet)
{
    cursor at = {packet->data, LUMI_PACKET_LARGE_SIZE, &packet->index, &packet->bit};

    return at;
}

static inline __attribute__((always_inline)) void put(cursor at, int32_t index, uint8_t byte)
{
    if (index >= 0 && index < at.size)
        at.data[index] = byte;
}

static inline __attribute__((always_inline)) void merge(cursor at, int32_t index, uint8_t byte)
{
    if (index >= 0 && index < at.size)
        at.data[index] |= byte;
}

static inline __attribute__((always_inline)) void begin_at(cursor at, uint8_t device)
{
    static const uint8_t header[HEADER_SIZE - 1] = {0xF0, 0x00, 0x21, 0x10, 0x77};
    int32_t i;

    for (i = 0; i < HEADER_SIZE - 1; ++i)
        at.data[i] = header[i];
    at.data[HEADER_SIZE - 1] = device & 0x7F;
    *at.index = HEADER_SIZE;
    *at.bit = 0;
}

static inline __attribute__((always_inline)) int room_of(int32_t size, int32_t index, int32_t bit, int32_t bits)
{
    return bits + (index + 2) * 7 + bit <= size * 7;
}

static inline __attribute__((always_inline)) void bits_at(cursor at, uint32_t value, int32_t bits)
{
    for (;;) {
        int32_t index = *at.index, bit = *at.bit;

        if (bit != 0) {
            int32_t take = bits <= 7 - bit ? bits : 7 - bit;

            if (take < 1)
                return;
            merge(at, index, (uint8_t)((((1u << take) - 1u) & value) << bit));
            value >>= take;
            bits -= take;
            if (bit + take == 7) {
                *at.bit = 0;
                *at.index = index + 1;
            } else {
                *at.bit = bit + take;
            }
            if (bits < 1)
                return;
        } else if (bits < 7) {
            put(at, index, (uint8_t)value);
            *at.bit = bits;
            return;
        } else {
            *at.index = index + 1;
            if (bits == 7) {
                put(at, index, (uint8_t)value);
                return;
            }
            put(at, index, (uint8_t)(value & 0x7F));
            value >>= 7;
            bits -= 7;
        }
    }
}

static inline __attribute__((always_inline)) void finish_at(cursor at)
{
    int32_t index, length;

    if (*at.bit != 0) {
        *at.index += 1;
        *at.bit = 0;
    }
    index = *at.index;
    length = index - HEADER_SIZE;
    if (length > at.size - HEADER_SIZE)
        length = at.size - HEADER_SIZE;
    put(at, index, lumi_packet_checksum(at.data + HEADER_SIZE, length < 0 ? 0 : (uint32_t)length));
    put(at, index + 1, 0xF7);
    *at.index = index + 2;
}

static inline __attribute__((always_inline)) uint16_t length_of(int32_t size, int32_t index, int32_t bit)
{
    int32_t length = index + (bit > 0);

    return (uint16_t)(length > size ? size : length);
}

void lumi_packet_begin(lumi_packet *packet, uint8_t device)
{
    begin_at(small(packet), device);
}

void lumi_packet_begin_timed(lumi_packet *packet, uint32_t time, uint8_t device)
{
    begin_at(small(packet), (uint8_t)(device | 0x40));
    bits_at(small(packet), time, 32);
}

int lumi_packet_room(const lumi_packet *packet, int32_t bits)
{
    return room_of(LUMI_PACKET_SIZE, packet->index, packet->bit, bits);
}

void lumi_packet_bits(lumi_packet *packet, uint32_t value, int32_t bits)
{
    bits_at(small(packet), value, bits);
}

void lumi_packet_finish(lumi_packet *packet)
{
    finish_at(small(packet));
}

uint16_t lumi_packet_length(const lumi_packet *packet)
{
    return length_of(LUMI_PACKET_SIZE, packet->index, packet->bit);
}

void lumi_packet_large_begin_timed(lumi_packet_large *packet, uint32_t time, uint8_t device)
{
    begin_at(large(packet), (uint8_t)(device | 0x40));
    bits_at(large(packet), time, 32);
}

int lumi_packet_large_room(const lumi_packet_large *packet, int32_t bits)
{
    return room_of(LUMI_PACKET_LARGE_SIZE, packet->index, packet->bit, bits);
}

void lumi_packet_large_bits(lumi_packet_large *packet, uint32_t value, int32_t bits)
{
    bits_at(large(packet), value, bits);
}

int lumi_packet_large_touch(lumi_packet_large *packet, uint32_t type, uint32_t time,
                            uint32_t key, uint32_t x, uint32_t pressure, uint32_t velocity)
{
    if (!lumi_packet_large_room(packet, 73))
        return 0;
    lumi_packet_large_bits(packet, type, 7);
    lumi_packet_large_bits(packet, time, 5);
    lumi_packet_large_bits(packet, key, 5);
    lumi_packet_large_bits(packet, x, 12);
    lumi_packet_large_bits(packet, 2048, 12);
    lumi_packet_large_bits(packet, pressure, 8);
    lumi_packet_large_bits(packet, 0, 8);
    lumi_packet_large_bits(packet, 0, 8);
    lumi_packet_large_bits(packet, velocity, 8);
    return 1;
}

int lumi_packet_large_pressure(lumi_packet_large *packet, uint32_t key,
                               uint32_t x, uint32_t pressure)
{
    if (!lumi_packet_large_room(packet, 49))
        return 0;
    lumi_packet_large_bits(packet, 17, 7);
    lumi_packet_large_bits(packet, 0, 5);
    lumi_packet_large_bits(packet, key, 5);
    lumi_packet_large_bits(packet, x, 12);
    lumi_packet_large_bits(packet, 2048, 12);
    lumi_packet_large_bits(packet, pressure, 8);
    return 1;
}

void lumi_packet_large_finish(lumi_packet_large *packet)
{
    finish_at(large(packet));
}

uint16_t lumi_packet_large_length(const lumi_packet_large *packet)
{
    return length_of(LUMI_PACKET_LARGE_SIZE, packet->index, packet->bit);
}

uint8_t lumi_packet_checksum(const uint8_t *data, uint32_t length)
{
    uint32_t sum = length, i;

    for (i = 0; i < length; ++i)
        sum = (sum & 0xFF) + ((data[i] + (sum & 0xFF) * 2) & 0xFF);
    return (uint8_t)(sum & 0x7F);
}
