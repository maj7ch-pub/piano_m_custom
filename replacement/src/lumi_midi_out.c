#include "lumi_midi_out.h"
#include "lumi_diag.h"
#include "lumi_fix.h"
#include "lumi_pace.h"

#include <stddef.h>

#define NO_SLOT 0xFFu

static const uint8_t envelope_header[] = {0xF0, 0x00, 0x21, 0x10, 0x79};

static uint8_t *channel_slot(lumi_midi_out *out, unsigned int i)
{
    return out->ports + LUMI_MIDI_OUT_PORTS + 3 * i;
}

static uint8_t *sounding_entry(lumi_midi_out *out, unsigned int j)
{
    return out->ports + LUMI_MIDI_OUT_PORTS + 3 * (LUMI_MIDI_OUT_CHANNEL_SLOTS + j);
}

void lumi_midi_out_config_defaults(lumi_midi_out_config *config)
{
    config->usb_active = 0;
    config->master = 0;
    config->usb_channels = 0xF1;
    config->slide_cc = 74;
    config->octave = 0;
    config->transpose = 0;
    config->topology_octave = 0;
    config->inputs = NULL;
}

int32_t lumi_midi_out_value(const lumi_midi_out_config *config, lumi_midi_out_input input)
{
    if (config->inputs != NULL)
        return config->inputs->read(config->inputs->context, input);
    switch (input) {
    case LUMI_MIDI_OUT_USB_ACTIVE: return config->usb_active;
    case LUMI_MIDI_OUT_MASTER: return config->master;
    case LUMI_MIDI_OUT_USB_CHANNELS: return config->usb_channels;
    case LUMI_MIDI_OUT_SLIDE_CC: return config->slide_cc;
    case LUMI_MIDI_OUT_OCTAVE: return config->octave;
    case LUMI_MIDI_OUT_TRANSPOSE: return config->transpose;
    case LUMI_MIDI_OUT_TOPOLOGY_OCTAVE: return config->topology_octave;
    }
    return 0; /* no caller supplies an input outside this enum */
}

void lumi_midi_out_init_filter(lumi_midi_out *out)
{
    unsigned int i;

    out->filter = 1;
    for (i = 0; i < 16; ++i)
        (void)lumi_midi_out_reset_channel(out, (uint8_t)i);
    for (i = 0; i < LUMI_MIDI_OUT_SYSEX_SIZE; ++i)
        out->sysex[i] = 0;
    out->sysex_length = 0;
    for (i = 0; i < 16; ++i) {
        out->bend[i].counter = 0;
        out->bend[i].current = out->bend[i].target = 0x2000;
    }
}

void lumi_midi_out_init_ports(lumi_midi_out *out)
{
    unsigned int i;

    for (i = 0; i < LUMI_MIDI_OUT_PORT_TABLE; ++i)
        out->ports[i] = 0;
    out->ports[0] = 0xF1;
    for (i = 0; i < LUMI_MIDI_OUT_SOUNDING; ++i)
        sounding_entry(out, i)[1] = 0xFF;
}

void lumi_midi_out_init_leds(lumi_midi_out *out)
{
    unsigned int i;

    for (i = 0; i < LUMI_MIDI_OUT_LED_KEYS; ++i) {
        out->key_note[i] = 0xFF;
        out->key_colour[i] = 0xFFFFFFFFu;
    }
    out->keys_changed = 1;
    for (i = 0; i < 4; ++i)
        out->notes[i] = 0;
}

void lumi_midi_out_init(lumi_midi_out *out, lumi_queue *usb, lumi_queue *nordic, lumi_chord *chord)
{
    out->usb = usb;
    out->nordic = nordic;
    out->usb_held = out->nordic_held = 0;
    lumi_midi_out_init_filter(out);
    lumi_midi_out_init_ports(out);
    lumi_midi_out_init_leds(out);
    out->chord = chord;
}

void lumi_midi_out_send_usb(lumi_midi_out *out, const lumi_midi_out_config *config, const uint8_t *message,
                            uint16_t length)
{
    int32_t active = config->inputs != NULL ?
        config->inputs->read(config->inputs->context, LUMI_MIDI_OUT_USB_ACTIVE) : config->usb_active;

    if (active) {
        int32_t master = config->inputs != NULL ?
            config->inputs->read(config->inputs->context, LUMI_MIDI_OUT_MASTER) : config->master;

        if (master) {
            if (!lumi_queue_push_event(out->usb, out->usb_held, message[0], length < 2 ? 0 : message[1],
                                       length < 3 ? 0 : message[2]))
                LUMI_DIAG_DROP(LUMI_DIAG_USB_PUSH);
        } else {
            LUMI_DIAG_DROP(LUMI_DIAG_SEND_INACTIVE);
        }
    } else {
        LUMI_DIAG_DROP(LUMI_DIAG_SEND_INACTIVE);
    }
}

