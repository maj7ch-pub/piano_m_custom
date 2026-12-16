/* Stock's host packet decoder 0x0802E17C (rea/stm32-asm/vm-notes.md section
 * 10): after the 6-byte header and the checksum, 7-bit fields of one type
 * after another. Stock's reader has no bound and reads on past the packet;
 * here it reads up to the readable bytes. The two messages to the Nordic are
 * built in byte arrays laid out as stock's stack frames, so that names and
 * messages longer than stock's places overlap as stock's do.
 */
#include "lumi_vm_core.h"

#include <stddef.h>

#include "lumi_fix.h"
#include "lumi_packet.h"
#include "lumi_queue.h"

typedef struct {
    lumi_vm_call *c;
    const uint8_t *message;
    uint32_t readable; /* fixed (F18): the payload's end */
    uint32_t at;   /* stock's reader: the byte read next */
    uint32_t bits; /* 7 a byte from the payload's size, 7 less at each byte */
    uint32_t pos;  /* the bit within the byte */
} reader;

/* Fixed (F18): the call's status once a field has read past the payload, which
 * ends the packet as a failure does, with nothing more read or changed;
 * decode() makes it OK again. No other status of a call has this value.
 */
#define ENDED LUMI_KEYS_INVALID

static int ok(const lumi_vm_call *c)
{
    return c->status == LUMI_KEYS_OK;
}

static uint32_t get8(lumi_vm_call *c, uint32_t address)
{
    return lumi_vm_get(c, address, 1);
}

static uint32_t get16(lumi_vm_call *c, uint32_t address)
{
    return lumi_vm_get(c, address, 2);
}

#if !LUMI_FIX_NATIVE /* the program's sequence number only */
static uint32_t get32(lumi_vm_call *c, uint32_t address)
{
    return lumi_vm_get(c, address, 4);
}
#endif

static void set8(lumi_vm_call *c, uint32_t address, uint32_t value)
{
    lumi_vm_set(c, address, value, 1);
}

static void set16(lumi_vm_call *c, uint32_t address, uint32_t value)
{
    lumi_vm_set(c, address, value, 2);
}

static void set32(lumi_vm_call *c, uint32_t address, uint32_t value)
{
    lumi_vm_set(c, address, value, 4);
}

/* Stock 0x08026120: n bits, low first, 7 a byte. Each byte is taken whole
 * where the field goes on into the next: its bit 7 lands in the result too.
 */
static uint32_t read_bits(reader *r, uint32_t n)
{
    uint32_t result = 0, shift = 0, avail, v;

    do {
        if (!ok(r->c))
            return 0;
        if (r->at >= r->readable) {
            if (!LUMI_FIX_F18)
                return (uint32_t)lumi_vm_unsupported(r->c);
            r->c->status = ENDED;
            return 0;
        }
        v = lumi_vm_asr(r->message[r->at], r->pos);
        avail = 7 - r->pos;
        if (lumi_vm_signed(avail) > lumi_vm_signed(n)) {
            r->pos += n;
            return result | lumi_vm_lsl((lumi_vm_lsl(1, n) - 1) & v, shift);
        }
        result |= lumi_vm_lsl(v, shift);
        ++r->at;
        r->pos = 0;
        r->bits -= 7;
        n -= avail;
        shift += avail;
    } while (lumi_vm_signed(n) > 0);
    return result;
}

/* Whether more than bits bits are left, compared signed. */
static int room(const reader *r, int32_t bits)
{
    return lumi_vm_signed(r->bits - r->pos) > bits;
}

static void api_on(lumi_vm_call *c)
{
    if (get8(c, VM_API) == 0)
        set8(c, VM_API, 1);
}

static void ping(lumi_vm_call *c)
{
    set32(c, VM_CHANGED, c->env->tick);
}

static void to_nordic(lumi_vm_call *c, const uint8_t *message, uint16_t length)
{
    if (ok(c) && c->env->out->nordic != NULL)
        lumi_queue_push_sysex(c->env->out->nordic, message, length);
}

/* Stock 0x0802B99C: the device byte of the record with this uid, else 0. */
static uint8_t device_of(lumi_vm_call *c, uint32_t uid)
{
    const uint8_t *record = lumi_topology_find(c->env->topology, uid);

    return record != NULL ? record[LUMI_TOPOLOGY_INDEX] : 0;
}

