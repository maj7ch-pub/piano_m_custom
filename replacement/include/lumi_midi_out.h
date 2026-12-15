/* Stock's MIDI output below its senders: the raw sender with its SysEx
 * collector and duplicate filter, and the router onto the USB and Nordic queues
 * (lumi_queue.h) with the USB channel remap and the LED key tracking it feeds.
 * Every MIDI message stock sends passes through here. Not a device driver: the
 * caller drains the queues.
 *
 * Stock baseline, defects included (docs/STOCK_QUIRKS.md):
 * - A message starting F0, and any message while a SysEx is open, goes to the
 *   collector, which holds 128 bytes. A first byte F7 ends nothing. A SysEx
 *   still open at 128 bytes stays there: from then on every message, SysEx
 *   included, goes straight to the filter and the router.
 * - A completed SysEx is routed again in a ROLI envelope of type 0x79, which
 *   the router always drops; on the master block its inner bytes are first
 *   routed as one short message.
 * - F0 F7 within one call: stock overwrites its stack and does not return.
 *   Here LUMI_KEYS_UNSUPPORTED, with nothing changed.
 * - On the USB master, channel messages on USB port 0's channels are moved
 *   onto channel slots; one finding no slot, or a note-on finding 32 notes
 *   sounding, is dropped for USB and the Nordic alike. The move rewrites the
 *   caller's status byte, and the Nordic and the LED tracking get it too.
 */
#ifndef LUMI_MIDI_OUT_H
#define LUMI_MIDI_OUT_H

#include "lumi_chord.h"
#include "lumi_queue.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_MIDI_OUT_SYSEX_SIZE 128
#define LUMI_MIDI_OUT_POLY_SLOTS 24
#define LUMI_MIDI_OUT_LED_KEYS 24
/* The port table in stock's layout: a channel range byte per port 0..0x40
 * (first | last << 4, zero-based), 32 channel slots (port, channel, count from
 * 0x80; count 0 free), then 32 sounding notes (port, channel, note; channel 255
 * free). Stock indexes it with any port byte unchecked, so ports above 0x40
 * reach the slots, as here.
 */
#define LUMI_MIDI_OUT_PORTS 0x41
#define LUMI_MIDI_OUT_CHANNEL_SLOTS 32
#define LUMI_MIDI_OUT_SOUNDING 32
#define LUMI_MIDI_OUT_PORT_TABLE (LUMI_MIDI_OUT_PORTS + 3 * (LUMI_MIDI_OUT_CHANNEL_SLOTS + LUMI_MIDI_OUT_SOUNDING))

/* Optional call-time inputs for a connected application. The scalar config
 * below remains the offline/snapshot API when inputs is NULL. A non-NULL
 * provider must have a read function, remain valid for every nested send and
 * return the current value, not a registration-time copy. No ownership or
 * state copy-back is transferred. This does not model interrupt atomicity. */
typedef enum {
    LUMI_MIDI_OUT_USB_ACTIVE,
    LUMI_MIDI_OUT_MASTER,
    LUMI_MIDI_OUT_USB_CHANNELS,
    LUMI_MIDI_OUT_SLIDE_CC,
    LUMI_MIDI_OUT_OCTAVE,
    LUMI_MIDI_OUT_TRANSPOSE,
    LUMI_MIDI_OUT_TOPOLOGY_OCTAVE
} lumi_midi_out_input;

typedef struct {
    void *context;
    int32_t (*read)(void *context, lumi_midi_out_input input);
} lumi_midi_out_inputs;

/* What stock reads on each send. */
typedef struct {
    uint8_t usb_active;   /* USB OTG session bit set and USB device state below 10 */
    uint8_t master;       /* this block is the master (stock 0x08026F4C) */
    uint8_t usb_channels; /* stock 0x2000766A: USB port 0's channel range byte, boot 0xF1 */
    int32_t slide_cc;     /* config 6 */
    int32_t octave, transpose, topology_octave; /* config 4, 5, 8: the lowest LED key's note */
    const lumi_midi_out_inputs *inputs;
} lumi_midi_out_config;

/* Resolve one input where it is used, preserving short-circuit gates. */
int32_t lumi_midi_out_value(const lumi_midi_out_config *config, lumi_midi_out_input input);

typedef struct {
    int32_t counter;          /* below 32 a bend is sent; from 32 it only becomes the target */
    uint16_t current, target;
} lumi_midi_out_bend;