int lumi_midi_out_track_sounding(lumi_midi_out *out, const uint8_t *message, uint8_t port)
{
    uint8_t status = message[0], *entry;
    uint8_t *const end = sounding_entry(out, LUMI_MIDI_OUT_SOUNDING);

    switch (status & 0xF0u) {
    case 0x80: {
        uint8_t channel = status & 0x0F, note = message[1];
        uint32_t wanted = (uint32_t)port << 8 | (uint32_t)channel << 16 | (uint32_t)note << 24;
        for (entry = sounding_entry(out, 0); entry != end; entry += 3) {
            uint32_t actual;
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
            /* Copy from the complete object's representation, not beyond the
             * ports array. The fourth byte exists even for the final entry
             * (key_note follows); its value is discarded. No aligned-word or
             * aliasing assumption is made about these three-byte records.
             */
            const unsigned char *bytes = (const unsigned char *)out;
            size_t offset = offsetof(lumi_midi_out, ports) + (size_t)(entry - out->ports);
            __builtin_memcpy(&actual, bytes + offset, sizeof actual);
            actual <<= 8;
#else
            actual = (uint32_t)entry[0] << 8 | (uint32_t)entry[1] << 16 | (uint32_t)entry[2] << 24;
#endif
            if (actual == wanted) {
                entry[0] = 0;
                entry[1] = 0xFF;
                entry[2] = 0;
                return 1;
            }
        }
        break;
    }
    case 0x90: {
        uint8_t channel = status & 0x0F, note = message[1];
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        uint16_t prefix = (uint16_t)((uint16_t)channel << 8 | port);
#endif
        for (entry = sounding_entry(out, 0); entry != end; entry += 3) {
            if (entry[1] == 0xFF) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
                __builtin_memcpy(entry, &prefix, sizeof prefix);
#else
                entry[0] = port;
                entry[1] = channel;
#endif
                entry[2] = note;
                return 1;
            }
        }
        return 0;
    }
    }
    return 1;
}

void lumi_midi_out_clear_port(lumi_midi_out *out, uint8_t port)
{
    uint8_t *slot;
    unsigned int i;

    for (i = 0; i < LUMI_MIDI_OUT_CHANNEL_SLOTS; ++i) {
        slot = channel_slot(out, i);
        if (slot[0] == port)
            slot[0] = slot[1] = slot[2] = 0;
    }
}

/* The message through slot i when the slot is this port's and channel's: the
 * count follows note-ons and note-offs, an emptied lower slot takes over its
 * upper one, and the status gets channel i & 15. 0 for another slot.
 */
static int remap(lumi_midi_out *out, uint8_t *message, uint8_t port, unsigned int i)
{
    uint8_t channel = message[0] & 0x0F, type = message[0] & 0xF0;
    uint8_t *slot = channel_slot(out, i), *upper;

    if (slot[2] == 0 || slot[0] != port || slot[1] != channel)
        return 0;
    if (type == 0x80) {
        slot[2] = (uint8_t)(slot[2] - 1);
        if (slot[2] <= 0x80) {
            slot[0] = slot[1] = slot[2] = 0;
            if (i < 16) {
                upper = channel_slot(out, i + 16);
                slot[0] = upper[0];
                slot[1] = upper[1];
                slot[2] = upper[2];
                upper[0] = upper[1] = upper[2] = 0;
            }
        }
    } else if (type == 0x90) {
        slot[2] = (uint8_t)(slot[2] + 1);
    }
    message[0] = (uint8_t)((i & 0x0F) | type);
    return 1;
}

/* Stock's port filter: a channel message on a channel in the port's range goes
 * through the slot holding that channel, else a newly claimed one: the
 * channel's own, the first free in the range, an upper slot k + 16 whose lower
 * slot k is this port's, or the last free upper slot. Then the sounding notes.
 * 0 drops the message.
 */
/* Claims a slot for the channel message of the given original status, as the
 * port filter does once no slot holds its channel; 0 when none is free.
 */