/* Type 1: a command; above 5, the end. */
static int command(reader *r)
{
    lumi_vm_call *c = r->c;
    uint32_t dirty;

    if (!room(r, 8))
        return 0;
    api_on(c);
    ping(c);
    switch (read_bits(r, 9)) {
    case 0:
        api_on(c);
        break;
    case 1:
        set8(c, IN_TOPOLOGY_DUE, 1);
        break;
    case 2: /* the host lets go: the program saved, the stored one back unless it was dirty */
        if (get8(c, VM_API) == 0)
            break;
        dirty = get8(c, VM_DIRTY);
        set8(c, VM_API, 0);
        lumi_vm_save_program(c);
        if (dirty == 0)
            lumi_vm_load_program(c);
        break;
    case 3:
        break;
    case 4:
        set8(c, VM_SAVE_BLOCK, 1);
        break;
    case 5:
        set8(c, VM_DIRTY, 1);
        break;
    default:
        return 0;
    }
    return 1;
}

#if !LUMI_FIX_NATIVE
/* k writes of value from *i on, the end a 32-bit sum. */
static void fill(lumi_vm_call *c, uint32_t *i, uint32_t k, uint32_t value)
{
    uint32_t end = *i + k;

    for (; *i != end && ok(c); ++*i)
        lumi_vm_write_byte(c, *i, value);
}

/* Type 2: byte ops on the program, which change it only when the packet's
 * sequence number is the one after the last; the ops are read either way.
 */
static int program(reader *r)
{
    lumi_vm_call *c = r->c;
    uint32_t sequence, next, match, i = 0, last = 0, k;

    if (!room(r, 0x12))
        return 0;
    api_on(c);
    ping(c);
    sequence = read_bits(r, 16);
    next = (get32(c, VM_SEQUENCE) + 1) & 0x3FF;
    match = next == sequence;
    if (match)
        set32(c, VM_SEQUENCE, next);
    while (ok(c)) {
        switch (read_bits(r, 3)) {
        case 0:
            return 1;
        case 2:
            i += read_bits(r, 4);
            break;
        case 3:
            i += read_bits(r, 8);
            break;
        case 4:
            do {
                last = read_bits(r, 8) & 0xFF;
                if (match)
                    lumi_vm_write_byte(c, i++, last);
            } while (read_bits(r, 1) != 0 && ok(c));
            break;
        case 5:
            k = read_bits(r, 4);
            last = read_bits(r, 8) & 0xFF;
            if (match)
                fill(c, &i, k, last);
            break;
        case 6:
            k = read_bits(r, 4);
            if (match)
                fill(c, &i, k, last);
            break;
        case 7:
            k = read_bits(r, 8);
            last = read_bits(r, 8) & 0xFF;
            if (match)
                fill(c, &i, k, last);
            break;
        default: /* 1, and the values above 7 the whole bytes can give */
            if (match)
                set8(c, VM_ENABLED, 1);
            return 1;
        }
    }
    return 1;
}

/* Type 3: an event of id 0 for the program. */
static int message(reader *r)
{
    uint32_t a, b, d;

    if (!room(r, 0x5F))
        return 0;
    ping(r->c);
    a = read_bits(r, 32);
    b = read_bits(r, 32);
    d = read_bits(r, 32);
    lumi_vm_push_event(r->c, 0, a, b, d);
    return 1;
}
#endif

/* Stock 0x0802A374: n bytes to the Nordic as F0 00 21 10 46 bytes F7, built in
 * its 0x180-byte frame: the bytes from 0, the message from 0x80. From 0x81
 * bytes on they reach the message's place before its header and zeros replace
 * them, and from 0xFB on the end byte lands past the frame.
 */
static int to_nordic_message(reader *r)
{
    static const uint8_t header[6] = {0xF0, 0x00, 0x21, 0x10, 0x46, 0x00};
    lumi_vm_call *c = r->c;
    uint8_t frame[0x180];
    uint32_t n = read_bits(r, 7), j;

    if (lumi_vm_signed(r->bits - r->pos) < lumi_vm_signed(7 * n))
        return 0;
    api_on(c);
    ping(c);
    for (j = 0; j != n; ++j)
        frame[j] = (uint8_t)read_bits(r, 7);
    if (!ok(c))
        return 0;
    /* Fixed (F29): a message longer than its place is read and not sent. */
    if (LUMI_FIX_F29 && n > 0x80)
        return 1;
    if (n >= 0xFB)
        return lumi_vm_unsupported(c);
    for (j = 0; j < sizeof header; ++j)
        frame[0x80 + j] = header[j];
    for (j = 0x86; j < sizeof frame; ++j)
        frame[j] = 0;
    for (j = 0; j < n; ++j)
        frame[0x85 + j] = frame[j];
    frame[0x85 + n] = 0xF7;
    to_nordic(c, &frame[0x80], (uint16_t)(n + 6));
    return 1;
}

