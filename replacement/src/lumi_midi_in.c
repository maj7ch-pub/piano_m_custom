#include "lumi_midi_in.h"

#include "lumi_fix.h"

#include <stddef.h>

#define SOURCE_NORDIC 0u
#define SOURCE_USB 1u
#define FLASH_BUSY 0x10000u
#define FLASH_LOCK 0x80000000u

/* The code index numbers whose event is one short message (stock 0x0803095A). */
static const uint8_t short_codes[16] = {0, 0, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 0};

/* One call's state: the env, the bytes the message under way may be read up
 * to, and the router config as lumi_midi_out gets it.
 */
typedef struct {
    lumi_midi_in *in;
    const lumi_midi_in_env *env;
    uint32_t readable;
    lumi_midi_out_config route;
} call;

static void parser_init(lumi_midi_in_parser *parser, uint16_t offset, uint32_t source)
{
    parser->offset = offset;
    parser->capacity = LUMI_MIDI_IN_BUFFER;
    parser->source = source;
    parser->length = 0;
    parser->running = parser->first = parser->state = parser->count = parser->sysex = 0;
}

void lumi_midi_in_init_rpn(lumi_midi_in *in)
{
    unsigned int i;

    for (i = 0; i < 16; ++i) {
        in->rpn[i].msb = in->rpn[i].lsb = 0xFF;
        in->rpn[i].kind = in->rpn[i].data_lsb = 0;
    }
    in->rpn_channel = 0xFF;
    in->rpn_parameter = 0xFFFF;
    in->rpn_value = 0;
}

void lumi_midi_in_init(lumi_midi_in *in)
{
    unsigned int i;

    for (i = 0; i < sizeof in->buffer; ++i)
        in->buffer[i] = 0;
    parser_init(&in->usb, 0, SOURCE_USB);
    parser_init(&in->nordic, LUMI_MIDI_IN_BUFFER, SOURCE_NORDIC);
    lumi_midi_in_init_rpn(in);
    for (i = 0; i < LUMI_MIDI_IN_LEDS; ++i)
        in->leds[0][i] = in->leds[1][i] = 0xFF000000u;
    in->state71 = 0;
    for (i = 0; i < sizeof in->settings; ++i)
        in->settings[i] = 0;
    in->settings_changed = 0;
    in->asked_2d = in->asked_2f = in->asked_28 = 0;
    in->device = 0;
    in->mode = 5;
    in->usb_mode = in->usb_cluster = 0;
    in->usb_connected = 0;
    in->usb_word = 0;
    in->usb_base = 0x40040000u;
    in->activity = 0;
    in->saving = 0;
    in->topology_due = 0;
}

/* The router config with the master flag and USB port 0's range as the
 * topology has them now.
 */
static const lumi_midi_out_config *route_config(call *c)
{
    c->route = *c->env->route;
    c->route.master = lumi_topology_master(c->env->topology);
    c->route.usb_channels = lumi_topology_record(c->env->topology, 0)[LUMI_TOPOLOGY_RANGE];
    return &c->route;
}

static uint8_t master(const call *c)
{
    return lumi_topology_master(c->env->topology);
}

static int usb_active(const call *c)
{
    return lumi_midi_out_value(c->env->route, LUMI_MIDI_OUT_USB_ACTIVE) != 0;
}

static uint32_t bus_read(const call *c, uint32_t address, unsigned int size)
{
    return c->env->bus->read(c->env->bus->context, address, size);
}

static void bus_write(const call *c, uint32_t address, uint32_t value)
{
    c->env->bus->write(c->env->bus->context, address, value);
}

static void event(const call *c, uint32_t id, uint32_t a, uint32_t b, uint32_t d)
{
    const lumi_event_queue *events = &c->env->hooks->events;

    events->push(events->context, id, a, b, d);
}

/* Whether stock's reads up to message byte index stay within the readable bytes. */
static int readable(const call *c, uint32_t index)
{
    return index < c->readable;
}

static uint32_t readable_from(const lumi_midi_in *in, const uint8_t *message, uint16_t length)
{
    uintptr_t at = (uintptr_t)message, start = (uintptr_t)in->buffer;

    if (at >= start && at - start < sizeof in->buffer)
        return (uint32_t)(sizeof in->buffer - (at - start));
    return length;
}

/* I14: the velocity the key colour table is read at, which has 128 entries. */
static uint8_t colour_velocity(uint8_t velocity)
{
    return LUMI_FIX_I14 && velocity > 127 ? 127 : velocity;
}

/* Stock 0x0802709C: LittleFoot's events for a short message, with RPN and
 * NRPN assembled per channel.
 */