static __attribute__((noinline)) int claim_slot(lumi_midi_out *out, uint8_t *message, uint8_t port,
                                                uint8_t status, uint8_t range)
{
    uint8_t channel = status & 0x0F, low = range & 0x0F, high = range >> 4, *slot;
    unsigned int i, k, last;

    if (channel_slot(out, channel)[2] == 0) {
        i = channel;
    } else {
        for (k = low; k <= high && channel_slot(out, k)[2] != 0; ++k)
            ;
        if (k <= high) {
            i = k;
        } else {
            last = NO_SLOT;
            for (k = low; k <= high; ++k) {
                if (channel_slot(out, k + 16)[2] != 0)
                    continue;
                last = k;
                if (channel_slot(out, k)[0] == port)
                    break;
            }
            if (last == NO_SLOT)
                return 0;
            i = last + 16;
        }
    }
    slot = channel_slot(out, i);
    slot[0] = port;
    slot[1] = channel;
    slot[2] = 0x80;
    (void)remap(out, message, port, i);
    return 1;
}

int lumi_midi_out_port_filter(lumi_midi_out *out, uint8_t *message, uint16_t length, uint8_t port)
{
    uint8_t range = out->ports[port], status = message[0];
    unsigned int i;
    int off = 0;

    if ((range & 0x0F) == range >> 4 || length == 0)
        return 1;
    /* Stock counts a note-on with velocity 0 as a note sounding: its channel slot and its
     * sounding entry are never given back. Fixed (O7): counted as the note-off it is, and
     * passed on as it came, on the channel the filter gives it. */
    if (LUMI_FIX_O7 && length == 3 && (status & 0xF0) == 0x90 && message[2] == 0) {
        message[0] = status ^= 0x10;
        off = 1;
    }
    if (status <= 0xEF && (status & 0xF0) >= 0x80 && (status & 0x0F) >= (range & 0x0F) &&
        (status & 0x0F) <= range >> 4 &&
        !remap(out, message, port, status & 0x0F)) {
        for (i = 0; i < LUMI_MIDI_OUT_CHANNEL_SLOTS && !remap(out, message, port, i); ++i)
            ;
        if (i == LUMI_MIDI_OUT_CHANNEL_SLOTS && !claim_slot(out, message, port, status, range))
            return 0;
    }
    if (length == 1)
        return 1;
    if (off) {
        off = lumi_midi_out_track_sounding(out, message, port);
        message[0] ^= 0x10;
        return off;
    }
    return lumi_midi_out_track_sounding(out, message, port);
}

/* A changed range ends the port's sounding notes over USB (none for port 0)
 * and frees its slots.
 */
static __attribute__((noinline)) void change_range(lumi_midi_out *out, const lumi_midi_out_config *config,
                                                   uint8_t port, uint8_t low, uint8_t high)
{
    uint8_t note_off[3], *entry, *slot;
    unsigned int j;

    /* Port 0 matches no entry, whose port byte must be nonzero to count. */
    for (j = 0; port != 0 && j < LUMI_MIDI_OUT_SOUNDING; ++j) {
        entry = sounding_entry(out, j);
        if (entry[0] == port && entry[1] != 0xFF) {
            note_off[0] = (uint8_t)(0x80 | (entry[1] & 0x0F));
            note_off[1] = entry[2];
            note_off[2] = 1;
            (void)lumi_midi_out_track_sounding(out, note_off, port);
            lumi_midi_out_send_usb(out, config, note_off, 3);
        }
    }
    for (j = 0; port != 0 && j < LUMI_MIDI_OUT_CHANNEL_SLOTS; ++j) {
        slot = channel_slot(out, j);
        if (slot[0] == port && slot[2] != 0)
            lumi_midi_out_clear_port(out, port);
    }
    /* Read again: for ports above 0x40 the range byte is a slot byte. */
    if ((out->ports[port] & 0x0F) != low || out->ports[port] >> 4 != high) {
        lumi_midi_out_clear_port(out, port);
        out->ports[port] = (uint8_t)(low | high << 4);
    }
}

void lumi_midi_out_set_range(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t port, uint8_t low,
                             uint8_t high)
{
    uint8_t range = out->ports[port];

    if ((range & 0x0F) == low && (range >> 4) == high)
        return;
    change_range(out, config, port, low, high);
}

/* Stock 0x08032FCC, by velocity: 128 colours, then the words following them in
 * stock's flash, which stock reads for velocities 128 and above.
 */
