/* Stock's BLOCKS packet builder: a ROLI SysEx of type 0x77 with a device
 * byte, then fields packed least significant bit first at 7 bits per byte, a
 * 7-bit checksum and F7, in a 64-byte buffer. Stock sends config changes to
 * the host and to the other blocks of a cluster this way. Its key task's host
 * report uses the same builder over a 256-byte buffer: lumi_packet_large.
 *
 * Stock baseline:
 * - A field that starts a byte with fewer than 8 bits left stores the whole
 *   low byte of its value there, unmasked; the next field's bits are OR-ed in.
 * - Stock checks nothing while writing; its callers check the room first.
 *   Here bytes past the buffer are not written, and the length stops at it.
 */
#ifndef LUMI_PACKET_H
#define LUMI_PACKET_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_PACKET_SIZE 64

typedef struct {
    uint8_t data[LUMI_PACKET_SIZE];
    int32_t index; /* the byte being written */
    int32_t bit;   /* bits already in it */
} lumi_packet;

/* F0 00 21 10 77, then device & 0x7F. */
void lumi_packet_begin(lumi_packet *packet, uint8_t device);

/* The header with device | 0x40 (also for USB, at the router), then time as
 * 32 bits.
 */
void lumi_packet_begin_timed(lumi_packet *packet, uint32_t time, uint8_t device);

/* 1 when bits more still fit: bits + (index + 2) * 7 + bit < 449. */
int lumi_packet_room(const lumi_packet *packet, int32_t bits);

/* The low bits of value. */
void lumi_packet_bits(lumi_packet *packet, uint32_t value, int32_t bits);

/* Closes an open byte, then the checksum of the bytes after the header, and F7. */
void lumi_packet_finish(lumi_packet *packet);

/* Bytes to send, an open byte included, as 16 bits. */
uint16_t lumi_packet_length(const lumi_packet *packet);

#define LUMI_PACKET_LARGE_SIZE 256

/* Stock's 256-byte copy of the builder (0x0802B1A4, 0x08024760, 0x0802477E,
 * 0x080247FA, 0x080245E6: the same code with the index at +0x100), for the
 * host report of the key task 0x080262C0.
 */
typedef struct {
    uint8_t data[LUMI_PACKET_LARGE_SIZE];
    int32_t index;
    int32_t bit;
} lumi_packet_large;

void lumi_packet_large_begin_timed(lumi_packet_large *packet, uint32_t time, uint8_t device);

/* 1 when bits more still fit: bits + (index + 2) * 7 + bit <= 0x700. */
int lumi_packet_large_room(const lumi_packet_large *packet, int32_t bits);

void lumi_packet_large_bits(lumi_packet_large *packet, uint32_t value, int32_t bits);

/* Stock 0x0802C9A0: touch record, only when 73 bits fit. The unused input
 * coordinates/velocities in stock's ABI are not arguments here: y is 2048,
 * the two intermediate velocity fields are zero. Returns 1 if appended. */
int lumi_packet_large_touch(lumi_packet_large *packet, uint32_t type, uint32_t time,
                            uint32_t key, uint32_t x, uint32_t pressure, uint32_t velocity);
/* The held path's inline 49-bit record (type 17, time 0, y 2048). */
int lumi_packet_large_pressure(lumi_packet_large *packet, uint32_t key,
                               uint32_t x, uint32_t pressure);
void lumi_packet_large_finish(lumi_packet_large *packet);
uint16_t lumi_packet_large_length(const lumi_packet_large *packet);

/* Starts at length; c += (byte + 2c) & 0xFF over the low byte of c; then & 0x7F. */
uint8_t lumi_packet_checksum(const uint8_t *data, uint32_t length);

#ifdef __cplusplus
}
#endif

#endif