static void rpn(call *c, uint8_t status, uint8_t data1, uint8_t data2)
{
    lumi_midi_in *in = c->in;
    lumi_midi_in_rpn *s = &in->rpn[status & 0x0F];
    uint16_t parameter, value;

    if ((status & 0xF0) != 0xB0) {
        event(c, 5, (uint32_t)status << 16 | (uint32_t)data1 << 8 | data2, 0, 0);
        return;
    }
    switch (data1) {
    case 101:
        if (s->kind != 1) {
            s->kind = 1;
            s->lsb = 0xFF;
        }
        s->msb = data2;
        return;
    case 100:
        if (s->kind != 1) {
            s->kind = 1;
            s->msb = 0xFF;
        }
        s->lsb = data2;
        return;
    case 99:
        if (s->kind != 0) {
            s->kind = 0;
            s->lsb = 0xFF;
        }
        s->msb = data2;
        return;
    case 98:
        if (s->kind != 0) {
            s->kind = 0;
            s->msb = 0xFF;
        }
        s->lsb = data2;
        return;
    case 38:
        s->data_lsb = data2;
        return;
    case 6:
        if (s->msb == 0xFF || s->lsb == 0xFF) {
            s->data_lsb = 0;
            return;
        }
        value = (uint16_t)(s->data_lsb + (data2 << 7));
        parameter = (uint16_t)(s->lsb | s->msb << 7);
        if (s->kind == 0)
            parameter |= 0x8000;
        in->rpn_channel = status & 0x0F;
        in->rpn_parameter = parameter;
        in->rpn_value = value;
        s->data_lsb = 0;
        event(c, 13, status & 0x0F, parameter, value);
        return;
    default:
        event(c, 5, (uint32_t)status << 16 | (uint32_t)data1 << 8 | data2, 0, 0);
        return;
    }
}

/* Stock 0x0802C594: a short message the parser completed. USB active is
 * read first, whatever the source (0x0802C5A0); under LUMI_FIX_I34, not for a
 * message from USB, which does not use it. */
static void short_midi(call *c, uint32_t source, uint8_t status, uint8_t data1, uint8_t data2)
{
    lumi_midi_out *out = c->env->out;
    int active = LUMI_FIX_I34 && source == SOURCE_USB ? 0 : usb_active(c), process = 0;

    if (source == SOURCE_USB) {
        if (!master(c))
            return;
        (void)lumi_queue_push_event(out->nordic, out->nordic_held, status, data1, data2);
        process = 1;
    } else if (source == SOURCE_NORDIC) {
        process = 1;
        if (active) {
            if (master(c))
                (void)lumi_queue_push_event(out->usb, out->usb_held, status, data1, data2);
            process = c->in->mode == 3;
        }
    }
    if (process) {
        if (lumi_clock_message(c->env->clock, status, data1, data2, &c->env->hooks->events))
            return;
        lumi_midi_out_track_keys(out, route_config(c), status, data1, colour_velocity(data2), 1);
        rpn(c, status, data1, data2);
    }
    if ((status & 0xE0) == 0x80)
        c->in->activity = c->env->tick;
}

static int is_roli(const uint8_t *m, uint16_t length)
{
    return length > 5 && m[0] == 0xF0 && m[1] == 0x00 && m[2] == 0x21 && m[3] == 0x10 && m[length - 1] == 0xF7;
}

static int is_mmc(const uint8_t *m, uint16_t length)
{
    return length > 5 && m[0] == 0xF0 && m[1] == 0x7F && (uint8_t)(m[3] - 6) <= 1;
}

static int is_wrapped(const uint8_t *m, uint16_t length)
{
    return (uint8_t)length == 6 && m[0] == 0xF0 && (uint8_t)(m[1] - 2) <= 0x7B && m[5] == 0xF7;
}

/* Stock 0x080282C8: bit 6 of a ROLI 0x77 message's byte 5. */
static int flag77(const uint8_t *m, uint16_t length)
{
    return is_roli(m, length) && m[4] == 0x77 ? m[5] >> 6 & 1 : 0;
}

/* Stock 0x0802AA4C: the router itself, not the raw sender and its collector. */
static int reply_route(call *c, uint8_t *reply, uint16_t length)
{
    return lumi_midi_out_route(c->env->out, route_config(c), reply, length);
}

static int serial_reply(call *c)
{
    uint8_t reply[26] = {0xF0, 0x00, 0x21, 0x10, 0x48};
    unsigned int i;

    for (i = 0; i < 20; ++i)
        reply[5 + i] = (uint8_t)(bus_read(c, LUMI_MIDI_IN_SERIAL + i, 1) & 0x7F);
    reply[25] = 0xF7;
    return reply_route(c, reply, sizeof reply);
}