static const uint32_t velocity_colour[256] = {
    0xFF000000u, 0xFFFF506Fu, 0xFFFF546Cu, 0xFFFF5869u, 0xFFFF5C66u, 0xFFFF6063u,
    0xFFFF6460u, 0xFFFF695Cu, 0xFFFF6D59u, 0xFFFF7156u, 0xFFFF7553u, 0xFFFF7950u,
    0xFFFF7D4Du, 0xFFFF814Au, 0xFFFF8547u, 0xFFFF8944u, 0xFFFF8D41u, 0xFFFF923Du,
    0xFFFF963Au, 0xFFFF9A37u, 0xFFFF9E34u, 0xFFFFA231u, 0xFFFFA62Eu, 0xFFFFAA2Eu,
    0xFFFFAE2Du, 0xFFFFB12Du, 0xFFFFB52Cu, 0xFFFFB92Cu, 0xFFFFBD2Bu, 0xFFFFC12Bu,
    0xFFFFC42Bu, 0xFFFFC82Au, 0xFFFFCC2Au, 0xFFFFD029u, 0xFFFFD429u, 0xFFFFD828u,
    0xFFFFDB28u, 0xFFFFDF28u, 0xFFFFE327u, 0xFFFFE727u, 0xFFFFEB26u, 0xFFFFEE26u,
    0xFFFFF225u, 0xFFFFF625u, 0xFFF7F62Au, 0xFFF0F72Eu, 0xFFE8F733u, 0xFFE1F837u,
    0xFFD9F83Cu, 0xFFD1F841u, 0xFFCAF945u, 0xFFC2F94Au, 0xFFBAF94Fu, 0xFFB3FA53u,
    0xFFABFA58u, 0xFFA4FB5Cu, 0xFF9CFB61u, 0xFF94FB66u, 0xFF8DFC6Au, 0xFF85FC6Fu,
    0xFF7DFC74u, 0xFF76FD78u, 0xFF6EFD7Du, 0xFF67FE81u, 0xFF5FFE86u, 0xFF5CFC8Bu,
    0xFF59FA8Fu, 0xFF56F894u, 0xFF53F698u, 0xFF50F49Du, 0xFF4DF2A2u, 0xFF4AF0A6u,
    0xFF47EEABu, 0xFF44ECB0u, 0xFF41EAB4u, 0xFF3EE9B9u, 0xFF3BE7BDu, 0xFF38E5C2u,
    0xFF35E3C7u, 0xFF32E1CBu, 0xFF2FDFD0u, 0xFF2CDDD5u, 0xFF29DBD9u, 0xFF26D9DEu,
    0xFF23D7E2u, 0xFF20D5E7u, 0xFF23D0E8u, 0xFF26CBE9u, 0xFF29C6EAu, 0xFF2CC1ECu,
    0xFF2FBCEDu, 0xFF32B7EEu, 0xFF35B2EFu, 0xFF38ADF0u, 0xFF3BA8F1u, 0xFF3EA3F2u,
    0xFF409FF4u, 0xFF439AF5u, 0xFF4695F6u, 0xFF4990F7u, 0xFF4C8BF8u, 0xFF4F86F9u,
    0xFF5281FAu, 0xFF557CFCu, 0xFF5877FDu, 0xFF5B72FEu, 0xFF5E6DFFu, 0xFF616BFEu,
    0xFF6469FDu, 0xFF6767FCu, 0xFF6B64FBu, 0xFF6E62FAu, 0xFF7160F9u, 0xFF745EF8u,
    0xFF775CF7u, 0xFF7A5AF6u, 0xFF7E58F5u, 0xFF8155F3u, 0xFF8453F2u, 0xFF8751F1u,
    0xFF8A4FF0u, 0xFF8D4DEFu, 0xFF904BEEu, 0xFF9448EDu, 0xFF9746ECu, 0xFF9A44EBu,
    0xFF9D42EAu, 0xFFFFFFFFu, 0x2B2D2123u, 0x7C5E3E3Cu, 0x00000000u, 0x00000063u,
    0x00000002u, 0x00000005u, 0x000000C7u, 0x00000002u, 0x00000005u, 0x00000084u,
    0x00000002u, 0x00000005u, 0x000011C4u, 0x00000003u, 0x00000005u, 0x00000144u,
    0x00000002u, 0x00000005u, 0x0000008Au, 0x00000002u, 0x00000005u, 0x00001044u,
    0x00000003u, 0x00000005u, 0x00001104u, 0x00000003u, 0x00000005u, 0x0000000Au,
    0x00000001u, 0x00000005u, 0x000F14BEu, 0x00000004u, 0x00000005u, 0x000556BEu,
    0x00000004u, 0x00000005u, 0x0008C62Eu, 0x00000004u, 0x00000005u, 0x0007463Fu,
    0x00000004u, 0x00000005u, 0x000046BFu, 0x00000003u, 0x00000005u, 0x000004BFu,
    0x00000003u, 0x00000005u, 0x0004662Eu, 0x00000004u, 0x00000005u, 0x00007E3Fu,
    0x00000003u, 0x00000005u, 0x000003E1u, 0x00000002u, 0x00000005u, 0x00005EBDu,
    0x00000003u, 0x00000005u, 0x00007EB1u, 0x00000003u, 0x00000005u, 0x00007C87u,
    0x00000003u, 0x00000005u, 0x000076B7u, 0x00000003u, 0x00000005u, 0x000076BFu,
    0x00000003u, 0x00000005u, 0x00001F21u, 0x00000003u, 0x00000005u, 0x00007EBFu,
    0x00000003u, 0x00000005u, 0x00007EB7u, 0x00000003u, 0x00000005u, 0x00003944u,
    0x00000003u, 0x00000005u, 0x0000114Fu, 0x00000003u, 0x00000005u, 0x00002944u,
    0x00000003u, 0x00000005u, 0x00003D44u, 0x00000003u, 0x00000005u, 0x000029C4u,
    0x00000003u, 0x00000005u, 0x000000AEu, 0x00000002u, 0x00000005u, 0x000003D6u,
    0x00000002u, 0x00000005u, 0x0000304Fu, 0x00000003u, 0x00000005u, 0x0000000Du,
    0x00000001u, 0x00000005u, 0x000003B0u, 0x00000002u, 0x00000005u, 0x0000288Fu,
    0x00000003u, 0x00000005u, 0x0000000Fu, 0x00000001u, 0x00000005u, 0x00C1304Eu,
    0x00000005u, 0x00000005u, 0x0000304Eu, 0x00000003u, 0x00000005u, 0x00001144u,
    0x00000003u, 0x00000005u, 0x0000115Eu, 0x00000003u,
};

