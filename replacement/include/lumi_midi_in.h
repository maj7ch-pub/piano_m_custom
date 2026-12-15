/* Stock's MIDI input: the USB-MIDI event parser that the Nordic link's input
 * and the host's each run, the router and handler for the SysEx messages they
 * complete, and the short messages to the MIDI clock, to LittleFoot (as events,
 * with stock's RPN and NRPN assembly) and to the LED key tracking, forwarded
 * between the host and the Nordic. Not a device driver: the caller fills the
 * input queues and drains lumi_midi_out's.
 *
 * Stock baseline (docs/STOCK_QUIRKS.md):
 * - Without a topology naming this block master, USB input is dropped.
 * - F2, F8 and FA to FC go to the clock only; controllers 6, 38 and 98 to 101
 *   only to the RPN assembly. Controller 38 counts only before 6.
 * - From USB, a 0x71 message is queued to the Nordic twice. A 0x2B message
 *   (after 0x71 5) and 0x78 3C 31 run the handler twice and reply twice.
 * - 0x4A programs the OTP word once and leaves FLASH_CR.PG set.
 * - A resync zeroes the queue's write offset as well as its read offset.
 * - A SysEx longer than its parser's buffer runs on past it: the USB parser's
 *   into the Nordic parser's buffer. Past the Nordic parser's buffer stock
 *   writes on into other RAM; here LUMI_KEYS_UNSUPPORTED.
 */
#ifndef LUMI_MIDI_IN_H
#define LUMI_MIDI_IN_H

#include "lumi_clock.h"
#include "lumi_config.h"
#include "lumi_midi_out.h"
#include "lumi_topology.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_MIDI_IN_BUFFER 0x312
#define LUMI_MIDI_IN_LEDS 24

/* The bus addresses the handler reads and writes. */
#define LUMI_MIDI_IN_SERIAL 0x0803CFECu /* 20 bytes, the 0x48 reply */
#define LUMI_MIDI_IN_OTP 0x1FFF7800u
#define LUMI_MIDI_IN_FLASH_KEYR 0x40023C04u
#define LUMI_MIDI_IN_FLASH_SR 0x40023C0Cu
#define LUMI_MIDI_IN_FLASH_CR 0x40023C10u
#define LUMI_MIDI_IN_OTG_DCTL 0x804u    /* from usb_base */
#define LUMI_MIDI_IN_OTG_GAHBCFG 0x8u   /* from usb_base */
#define LUMI_MIDI_IN_TICK 0x20010478u   /* 10 kHz */

/* Reads (size 1 or 4) and 32-bit writes at stock's addresses. */
typedef struct {
    void *context;
    uint32_t (*read)(void *context, uint32_t address, unsigned int size);
    void (*write)(void *context, uint32_t address, uint32_t value);
} lumi_midi_in_bus;

/* What stock calls that lives elsewhere. */
typedef struct {
    lumi_event_queue events; /* stock 0x0802C494, LittleFoot's events */
    void *context;
    void (*packet)(void *context, const uint8_t *message, uint16_t length); /* host packets, 0x0802E17C */
    void (*button)(void *context, uint32_t button, uint32_t down);          /* 0x0802464C */
    /* 0x52: 0x0802B45C(key, 0) for 24 keys, 0x0802B788, the wait for
     * 0x20001748, the program save 0x0802D05C and the block save 0x0802D128. */
    void (*save)(void *context);
} lumi_midi_in_hooks;

/* What stock reads besides its own state. */
typedef struct {
    lumi_midi_out *out;
    /* usb_active and what the router reads; the master flag and USB port 0's
     * range come from the topology as it is at each send. */
    const lumi_midi_out_config *route;
    lumi_topology *topology;
    lumi_clock *clock;
    lumi_config_table *table;
    const lumi_midi_in_bus *bus;
    const lumi_midi_in_hooks *hooks;
    uint32_t tick; /* stock 0x200102F8, ms */
} lumi_midi_in_env;