static void flash_wait(const call *c)
{
    while (bus_read(c, LUMI_MIDI_IN_FLASH_SR, 4) & FLASH_BUSY)
        ;
}

static void flash_control(const call *c, uint32_t set, uint32_t clear)
{
    bus_write(c, LUMI_MIDI_IN_FLASH_CR, (bus_read(c, LUMI_MIDI_IN_FLASH_CR, 4) | set) & ~clear);
}

/* 0x4A: programs the OTP word with value (0..2) while it is blank. */
static int program_otp(call *c, uint8_t value)
{
    uint8_t reply[6] = {0xF0, 0x00, 0x21, 0x10, 0x3F, 0xF7};

    if (value <= 2 && bus_read(c, LUMI_MIDI_IN_OTP, 4) == 0xFFFFFFFFu) {
        while (bus_read(c, LUMI_MIDI_IN_FLASH_CR, 4) & FLASH_LOCK) {
            flash_wait(c);
            bus_write(c, LUMI_MIDI_IN_FLASH_KEYR, 0x45670123u);
            bus_write(c, LUMI_MIDI_IN_FLASH_KEYR, 0xCDEF89ABu);
        }
        flash_wait(c);
        flash_control(c, 0x1, 0);
        flash_control(c, 0x200, 0);
        flash_control(c, 0, 0x100);
        bus_write(c, LUMI_MIDI_IN_OTP, value);
        flash_wait(c);
        flash_wait(c);
        /* I8: PG cleared in the write that locks. */
        flash_control(c, FLASH_LOCK, LUMI_FIX_I8 ? 0x1 : 0);
        if (bus_read(c, LUMI_MIDI_IN_OTP, 4) == value)
            reply[4] = 0x3E;
    }
    return reply_route(c, reply, sizeof reply);
}

/* 0x2B: a key's colour on a layer; a key above 23 means every key, a layer
 * above 1 both.
 */
static void leds(call *c, const uint8_t *m)
{
    lumi_midi_in *in = c->in;
    uint8_t key = m[5], layer = m[6];
    uint8_t reply[11] = {0xF0, 0x00, 0x21, 0x10, 0x2B, 0x02, 0x00, m[7], m[8], m[9], 0xF7};
    uint32_t colour = (((uint32_t)m[8] << 9) + ((uint32_t)m[7] << 17) + ((uint32_t)m[9] << 1)) | 0xFF000000u;
    unsigned int l, k, first_layer = 0, last_layer = 1, first_key = 0, last_key = LUMI_MIDI_IN_LEDS - 1;

    if (key < LUMI_MIDI_IN_LEDS && layer <= 1) {
        in->leds[layer][key] = colour;
        if (key != 2 || layer != 1)
            return;
    } else {
        if (key < LUMI_MIDI_IN_LEDS)
            first_key = last_key = key;
        else if (layer <= 1)
            first_layer = last_layer = layer;
        for (l = first_layer; l <= last_layer; ++l)
            for (k = first_key; k <= last_key; ++k)
                in->leds[l][k] = colour;
    }
    (void)lumi_queue_push_sysex(c->env->out->nordic, reply, sizeof reply);
}

/* The ports of blocks gone: their sounding notes end over USB and their
 * channel slots are freed.
 */
static void end_ports(call *c)
{
    lumi_midi_out *out = c->env->out;
    lumi_topology *topology = c->env->topology;
    uint8_t *entry, message[3], port;
    unsigned int j;

    for (j = 0; j < LUMI_MIDI_OUT_SOUNDING; ++j) {
        entry = out->ports + LUMI_MIDI_OUT_PORTS + 3 * (LUMI_MIDI_OUT_CHANNEL_SLOTS + j);
        port = entry[0];
        if (entry[1] == 0xFF || port == 0 || lumi_topology_present(topology, (uint8_t)(port - 1)))
            continue;
        message[0] = (uint8_t)(0x80 | (entry[1] & 0x0F));
        message[1] = entry[2];
        message[2] = 1;
        (void)lumi_midi_out_track_sounding(out, message, port);
        lumi_midi_out_send_usb(out, route_config(c), message, 3);
    }
    for (j = 0; j < LUMI_MIDI_OUT_CHANNEL_SLOTS; ++j) {
        entry = out->ports + LUMI_MIDI_OUT_PORTS + 3 * j;
        port = entry[0];
        if (entry[2] == 0 || port == 0 || lumi_topology_present(topology, (uint8_t)(port - 1)))
            continue;
        lumi_midi_out_clear_port(out, port);
    }
}