void lumi_midi_out_track_keys(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t status, uint8_t note,
                              uint8_t velocity, int colour)
{
    /* Wrapping as stock's 32-bit arithmetic, then saturated to 0..127. */
    uint32_t transpose = (uint32_t)lumi_midi_out_value(config, LUMI_MIDI_OUT_TRANSPOSE);
    uint32_t octave = (uint32_t)lumi_midi_out_value(config, LUMI_MIDI_OUT_OCTAVE);
    uint32_t topology_octave = (uint32_t)lumi_midi_out_value(config, LUMI_MIDI_OUT_TOPOLOGY_OCTAVE);
    int32_t base = (int32_t)(48u + transpose + 12u * (octave + topology_octave));
    uint8_t type = status & 0xF0, key;
    uint32_t bit = 1u << (note & 0x1F);
    unsigned int i;

    if (status >= 0xA0)
        return;
    /* A note-on with velocity 0 lights its key in stock; fixed (O8), it is the note-off. */
    if (LUMI_FIX_O8 && type == 0x90 && velocity == 0)
        type = 0x80;
    base = base < 0 ? 0 : base > 127 ? 127 : base;
    key = (uint8_t)(note - base);
    if (type == 0x90) {
        out->notes[(note & 0x7F) >> 5] |= bit;
    } else {
        if (type == 0x80)
            out->notes[(note & 0x7F) >> 5] &= ~bit;
        for (i = 0; i < LUMI_MIDI_OUT_LED_KEYS; ++i)
            if (out->key_note[i] == note)
                key = (uint8_t)i;
    }
    if (key < LUMI_MIDI_OUT_LED_KEYS) {
        if (colour && type == 0x90)
            out->key_colour[key] = velocity_colour[velocity];
        out->key_note[key] = type == 0x90 ? note : 0xFF;
    }
    out->keys_changed = 1;
}

static __attribute__((noinline)) void route_short(lumi_midi_out *out, const lumi_midi_out_config *config,
                                                uint8_t *message, uint16_t length, int32_t usb_active)
{
    uint8_t data1, data2;

    /* route passes no length above 3: fixed (O9), its test of the first byte takes this
     * one's place. */
    if (!LUMI_FIX_O9 && length > 3)
        return;
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_DROPS)
    if (length == 3 && (message[0] & 0xF0u) == 0x90u && message[2] != 0) {
        LUMI_DIAG_DROP(LUMI_DIAG_NOTE_ON);
        if (!usb_active)
            LUMI_DIAG_DROP(LUMI_DIAG_USB_INACTIVE);
    }
#endif
    if (usb_active && lumi_midi_out_value(config, LUMI_MIDI_OUT_MASTER)) {
        uint8_t range = (uint8_t)lumi_midi_out_value(config, LUMI_MIDI_OUT_USB_CHANNELS);

        lumi_midi_out_set_range(out, config, 0, range & 0x0F, range >> 4);
        if (!lumi_midi_out_port_filter(out, message, length, 0)) {
            LUMI_DIAG_DROP(LUMI_DIAG_FILTERED);
            return;
        }
        lumi_midi_out_send_usb(out, config, message, length);
    }
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_DROPS)
    else if (usb_active && length == 3 && (message[0] & 0xF0u) == 0x90u && message[2] != 0)
        LUMI_DIAG_DROP(LUMI_DIAG_NOT_MASTER);