/* With a host program in charge and the id active, its value to the host. */
static void notify(lumi_vm_call *c, const lumi_config_env *env, uint32_t id)
{
    lumi_config_table *table = &c->env->config->table;

    if (get8(c, VM_API) != 0 && lumi_config_table_active(table, id))
        lumi_vm_result(c, lumi_config_notify(env, c->env->in->device, id, lumi_config_table_value(table, id)));
}

/* Config command 1: the entry's value and range in a packet of type 0x10 to
 * the block that asks, or of type 0x18 to the host for block 0.
 */
static void reply(lumi_vm_call *c, uint32_t block, uint32_t id)
{
    lumi_config_table *table = &c->env->config->table;
    uint8_t device = device_of(c, block);
    int32_t value = lumi_config_table_value(table, id), min = 0, max, index;
    lumi_packet packet;

    if (lumi_config_table_find(table, id, &index))
        min = table->entries[index].min;
    max = lumi_config_table_max(table, id);
    if (block == 0)
        lumi_packet_begin_timed(&packet, 0, c->env->in->device);
    else
        lumi_packet_begin(&packet, device);
    if (lumi_packet_room(&packet, 0x73)) {
        lumi_packet_bits(&packet, block != 0 ? 0x10 : 0x18, 7);
        lumi_packet_bits(&packet, 4, 4);
        lumi_packet_bits(&packet, id, 8);
        lumi_packet_bits(&packet, (uint32_t)value, 32);
        lumi_packet_bits(&packet, (uint32_t)min, 32);
        lumi_packet_bits(&packet, (uint32_t)max, 32);
    }
    lumi_packet_finish(&packet);
    lumi_vm_result(c, lumi_midi_out_route(c->env->out, lumi_vm_route(c), packet.data,
                                          lumi_packet_length(&packet)));
}

static int32_t cluster_blocks(lumi_vm_call *c)
{
    const uint8_t *at = &c->env->topology->image[LUMI_TOPOLOGY_BLOCKS];

    return lumi_vm_signed(at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24);
}

/* Type 0x10: the config. A set goes to the program as event 0xE with the id
 * as read, and to the table by its low byte.
 */
static int config(reader *r)
{
    lumi_vm_call *c = r->c;
    lumi_config *config = c->env->config;
    lumi_config_table *table = &config->table;
    lumi_config_env env;
    uint32_t id, block, a, b, d;
    int32_t value, current, index;

    switch (read_bits(r, 4)) {
    case 0: /* set, from the host */
        id = read_bits(r, 8);
        value = lumi_vm_signed(read_bits(r, 32));
        if (!ok(c) || (current = lumi_config_table_value(table, id & 0xFF)) == value)
            return 1;
        lumi_vm_push_event(c, 0xE, id, (uint32_t)value, (uint32_t)current);
        lumi_vm_config_env(c, &env);
        lumi_vm_result(c, lumi_config_set_cluster(config, &env, c->env->topology, id & 0xFF, value));
        return 1;
    case 1: /* request */
        block = read_bits(r, 32);
        id = read_bits(r, 8) & 0xFF;
        if (ok(c))
            reply(c, block, id);
        return 1;
    case 2: /* sync */
        set8(c, VM_SYNC, 1);
        set32(c, VM_SYNC_INDEX, 0);
        set32(c, VM_SYNC_DUE, c->env->tick + 100);
        return 1;
    case 4: /* the whole entry, without the follow-ups */
        id = read_bits(r, 8);
        a = read_bits(r, 32);
        b = read_bits(r, 32);
        d = read_bits(r, 32);
        if (ok(c) && lumi_config_table_find(table, id & 0xFF, &index)) {
            table->entries[index].min = lumi_vm_signed(b);
            table->entries[index].max = lumi_vm_signed(d);
            table->entries[index].value = lumi_vm_signed(a);
        }
        return 1;
    case 8: /* set, from another block of the cluster: no broadcast */
        id = read_bits(r, 8);
        value = lumi_vm_signed(read_bits(r, 32));
        if (!ok(c) || (current = lumi_config_table_value(table, id & 0xFF)) == value || cluster_blocks(c) <= 1)
            return 1;
        /* Fixed (LUMI_FIX_JOIN_OCTAVE): another block's topology octave is not this block's. */
        if (LUMI_FIX_JOIN_OCTAVE && (id & 0xFF) == 8)
            return 1;
        lumi_vm_push_event(c, 0xE, id, (uint32_t)value, (uint32_t)current);
        lumi_config_table_set(table, id & 0xFF, value);
        lumi_vm_config_env(c, &env);
        lumi_vm_result(c, lumi_config_changed(config, &env, id & 0xFF, value));
        notify(c, &env, id & 0xFF);
        return 1;
    default: /* 3, 5, 6, 7 and above 8 */
        return 0;
    }
}