/* 0x75 0x30, then the USB cluster word, which stock writes on every exit. */
static int topology_message(call *c, const uint8_t *m, uint16_t length)
{
    lumi_topology *topology = c->env->topology;
    int changed, result;

    result = lumi_topology_message(topology, m, length, c->readable, &changed);
    if (result != LUMI_KEYS_OK)
        return result;
    if (changed) {
        if (master(c))
            end_ports(c);
        c->in->topology_due = 1;
    }
    if (lumi_topology_count(topology) != 0 && lumi_topology_record(topology, 0)[LUMI_TOPOLOGY_USB] != 0)
        c->in->usb_cluster = (uint8_t)(master(c) ^ 1);
    else
        c->in->usb_cluster = 0;
    return LUMI_KEYS_OK;
}

/* 0x78 3D 32: the OTG core's soft disconnect and global interrupt, 3 ticks apart. */
static void usb_connect(call *c, int on)
{
    lumi_midi_in *in = c->in;
    uint32_t base = in->usb_base, dctl = base + LUMI_MIDI_IN_OTG_DCTL, gahbcfg = base + LUMI_MIDI_IN_OTG_GAHBCFG;
    uint32_t start;

    if (on)
        bus_write(c, dctl, bus_read(c, dctl, 4) & ~0x2u);
    else
        bus_write(c, dctl, bus_read(c, dctl, 4) | 0x2u);
    start = bus_read(c, LUMI_MIDI_IN_TICK, 4);
    while (bus_read(c, LUMI_MIDI_IN_TICK, 4) - start < 3)
        ;
    if (on)
        bus_write(c, gahbcfg, bus_read(c, gahbcfg, 4) | 0x1u);
    else
        bus_write(c, gahbcfg, bus_read(c, gahbcfg, 4) & ~0x1u);
    in->usb_connected = on ? 1 : 0;
    in->usb_word = 0;
}

/* The last message byte a 0x78 3D command reads; 0 for one without data. */
static uint32_t command_end(uint8_t command)
{
    switch (command) {
    case 0x19: case 0x1A: case 0x1B: case 0x32: case 0x35: case 0x36: case 0x37: case 0x3C: case 0x3D:
        return 7;
    case 0x30:
        return 22;
    case 0x3F:
        return 10;
    default:
        return 0;
    }
}

/* (m & 0x7F) scaled to 0..255. */
static uint32_t byte_colour(uint8_t m)
{
    return (uint32_t)(m & 0x7F) * 255 / 127;
}

/* A message that would be read past the readable bytes: stock's read is not
 * made. I10: the message is ignored.
 */
static int unreadable(void)
{
    return LUMI_FIX_I10 ? LUMI_KEYS_OK : LUMI_KEYS_UNSUPPORTED;
}

/* 0x78 3D: a command from the Nordic. */
static int command(call *c, const uint8_t *m, uint16_t length, int *result)
{
    lumi_midi_in *in = c->in;
    const lumi_midi_in_hooks *hooks = c->env->hooks;
    uint8_t *record = lumi_topology_record(c->env->topology, 0);
    uint32_t value;
    unsigned int i;

    if (!readable(c, 6) || !readable(c, command_end(m[6])))
        return unreadable();
    switch (m[6]) {
    case 0x0E: case 0x17: case 0x18: case 0x26: case 0x2A: case 0x2B: case 0x2C:
        break;
    case 0x19:
        lumi_config_table_set(c->env->table, 13, m[7]);
        break;
    case 0x1A:
        lumi_config_table_set(c->env->table, 10, m[7]);
        break;
    case 0x1B:
        lumi_config_table_set(c->env->table, 14, m[7]);
        break;
    case 0x30:
        /* I10: the 16 bytes lie before the message's last. */
        if (LUMI_FIX_I10 && length < 7 + sizeof in->settings + 1)
            break;
        for (i = 0; i < sizeof in->settings; ++i)
            in->settings[i] = m[7 + i];
        break;
    case 0x32:
        usb_connect(c, m[7] != 0);
        break;
    case 0x35:
        hooks->button(hooks->context, 0, m[7] != 0);
        break;
    case 0x36:
        record[0x15] = m[7];
        break;
    case 0x37:
        record[LUMI_TOPOLOGY_FLAGS] = m[7] != 0;
        in->settings_changed = 1;
        break;
    case 0x3C:
        hooks->button(hooks->context, m[7], 1);
        break;
    case 0x3D:
        hooks->button(hooks->context, m[7], 0);
        break;
    case 0x3F:
        value = byte_colour(m[7]) << 24 | byte_colour(m[8]) << 16 | byte_colour(m[9]) << 8 | byte_colour(m[10]);
        lumi_config_table_set(c->env->table, 0x22, (int32_t)value);
        break;
    default:
        *result = 1;
        break;
    }
    return LUMI_KEYS_OK;
}