#endif
    data1 = length == 1 ? 0 : message[1];
    data2 = length == 3 ? message[2] : 0;
    /* A note-on short of its velocity names no key to light (O8): stock lights data1's, note 0
     * for a single byte. */
    if (!LUMI_FIX_O8 || length == 3 || (message[0] & 0xF0) != 0x90)
        lumi_midi_out_track_keys(out, config, message[0], data1, data2, 0);
    if (!lumi_queue_push_event(out->nordic, out->nordic_held, message[0], data1, data2))
        LUMI_DIAG_DROP(LUMI_DIAG_NORDIC_PUSH);
}

/* O9, fixed: a first byte that is no status would be queued as a short message with code
 * 0-7, and is dropped. */
static void route(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t *message, uint16_t length)
{
    int32_t usb_active, type;

    /* This input is always the same enum member at this call site. Keep its
     * live callback at the original point, without the generic enum dispatch.
     */
    if (config->inputs != NULL) {
        usb_active = config->inputs->read(config->inputs->context, LUMI_MIDI_OUT_USB_ACTIVE);
        if (message[0] == 0xF0) {
            LUMI_PACE(mr_live);
            goto sysex;
        }
        if (LUMI_FIX_O9 && message[0] < 0x80)
            return;
        if (length > 3) {
            if (usb_active) {
                LUMI_PACE(mr_drop_live_usb);
            } else {
                LUMI_PACE(mr_drop_live_nordic);
            }
            return;
        }
        LUMI_PACE(mr_short_live);
    } else {
        usb_active = config->usb_active;
        if (message[0] == 0xF0) {
            LUMI_PACE(mr_snapshot);
            goto sysex;
        }
        if (LUMI_FIX_O9 && message[0] < 0x80)
            return;
        if (length > 3) {
            if (usb_active) {
                LUMI_PACE(mr_drop_snapshot_usb);
            } else {
                LUMI_PACE(mr_drop_snapshot_nordic);
            }
            return;
        }
        LUMI_PACE(mr_short_snapshot);
    }

    route_short(out, config, message, length, usb_active);
    return;

sysex:
    {
        /* Classify the existing envelope once. A negative type never names a
         * routed vendor command. Failure partitions retain independent delays;
         * neither queue needs a second read of the envelope predicate.
         */
        type = -1;
        if (length <= 5) {
            if (usb_active) {
                LUMI_PACE(mr_header_short_usb);
            } else {
                LUMI_PACE(mr_header_short_nordic);
            }
        } else if (message[1] != 0) {
            if (usb_active) {
                LUMI_PACE(mr_header_first_usb);
            } else {
                LUMI_PACE(mr_header_first_nordic);
            }
        } else if (message[2] != 0x21) {
            if (usb_active) {
                LUMI_PACE(mr_header_second_usb);
            } else {
                LUMI_PACE(mr_header_second_nordic);
            }
        } else if (message[3] != 0x10) {
            if (usb_active) {
                LUMI_PACE(mr_header_third_usb);
            } else {
                LUMI_PACE(mr_header_third_nordic);
            }
        } else if (message[length - 1] != 0xF7) {
            if (usb_active) {
                LUMI_PACE(mr_header_end_usb);
            } else {
                LUMI_PACE(mr_header_end_nordic);
            }
        } else {
            type = message[4];
            if (type == 0x77) {
                /* The most frequently routed type needs no extra class work. */
            } else if (type == 0x48) {
                if (usb_active) {
                    LUMI_PACE(mr_type48_usb);
                } else {
                    LUMI_PACE(mr_type48_nordic);
                }
            } else if (type == 0x79) {
                if (usb_active) {
                    LUMI_PACE(mr_type79_usb);
                } else {
                    LUMI_PACE(mr_type79_nordic);
                }
            } else {
                if (usb_active) {
                    LUMI_PACE(mr_type_other_usb);
                } else {
                    LUMI_PACE(mr_type_other_nordic);
                }
            }
        }
        if (usb_active) {
            /* Type 0x77 with bit 6 of byte 5 clear is for the Nordic only. */
            if (type == 0x77 && !(message[5] & 0x40)) {
                LUMI_PACE(mr_sysex_direct);
                (void)lumi_queue_push_sysex(out->nordic, message, length);
                return;
            }
            LUMI_PACE(mr_sysex_usb);
            if (type != 0x79)
                (void)lumi_queue_push_sysex(out->usb, message, length);
        } else {
            LUMI_PACE(mr_sysex_no_usb);
        }
        if (type == 0x77 || type == 0x48)
            (void)lumi_queue_push_sysex(out->nordic, message, length);
        return;
    }
}