/* Type 0x20: a name to the Nordic as F0 00 21 10 78 3D 04 name 00 F7, built in
 * stock's 0x84-byte frame: the name from 0x14, the message from 0x38. From 37
 * bytes on the name reaches the message's place before its header and zeros
 * replace it, from 44 on the copy reads bytes it has written, and from 68 on
 * the end byte lands past the frame.
 */
static int name(reader *r)
{
    static const uint8_t header[8] = {0xF0, 0x00, 0x21, 0x10, 0x78, 0x3D, 0x04, 0x00};
    lumi_vm_call *c = r->c;
    uint8_t frame[0x84];
    uint32_t n = read_bits(r, 7) & 0xFF, j, v;

    for (j = 0x14; j < 0x35; ++j)
        frame[j] = 0;
    for (j = 0; j < n; ++j) {
        v = read_bits(r, 7);
        if (0x14 + j < sizeof frame)
            frame[0x14 + j] = (uint8_t)v;
    }
    if (!ok(c))
        return 0;
    /* Fixed (F29): a name longer than its place is read and not sent. */
    if (LUMI_FIX_F29 && n > 0x38 - 0x14)
        return 1;
    if (n >= 68)
        return lumi_vm_unsupported(c);
    for (j = 0; j < sizeof header; ++j)
        frame[0x38 + j] = header[j];
    for (j = 0x40; j < 0x78; ++j)
        frame[j] = 0;
    for (j = 0; j < n; ++j)
        frame[0x3F + j] = frame[0x14 + j];
    frame[0x3F + n] = 0;
    frame[0x40 + n] = 0xF7;
    to_nordic(c, &frame[0x38], (uint16_t)(n + 9));
    return 1;
}

/* One field of a type and what follows it; 0 to end the packet. */
static int field(reader *r)
{
    static const uint8_t version[6] = {0xF0, 0x00, 0x21, 0x10, 0x49, 0xF7};
    lumi_vm_call *c = r->c;

    switch (read_bits(r, 7)) {
    case 1:
        return command(r);
#if !LUMI_FIX_NATIVE
    case 2:
        return program(r);
    case 3:
        return message(r);
#else
    /* c2.2.0 has no program to write or to message: the packet ends, as at an unknown type. */
#endif
    case 4:
        return room(r, 6) && to_nordic_message(r);
    case 0x10:
        return config(r);
    case 0x11: /* factory reset */
        if (ok(c)) {
            lumi_config_table_reset(&c->env->config->table);
            lumi_vm_factory_reset(c);
        }
        return 1;
    case 0x12:
        to_nordic(c, version, sizeof version);
        return 1;
    case 0x20:
        return name(r);
    default: /* 0, 5 to 15, and above 0x12 but 0x20 */
        return 0;
    }
}

static void decode(lumi_vm_call *c, const uint8_t *message, uint32_t length, uint32_t readable)
{
    reader r;
    uint32_t size = length - 8;

    if (length - 7 <= 1)
        return;
    if (length < 8) {
        if (!LUMI_FIX_F18) /* fixed: ignored */
            lumi_vm_unsupported(c); /* stock's checksum reads on without end */
        return;
    }
    if (lumi_packet_checksum(message + 6, size) != message[6 + size])
        return;
    r.c = c;
    r.message = message;
    r.readable = LUMI_FIX_F18 ? 6 + size : readable;
    r.at = 6;
    r.bits = 7 * size;
    r.pos = 0;
    while (ok(c) && room(&r, 6) && field(&r))
        ;
    if (LUMI_FIX_F18 && c->status == ENDED)
        c->status = LUMI_KEYS_OK;
}

/* Stock 0x0802E1F4, at every end: the sequence number acknowledged. */
static void acknowledge(lumi_vm_call *c)
{
    uint32_t sequence = get16(c, VM_SEQUENCE);

    if (get16(c, VM_ACK) == sequence)
        return;
    set16(c, VM_ACK, sequence);
    if (get16(c, VM_ACK + 2) > 10)
        set16(c, VM_ACK + 2, 10);
    set16(c, VM_ACK + 4, 300);
}

int lumi_vm_packet(lumi_vm *vm, const lumi_vm_env *env, const uint8_t *message, uint16_t length,
                   uint32_t readable)
{
    lumi_vm_call c;

    if (message == NULL || readable < length || !lumi_vm_begin(&c, vm, env))
        return LUMI_KEYS_INVALID;
    decode(&c, message, length, readable);
    acknowledge(&c);
    return c.status;
}