/* 0x78: the Nordic's commands and answers. */
static int settings(call *c, const uint8_t *m, uint16_t length, int *result)
{
    lumi_midi_in *in = c->in;
    uint8_t reply[9] = {0xF0, 0x00, 0x21, 0x10, 0x78, 0x3E, 0x31, 0x00, 0xF7}, *asked;
    uint32_t otp;

    switch (m[5]) {
    case 0x3D:
        return command(c, m, length, result);
    case 0x3E:
        if (!readable(c, 6))
            return unreadable();
        if (m[6] == 0x2D) {
            if (length > 7) {
                in->mode = m[7];
                in->usb_mode = m[7] == 3 ? 1 : m[7] == 1 ? 2 : 0;
            }
            asked = &in->asked_2d;
        } else if (m[6] == 0x2F) {
            asked = &in->asked_2f;
        } else if (m[6] == 0x28) {
            asked = &in->asked_28;
        } else {
            *result = 1;
            return LUMI_KEYS_OK;
        }
        /* Forwarded only when the host asked. */
        if (*asked) {
            *result = *asked;
            *asked = 0;
        }
        return LUMI_KEYS_OK;
    case 0x3C:
        if (!readable(c, 6))
            return unreadable();
        if (m[6] != 0x31) {
            *result = 1;
            return LUMI_KEYS_OK;
        }
        otp = bus_read(c, LUMI_MIDI_IN_OTP, 4);
        if (otp == 0xFFFFFFFFu || otp > 0x7F)
            otp = 0;
        reply[7] = (uint8_t)otp;
        return reply_route(c, reply, sizeof reply);
    default:
        *result = 1;
        return LUMI_KEYS_OK;
    }
}

/* Stock's SysEx handler 0x080271AC. result: nonzero, the router forwards the message. */
static int handle(call *c, const uint8_t *m, uint16_t length, int *result)
{
    lumi_midi_in *in = c->in;
    const lumi_midi_in_hooks *hooks = c->env->hooks;
    uint8_t reply[6] = {0xF0, 0x00, 0x21, 0x10, 0x52, 0xF7};

    *result = 0;
    if (is_mmc(m, length)) {
        if (length > 7)
            hooks->packet(hooks->context, m, length);
        *result = master(c);
        return LUMI_KEYS_OK;
    }
    if (length > 5 && m[0] == 0xF0 && m[1] == 0x7E && master(c)) {
        *result = 1;
        return LUMI_KEYS_OK;
    }
    switch (m[4]) {
    case 0x48:
        return serial_reply(c);
    case 0x4A:
        return program_otp(c, m[5]);
    case 0x2B:
        if (length == 11)
            leds(c, m);
        return LUMI_KEYS_OK;
    case 0x52:
        in->saving = 1;
        hooks->save(hooks->context);
        (void)lumi_queue_push_sysex(c->env->out->nordic, reply, sizeof reply);
        return LUMI_KEYS_OK;
    case 0x75:
        if (length <= 6)
            return LUMI_KEYS_OK;
        if (m[5] == 0x30)
            return topology_message(c, m, length);
        if (m[5] == 0x31 && m[6] <= 0x3F)
            in->device = m[6];
        return LUMI_KEYS_OK;
    case 0x77:
        if (length > 7)
            hooks->packet(hooks->context, m, length);
        return LUMI_KEYS_OK;
    case 0x78:
        if (length <= 5)
            return LUMI_KEYS_OK;
        return settings(c, m, length, result);
    default:
        *result = 1;
        return LUMI_KEYS_OK;
    }
}

/* A short message wrapped in a SysEx by the Nordic: F0 port status-0x80 data1
 * data2 F7, for LittleFoot and, on a USB master, for the port's USB channels.
 */
static void wrapped(call *c, const uint8_t *m)
{
    lumi_midi_out *out = c->env->out;
    lumi_topology *topology = c->env->topology;
    uint8_t message[3], port = m[1], range = 0xF1, *record;
    unsigned int i;

    message[0] = (uint8_t)(m[2] | 0x80);
    message[1] = m[3];
    message[2] = m[4];
    if (!(m[2] & 0x60)) {
        c->in->activity = c->env->tick;
        lumi_midi_out_track_keys(out, route_config(c), message[0], message[1], colour_velocity(message[2]), 1);
        rpn(c, message[0], message[1], message[2]);
    }
    if (!usb_active(c) || c->in->mode == 3)
        return;
    for (i = 0; i < lumi_topology_count(topology); ++i) {
        record = lumi_topology_record(topology, i);
        if (record[LUMI_TOPOLOGY_INDEX] == (uint8_t)(port - 1) && lumi_topology_valid(record)) {
            range = record[LUMI_TOPOLOGY_RANGE];
            break;
        }
    }
    lumi_midi_out_set_range(out, route_config(c), port, range & 0x0F, range >> 4);
    if (lumi_midi_out_port_filter(out, message, (message[0] & 0xE0) == 0xC0 ? 2 : 3, port))
        (void)lumi_queue_push_event(out->usb, out->usb_held, message[0], message[1], message[2]);
}