/* data: the bytes between F0 and F7, length at least 1. */
static void repackage(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t *data, uint32_t length)
{
    uint8_t envelope[sizeof envelope_header + LUMI_MIDI_OUT_SYSEX_SIZE];
    uint16_t size = sizeof envelope_header;
    uint32_t i;

    if (lumi_midi_out_value(config, LUMI_MIDI_OUT_MASTER))
        route(out, config, data, (uint16_t)length);
    for (i = 0; i < sizeof envelope_header; ++i)
        envelope[i] = envelope_header[i];
    /* Without the first and the last byte, as stock. */
    for (i = 1; i + 1 < length; ++i)
        envelope[size++] = data[i];
    envelope[size++] = 0xF7;
    route(out, config, envelope, size);
}

/* Whether the collector holding length bytes takes the next byte. */
static int takes(uint8_t length, uint8_t byte)
{
    return length == 0 ? byte == 0xF0 : length < LUMI_MIDI_OUT_SYSEX_SIZE;
}

/* Whether collecting the message would complete F0 F7, which stock passes on
 * with a length of -1 and does not return from. Collection followed without
 * side effects; message[0] is taken.
 */
static int completes_empty(uint8_t length, const uint8_t *message, uint32_t message_length)
{
    uint32_t i;

    ++length;
    for (i = 1; i < message_length && takes(length, message[i]); ++i) {
        ++length;
        if (message[i] == 0xF7) {
            if (length == 2)
                return 1;
            length = 0;
        }
    }
    return 0;
}

static void collect(lumi_midi_out *out, const lumi_midi_out_config *config, const uint8_t *message,
                    uint32_t length)
{
    uint8_t index;
    uint32_t i;

    out->sysex[out->sysex_length++] = message[0];
    for (i = 1; i < length && takes(out->sysex_length, message[i]); ++i) {
        index = out->sysex_length;
        out->sysex[index] = message[i];
        out->sysex_length = (uint8_t)(index + 1);
        if (message[i] == 0xF7) {
            /* F0 F7 holds nothing to pass on: stock passes it with a length of -1. */
            if (!LUMI_FIX_O1 || index != 1)
                repackage(out, config, out->sysex + 1, (uint32_t)index - 1);
            out->sysex_length = 0;
        }
    }
    /* Full without an F7: stock keeps it, and every later message passes the collector by. */
    if (LUMI_FIX_O4 && out->sysex_length == LUMI_MIDI_OUT_SYSEX_SIZE)
        out->sysex_length = 0;
}

/* The duplicate filter: 0 when the message repeats the last value sent. */
static int changed(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t status, uint8_t data1,
                    uint8_t data2)
{
    /* Stock gets config 6 before selecting the status class, including notes,
     * pressure and bend. This read is observable with live inputs/memo state. */
    uint8_t slide_cc = (uint8_t)lumi_midi_out_value(config, LUMI_MIDI_OUT_SLIDE_CC);
    uint8_t channel = status & 0x0F;
    uint16_t bend = (uint16_t)(data1 | data2 << 8);
    unsigned int i;

    switch (status & 0xF0) {
    case 0xA0:
        for (i = 0; i < LUMI_MIDI_OUT_POLY_SLOTS; ++i) {
            if (out->poly[i][2] == channel && out->poly[i][0] == data1) {
                if (out->poly[i][1] == data2)
                    return 0;
                out->poly[i][1] = data2;
                return 1;
            }
        }
        for (i = 0; i < LUMI_MIDI_OUT_POLY_SLOTS; ++i) {
            if (out->poly[i][0] == 0xFF) {
                out->poly[i][0] = data1;
                out->poly[i][1] = data2;
                out->poly[i][2] = channel;
                return 1;
            }
        }
        /* All 24 in use: stock remembers no further pair. Fixed: in place of the oldest. */
        if (LUMI_FIX_M6) {
            for (i = 0; i + 1 < LUMI_MIDI_OUT_POLY_SLOTS; ++i) {
                out->poly[i][0] = out->poly[i + 1][0];
                out->poly[i][1] = out->poly[i + 1][1];
                out->poly[i][2] = out->poly[i + 1][2];
            }
            out->poly[i][0] = data1;
            out->poly[i][1] = data2;
            out->poly[i][2] = channel;
        }
        return 1;
    case 0xB0:
        if (data1 != slide_cc)
            return 1;
        if (out->last_slide[channel] == data2)
            return 0;
        out->last_slide[channel] = data2;
        return 1;
    case 0xD0:
        if (out->last_pressure[channel] == data1)
            return 0;
        out->last_pressure[channel] = data1;
        return 1;
    case 0xE0:
        if (out->last_bend[channel] == bend)
            return 0;
        out->last_bend[channel] = bend;
        return 1;
    default:
        return 1;
    }
}