/* Stock's parser objects: Nordic 0x2000015C, USB 0x20000198. */
typedef struct {
    uint16_t offset;   /* +0: the buffer, from lumi_midi_in.buffer */
    uint16_t capacity; /* +4 */
    uint32_t source;   /* +8: 0 Nordic, 1 USB */
    uint16_t length;   /* +0xC */
    uint8_t running;   /* +0xE: running status */
    uint8_t first;     /* +0xF: the first data byte */
    uint8_t state;     /* +0x10: 0 idle, 1 status, 2 first data byte, 3 SysEx */
    uint8_t count;     /* +0x11: data bytes of the running status */
    uint8_t sysex;     /* +0x12: a SysEx began with a code 4 event */
} lumi_midi_in_parser;

/* Per channel (stock 0x200036BE). */
typedef struct {
    uint8_t msb, lsb; /* the parameter, 255 unset */
    uint8_t kind;     /* 1 RPN, 0 NRPN */
    uint8_t data_lsb; /* controller 38 */
} lumi_midi_in_rpn;

typedef struct {
    /* The USB parser's buffer (stock 0x2001047C), then the Nordic's (0x2001078E). */
    uint8_t buffer[2 * LUMI_MIDI_IN_BUFFER];
    lumi_midi_in_parser nordic, usb;
    lumi_midi_in_rpn rpn[16];
    uint8_t rpn_channel;    /* 0x200036B8: the last RPN event's */
    uint16_t rpn_parameter; /* 0x200036BA */
    uint16_t rpn_value;     /* 0x200036BC */
    uint32_t leds[2][LUMI_MIDI_IN_LEDS]; /* 0x2001036C: 0x2B colours by layer and key */
    uint8_t state71;          /* 0x2000FA5A: the last 0x71 value up to 5 */
    uint8_t settings[16];     /* 0x2000FA5C: 0x78 3D 30 */
    uint8_t settings_changed; /* 0x2000FA87: 0x78 3D 37 */
    /* 0x20006784, 0x20006787, 0x20006786: the host asked for 0x78 3E 2D, 2F, 28. */
    uint8_t asked_2d, asked_2f, asked_28;
    uint8_t device;         /* 0x200102F4: this block's device byte */
    uint8_t mode;           /* 0x20000062 */
    uint32_t usb_mode;      /* 0x2001045C */
    uint32_t usb_cluster;   /* 0x20010460 */
    uint8_t usb_connected;  /* 0x2001046C */
    uint32_t usb_word;      /* 0x20010470 */
    uint32_t usb_base;      /* 0x20010474: the OTG core */
    uint32_t activity;      /* 0x200012A8: ms of the last note message */
    uint8_t saving;         /* 0x2000126F */
    uint8_t topology_due;   /* 0x20004004 */
} lumi_midi_in;

/* Stock's boot state. */
void lumi_midi_in_init(lumi_midi_in *in);

/* lumi_midi_in_init's RPN state alone, as stock's constructor writes it
 * (0x200036B8..0x200036FD, from 0x0802EC3C on). */
void lumi_midi_in_init_rpn(lumi_midi_in *in);

/* Each returns LUMI_KEYS_OK; LUMI_KEYS_UNSUPPORTED where stock reads or writes
 * past its buffers (lumi_topology.h and above), which stops the parsing there;
 * LUMI_KEYS_INVALID for a NULL pointer, with nothing done.
 */

/* Stock 0x08029060: the Nordic link's input. */
int lumi_midi_in_nordic(lumi_midi_in *in, lumi_queue *queue, const lumi_midi_in_env *env);

/* Stock 0x08029054: the host's input. */
int lumi_midi_in_usb(lumi_midi_in *in, lumi_queue *queue, const lumi_midi_in_env *env);

/* Stock's router 0x0802A7A4, which a completed SysEx goes to, as from source
 * (0 Nordic, 1 USB). Stock reads past the length: inside in->buffer up to its
 * end, else up to length. A 0x79 message from the Nordic gets F0 written over
 * its byte 4.
 */
int lumi_midi_in_route(lumi_midi_in *in, uint32_t source, uint8_t *message, uint16_t length,
                       const lumi_midi_in_env *env);

#ifdef __cplusplus
}
#endif

#endif