/* From the host: on the master, to the handler when it is this block's;
 * otherwise on to the Nordic.
 */
static int from_usb(call *c, const uint8_t *m, uint16_t length)
{
    lumi_midi_out *out = c->env->out;
    int result, status;

    /* 4A from the host programs the OTP word in stock. LUMI_FIX_I8_SOURCE (held): only the
     * Nordic's does; the host's, which stock hands to the handler, is dropped unanswered. */
    if (LUMI_FIX_I8_SOURCE && m[4] == 0x4A && master(c))
        return LUMI_KEYS_OK;
    if (master(c) &&
        ((is_roli(m, length) && m[4] == 0x77 && !(m[5] & 0x40) && (m[5] == 0 || m[5] == c->in->device)) ||
         m[4] == 0x4A || is_mmc(m, length) || m[4] == 0x78)) {
        status = handle(c, m, length, &result);
        if (status != LUMI_KEYS_OK)
            return status;
        if (result)
            (void)lumi_queue_push_sysex(out->nordic, m, length);
        return LUMI_KEYS_OK;
    }
    if (!flag77(m, length))
        (void)lumi_queue_push_sysex(out->nordic, m, length);
    return LUMI_KEYS_OK;
}

/* From the Nordic: to the handler, and on to the host when USB-active. */
static int from_nordic(call *c, uint8_t *m, uint16_t length)
{
    lumi_midi_out *out = c->env->out;
    int result, status;

    if (flag77(m, length) && usb_active(c)) {
        (void)lumi_queue_push_sysex(out->usb, m, length);
        return LUMI_KEYS_OK;
    }
    if (is_wrapped(m, length)) {
        wrapped(c, m);
        return LUMI_KEYS_OK;
    }
    if (m[4] == 0x79 && usb_active(c)) {
        m[4] = 0xF0;
        (void)lumi_queue_push_sysex(out->usb, m + 4, (uint16_t)(length - 4));
        return LUMI_KEYS_OK;
    }
    status = handle(c, m, length, &result);
    if (status != LUMI_KEYS_OK)
        return status;
    if (result && usb_active(c))
        (void)lumi_queue_push_sysex(out->usb, m, length);
    return LUMI_KEYS_OK;
}

static int route_message(call *c, uint32_t source, uint8_t *m, uint16_t length)
{
    lumi_midi_in *in = c->in;
    int result, status;

    c->readable = readable_from(in, m, length);
    if (!is_roli(m, length) && !is_mmc(m, length) && !(length > 5 && m[0] == 0xF0 && m[1] == 0x7E) &&
        !is_wrapped(m, length))
        return LUMI_KEYS_OK;
    if (m[4] == 0x71) {
        if (m[5] <= 5)
            in->state71 = m[5];
        (void)lumi_queue_push_sysex(c->env->out->nordic, m, length);
    } else if (m[4] == 0x2B && in->state71 == 5) {
        status = handle(c, m, length, &result);
        if (status != LUMI_KEYS_OK)
            return status;
    } else if (m[4] == 0x78 && m[5] == 0x3C) {
        if (!readable(c, 6))
            return unreadable();
        if (m[6] == 0x31) {
            status = handle(c, m, length, &result);
            if (status != LUMI_KEYS_OK)
                return status;
        } else if (source != SOURCE_USB) {
            return from_nordic(c, m, length);
        } else {
            /* The Nordic's answer goes to the host only when the host asked. */
            if (m[6] == 0x2D)
                in->asked_2d = 1;
            else if (m[6] == 0x2F)
                in->asked_2f = 1;
            else if (m[6] == 0x28)
                in->asked_28 = 1;
        }
    }
    if (source == SOURCE_USB)
        return from_usb(c, m, length);
    if (source == SOURCE_NORDIC)
        return from_nordic(c, m, length);
    return LUMI_KEYS_OK;
}

static uint8_t take(lumi_queue *queue)
{
    uint8_t byte;

    lumi_queue_read(queue, &byte, 1);
    return byte;
}

/* Stock 0x08021208: the data bytes a status takes. */
static uint8_t classify(uint8_t status)
{
    if (status >= 0xC0 && status <= 0xDF)
        return 1;
    if (status == 0xF2)
        return 2;
    if (status == 0xF1 || status == 0xF3)
        return 1;
    if (status < 0xF1)
        return 2;
    return 0;
}