int lumi_midi_out_raw(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t *message,
                      uint32_t length)
{
    uint8_t status, data1, data2;

    if (out == NULL || config == NULL || message == NULL)
        return LUMI_KEYS_INVALID;
    /* Stock collects every message into an open SysEx: a key's note-on becomes SysEx data.
     * Fixed (O3): a channel message goes its own way; the SysEx, sent only once whole, stays
     * as its sender wrote it. No data byte of a SysEx starts with the top bit set. */
    if (takes(out->sysex_length, message[0]) &&
        !(LUMI_FIX_O3 && out->sysex_length != 0 && message[0] >= 0x80 && message[0] <= 0xEF)) {
        if (!LUMI_FIX_O1 && completes_empty(out->sysex_length, message, length))
            return LUMI_KEYS_UNSUPPORTED;
        collect(out, config, message, length);
        return LUMI_KEYS_OK;
    }
    status = message[0];
    data1 = message[1];
    data2 = message[2];
    /* The whole config value against the byte; the filter below compares its low byte. */
    if ((status & 0xF0) == 0xB0 && data1 == lumi_midi_out_value(config, LUMI_MIDI_OUT_SLIDE_CC))
        (void)lumi_chord_slide(out->chord, status & 0x0F, data2 & 0x7F);
    if (status >= 0x80 && status <= 0xEF && out->filter && length > 1 &&
        !changed(out, config, status, data1, data2))
        return LUMI_KEYS_OK;
    if ((length & 0xFFFFu) != 0)
        route(out, config, message, (uint16_t)length);
    return LUMI_KEYS_OK;
}

int lumi_midi_out_route(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t *message,
                        uint16_t length)
{
    if (out == NULL || config == NULL || message == NULL)
        return LUMI_KEYS_INVALID;
    if (length != 0)
        route(out, config, message, length);
    return LUMI_KEYS_OK;
}

int lumi_midi_out_send(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t status, uint8_t data1,
                       uint8_t data2)
{
    uint8_t message[3];

    message[0] = status;
    message[1] = data1;
    message[2] = data2;
    return lumi_midi_out_raw(out, config, message, 3);
}

int lumi_midi_out_send_two(lumi_midi_out *out, const lumi_midi_out_config *config, uint32_t status,
                           uint8_t data)
{
    uint8_t message[3];

    message[0] = (uint8_t)status;
    message[1] = data;
    message[2] = (uint8_t)(status >> 16);
    return lumi_midi_out_raw(out, config, message, 2);
}

int lumi_midi_out_control(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t channel,
                          uint8_t control, uint8_t value)
{
    return lumi_midi_out_send(out, config, (uint8_t)(0xB0 | (channel & 0x0F)), control & 0x7F, value & 0x7F);
}

int lumi_midi_out_poly_pressure(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t channel,
                                uint8_t note, uint8_t pressure)
{
    return lumi_midi_out_send(out, config, (uint8_t)(0xA0 | (channel & 0x0F)), note & 0x7F, pressure & 0x7F);
}

int lumi_midi_out_pitch_bend(lumi_midi_out *out, const lumi_midi_out_config *config, uint8_t channel,
                             uint16_t value)
{
    lumi_midi_out_bend *bend;

    if (out == NULL || config == NULL)
        return LUMI_KEYS_INVALID;
    /* Stock reads and writes past its 16 records; fixed, there is no such channel. */
    if (channel > 15)
        return LUMI_FIX_O10 ? LUMI_KEYS_OK : LUMI_KEYS_INVALID;
    bend = &out->bend[channel];
    if (bend->counter >= 32) {
        bend->target = value;
        return LUMI_KEYS_OK;
    }
    bend->current = value;
    return lumi_midi_out_send(out, config, (uint8_t)(0xE0 | channel), value & 0x7F, (value & 0x3FFF) >> 7);
}

int lumi_midi_out_reset_channel(lumi_midi_out *out, uint8_t channel)
{
    unsigned int i;

    if (out == NULL)
        return LUMI_KEYS_INVALID;
    if (channel > 15)
        return LUMI_FIX_O10 ? LUMI_KEYS_OK : LUMI_KEYS_INVALID;
    out->last_bend[channel] = 0xFFFF;
    out->last_pressure[channel] = 0xFF;
    out->last_slide[channel] = 0xFF;
    for (i = 0; i < LUMI_MIDI_OUT_POLY_SLOTS; ++i)
        out->poly[i][0] = out->poly[i][1] = out->poly[i][2] = 0xFF;
    return LUMI_KEYS_OK;
}