typedef struct {
    lumi_queue *usb, *nordic;
    uint16_t usb_held, nordic_held;  /* nonzero: short messages for that queue are skipped */
    /* Duplicate filter, per zero-based channel; 255 (0xFFFF) after a reset. */
    uint8_t filter;                  /* nonzero: on */
    uint16_t last_bend[16];          /* data1 | data2 << 8 */
    uint8_t last_pressure[16];
    uint8_t last_slide[16];          /* of controller config 6 */
    uint8_t poly[LUMI_MIDI_OUT_POLY_SLOTS][3]; /* note, pressure, channel; note 255 free */
    uint8_t sysex[LUMI_MIDI_OUT_SYSEX_SIZE];
    uint8_t sysex_length;
    lumi_midi_out_bend bend[16];
    uint8_t ports[LUMI_MIDI_OUT_PORT_TABLE];
    /* LED key tracking: the note each key shows (255 none), a changed flag, and
     * the notes switched on, a bit each. */
    uint8_t key_note[LUMI_MIDI_OUT_LED_KEYS];
    uint8_t keys_changed;
    uint32_t notes[4];
    uint32_t key_colour[LUMI_MIDI_OUT_LED_KEYS]; /* stock 0x2000FBA8: set by MIDI input's note-ons */
    lumi_chord *chord; /* slide values sent are recorded here (lumi_chord_slide) */
} lumi_midi_out;

/* Not USB-active, not master, USB channels 1..15, slide CC 74, no octave shift. */
void lumi_midi_out_config_defaults(lumi_midi_out_config *config);

/* Stock's boot state. A queue may be NULL: nothing is queued for it. */
void lumi_midi_out_init(lumi_midi_out *out, lumi_queue *usb, lumi_queue *nordic, lumi_chord *chord);

/* lumi_midi_out_init's parts, which leave the queues, the held counts and the
 * chord as they are; stock's constructor writes them at three points
 * (0x0802EA8C on): the filter, channels, SysEx and bends (0x0802EC3C on); the
 * port table and sounding notes (0x0802EAAA); the key LEDs (0x0802F916 on).
 */
void lumi_midi_out_init_filter(lumi_midi_out *out);
void lumi_midi_out_init_ports(lumi_midi_out *out);
void lumi_midi_out_init_leds(lumi_midi_out *out);

/* All senders return LUMI_KEYS_OK, also when stock sends nothing;
 * LUMI_KEYS_UNSUPPORTED where stock does not return (F0 F7, above), with
 * nothing changed; LUMI_KEYS_INVALID for a NULL pointer.
 */

/* Three bytes as given. */
int lumi_midi_out_send(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t status, uint8_t data1,
                       uint8_t data2);

/* Two bytes. Stock's buffer holds bits 16..23 of its status argument as a
 * third byte, which the filter and the slide record read.
 */
int lumi_midi_out_send_two(lumi_midi_out *out, const lumi_midi_out_config *config, uint32_t status,
                           uint8_t data);

/* Channel and values masked to 4 and 7 bits. */
int lumi_midi_out_control(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t channel,
                          uint8_t control, uint8_t value);
int lumi_midi_out_poly_pressure(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t channel,
                                uint8_t note, uint8_t pressure);

/* Through the channel's bend record: sent and made current while its counter
 * is below 32, else only made the target. LUMI_KEYS_INVALID for a channel
 * above 15.
 */
int lumi_midi_out_pitch_bend(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t channel,
                             uint16_t value);

/* Any message. message: length bytes and at least 3, as stock reads three
 * whatever the length; the USB channel remap may rewrite message[0].
 */
int lumi_midi_out_raw(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t *message,
                      uint32_t length);

/* The router alone, as the raw sender calls it: nothing for length 0. */
int lumi_midi_out_route(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t *message,
                        uint16_t length);

/* Forgets the channel's last bend, pressure and slide value, and every poly
 * pressure of all channels. LUMI_KEYS_INVALID for a channel above 15.
 */
int lumi_midi_out_reset_channel(lumi_midi_out *out, uint8_t channel);

/* The router's parts that MIDI input calls as well. They check no pointer. */

/* Stock 0x080291A8, also the port table's note-off callback: the message as
 * one USB event, when USB-active and master.
 */
void lumi_midi_out_send_usb(lumi_midi_out *out, const lumi_midi_out_config *config, const uint8_t *message,
                            uint16_t length);

/* Stock 0x0802A504: a note-on takes the first free sounding entry, 0 when
 * there is none; a note-off frees the first entry matching it.
 */
int lumi_midi_out_track_sounding(lumi_midi_out *out, const uint8_t *message, uint8_t port);

/* Stock 0x0802A33C: frees the port's channel slots. */
void lumi_midi_out_clear_port(lumi_midi_out *out, uint8_t port);

/* Stock 0x0802A564: the port's channel slots and sounding notes for the
 * message, which may get the slot's channel; 0 drops it.
 */
int lumi_midi_out_port_filter(lumi_midi_out *out, uint8_t *message, uint16_t length, uint8_t port);

/* Stock 0x0802A6D8: a new channel range low..high (zero-based) for the port. */
void lumi_midi_out_set_range(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t port, uint8_t low,
                             uint8_t high);

/* Stock 0x080298F0: LED key tracking for statuses below 0xA0. With colour
 * nonzero, a note-on on a key also stores entry velocity of stock's 256-word
 * colour table as that key's colour.
 */
void lumi_midi_out_track_keys(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t status, uint8_t note,
                              uint8_t velocity, int colour);

#ifdef __cplusplus
}
#endif

#endif