/* The byte at the parser's length, unchecked against its capacity as stock's. */
static int store(call *c, lumi_midi_in_parser *p, uint8_t byte)
{
    uint32_t at = (uint32_t)p->offset + p->length;

    /* I16: nothing past the parser's own buffer. */
    if (LUMI_FIX_I16 && p->length >= p->capacity)
        return LUMI_KEYS_OK;
    if (at >= sizeof c->in->buffer)
        return LUMI_KEYS_UNSUPPORTED;
    c->in->buffer[at] = byte;
    p->length = (uint16_t)(p->length + 1);
    return LUMI_KEYS_OK;
}

static int store3(call *c, lumi_midi_in_parser *p, uint8_t a, uint8_t b, uint8_t d)
{
    int result = store(c, p, a);

    if (result == LUMI_KEYS_OK)
        result = store(c, p, b);
    if (result == LUMI_KEYS_OK)
        result = store(c, p, d);
    return result;
}

/* Stock 0x080224C6. */
static int dispatch(call *c, lumi_midi_in_parser *p)
{
    int result = route_message(c, p->source, c->in->buffer + p->offset, p->length);

    if (result != LUMI_KEYS_OK)
        return result;
    p->state = 0;
    p->length = 0;
    return LUMI_KEYS_OK;
}

/* Ends a SysEx with what was stored. */
static int finish(call *c, lumi_midi_in_parser *p)
{
    int result = dispatch(c, p);

    p->sysex = 0;
    return result;
}

/* I16: a SysEx too long for the buffer is dropped whole; the parser waits for
 * the next start.
 */
static int drop(lumi_midi_in_parser *p)
{
    p->state = 0;
    p->length = 0;
    p->sysex = 0;
    return LUMI_KEYS_OK;
}

/* Code index F: one byte. */
static int single(call *c, lumi_midi_in_parser *p, uint8_t byte)
{
    uint8_t count;
    int result;

    if (byte > 0xF7) {
        short_midi(c, p->source, byte, 0, 0);
        return LUMI_KEYS_OK;
    }
    if (byte >= 0x80) {
        if (p->state == 3 && p->length != 0) {
            result = store(c, p, 0xF7);
            if (result == LUMI_KEYS_OK)
                result = dispatch(c, p);
            if (result != LUMI_KEYS_OK || byte == 0xF7)
                return result;
        }
        if (byte == 0xF0) {
            c->in->buffer[p->offset] = 0xF0;
            p->length = 1;
            p->state = 3;
            return LUMI_KEYS_OK;
        }
        count = classify(byte);
        if (byte > 0xF0 && count == 0) {
            p->state = 0;
            short_midi(c, p->source, byte, 0, 0);
        } else {
            p->running = byte;
            p->state = 1;
            p->count = count;
        }
        return LUMI_KEYS_OK;
    }
    switch (p->state) {
    case 3:
        result = store(c, p, byte);
        if (result == LUMI_KEYS_OK && p->length == p->capacity)
            result = LUMI_FIX_I16 ? drop(p) : dispatch(c, p);
        return result;
    case 1:
        if (p->count == 1) {
            short_midi(c, p->source, p->running, byte, 0);
        } else {
            p->first = byte;
            p->state = 2;
        }
        return LUMI_KEYS_OK;
    case 2:
        short_midi(c, p->source, p->running, p->first, byte);
        p->state = 1;
        return LUMI_KEYS_OK;
    default:
        return LUMI_KEYS_OK;
    }
}

/* One USB-MIDI event: its code index number and three bytes. */
static int parse_event(call *c, lumi_midi_in_parser *p, uint8_t code, uint8_t b1, uint8_t b2, uint8_t b3)
{
    int result;

    /* I16: a start always begins at the buffer's first byte. */
    if (code == 4 && b1 == 0xF0 && (LUMI_FIX_I16 || (int)p->capacity > p->length + 2)) {
        if (LUMI_FIX_I16 || p->sysex)
            p->length = 0;
        p->state = 3;
        p->running = 0;
        result = store3(c, p, 0xF0, b2, b3);
        p->sysex = 1;
        return result;
    }
    if (code == 4 || code == 7) {
        if (p->length + 2 >= p->capacity)
            return LUMI_FIX_I16 ? drop(p) : LUMI_KEYS_OK;
        if (!p->sysex) {
            p->length = 0;
            return LUMI_KEYS_OK;
        }
        p->state = 3;
        p->running = 0;
        result = store3(c, p, b1, b2, b3);
        /* I16: full without its end. */
        if (LUMI_FIX_I16 && code == 4 && p->length >= p->capacity)
            return drop(p);
        if (result == LUMI_KEYS_OK && (code == 7 || p->length >= p->capacity))
            result = finish(c, p);
        return result;
    }
    if (code == 5) {
        if (b1 != 0xF7 || p->capacity <= p->length) {
            short_midi(c, p->source, b1, 0, 0);
            return LUMI_KEYS_OK;
        }
        if (!p->sysex) {
            p->length = 0;
            return LUMI_KEYS_OK;
        }
        p->running = 0;
        p->state = 0;
        result = store(c, p, 0xF7);
        return result == LUMI_KEYS_OK ? finish(c, p) : result;
    }
    if (code == 6) {
        if (p->length + 1 >= p->capacity)
            return LUMI_FIX_I16 ? drop(p) : LUMI_KEYS_OK;
        if (!p->sysex) {
            p->length = 0;
            return LUMI_KEYS_OK;
        }
        p->running = 0;
        p->state = 0;
        result = store(c, p, b1);
        if (result == LUMI_KEYS_OK)
            result = store(c, p, b2);
        return result == LUMI_KEYS_OK ? finish(c, p) : result;
    }
    if (short_codes[code]) {
        p->running = b1;
        p->state = 1;
        p->count = classify(b1);
        short_midi(c, p->source, b1, b2, b3);
        return LUMI_KEYS_OK;
    }
    if (code == 0xF)
        return single(c, p, b1);
    return LUMI_KEYS_OK;
}

/* Skips to the next byte pair that can start an event and steps back onto it;
 * with three bytes or fewer left, empties the queue.
 */
static void resync(lumi_midi_in_parser *p, lumi_queue *queue)
{
    uint8_t code, byte;
    uint16_t used;

    p->length = 0;
    p->sysex = 0;
    p->running = 0;
    for (;;) {
        used = lumi_queue_used(queue);
        if (used <= 3) {
            /* I15: the bytes left are read away; the write offset is the producer's. */
            if (LUMI_FIX_I15) {
                while (used-- != 0)
                    (void)take(queue);
                return;
            }
            queue->read = 0;
            queue->write = 0;
            return;
        }
        code = take(queue);
        if (code > 0xF || code == 6 || code == 7)
            continue;
        byte = take(queue);
        if (!(byte & 0x80))
            continue;
        if ((code == 4 && byte == 0xF0) || (code > 7 && code == byte >> 4)) {
            lumi_queue_unread(queue, 2);
            return;
        }
    }
}

/* Stock's parser 0x08022AB8: events while more than three bytes are queued. */
static int parse(call *c, lumi_midi_in_parser *p, lumi_queue *queue)
{
    uint8_t code, b1, b2, b3;
    int result = LUMI_KEYS_OK;

    while (result == LUMI_KEYS_OK && lumi_queue_used(queue) > 3) {
        code = take(queue);
        if (code > 0xF) {
            resync(p, queue);
            continue;
        }
        b1 = take(queue);
        b2 = take(queue);
        b3 = take(queue);
        result = parse_event(c, p, code, b1, b2, b3);
    }
    return result;
}

static int env_ok(const lumi_midi_in_env *env)
{
    return env != NULL && env->out != NULL && env->route != NULL && env->topology != NULL && env->clock != NULL &&
           env->table != NULL && env->bus != NULL && env->bus->read != NULL && env->bus->write != NULL &&
           env->hooks != NULL && env->hooks->events.push != NULL && env->hooks->packet != NULL &&
           env->hooks->button != NULL && env->hooks->save != NULL;
}

int lumi_midi_in_nordic(lumi_midi_in *in, lumi_queue *queue, const lumi_midi_in_env *env)
{
    call c;

    if (in == NULL || queue == NULL || !env_ok(env))
        return LUMI_KEYS_INVALID;
    c.in = in;
    c.env = env;
    return parse(&c, &in->nordic, queue);
}

int lumi_midi_in_usb(lumi_midi_in *in, lumi_queue *queue, const lumi_midi_in_env *env)
{
    call c;

    if (in == NULL || queue == NULL || !env_ok(env))
        return LUMI_KEYS_INVALID;
    c.in = in;
    c.env = env;
    return parse(&c, &in->usb, queue);
}

int lumi_midi_in_route(lumi_midi_in *in, uint32_t source, uint8_t *message, uint16_t length,
                       const lumi_midi_in_env *env)
{
    call c;

    if (in == NULL || message == NULL || !env_ok(env))
        return LUMI_KEYS_INVALID;
    c.in = in;
    c.env = env;
    return route_message(&c, source, message, length);
}
