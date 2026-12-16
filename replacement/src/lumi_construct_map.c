/* TEST ONLY: oracle. Stock's start-up constructor through the address map, or
 * one of its callees: not in the image (build_application.py's ORACLE).
 * scripts/construct_direct_differential.py checks lumi_application_construct.c
 * against it. */
#include "lumi_construct_map.h"
#include "lumi_vm_core.h"

#include <stddef.h>

/* What owns a stock range. */
enum {
    PLAIN,  /* bytes of a typed field, or of the backing */
    VM,     /* lumi_vm_get/set */
    ZERO,   /* stock's zeros that nothing keeps: reads 0, takes only 0 */
    GLOBAL, /* the global key-handler flag, derived from the keys' handler */
    RING,   /* the Nordic's output and input rings */
    KEY,    /* the records below */
    ENTRY,
    RECORD,
    NATIVE
};

enum { NORDIC, OUT, LEDS, CONSUMER, KEYS, TOPOLOGY, CONFIG, LIGHTING, IN, VM_OBJECT, SCAN,
       BUTTONS, USB, SERVICE, STORE, BACKING };

typedef struct {
    uint32_t begin, end;
    uint8_t kind, object;
    uint32_t offset;
} segment;

#define B(field) BACKING, offsetof(lumi_construct_backing, field)

/* Sorted, not overlapping. */
static const segment segments[] = {
    {0x20000068u, 0x2000015Cu, PLAIN, NORDIC, offsetof(lumi_nordic, block)},
    {0x20000A4Cu, 0x20000A64u, RING, NORDIC, 0},
    {0x20000A64u, 0x20001264u, PLAIN, NORDIC, offsetof(lumi_nordic, buffers)},
    {0x20001264u, 0x20001268u, PLAIN, B(config_guard)},
    {0x200012ACu, 0x200013ADu, PLAIN, OUT, offsetof(lumi_midi_out, ports)},
    {0x200013B0u, 0x200013B4u, PLAIN, B(usb_callback)},
    {0x200013ECu, 0x2000174Cu, PLAIN, LEDS, offsetof(lumi_leds, block)},
    {LUMI_VM_OBJECT, 0x20004430u, VM, 0, 0},
    {0x20004430u, 0x20004434u, PLAIN, B(api_gap)},
    {0x20004434u, 0x2000443Cu, PLAIN, CONSUMER, offsetof(lumi_consumer, topology_started)},
    {VM_API, VM_SENDER, VM, 0, 0},
    {VM_SENDER, VM_MAP_END, PLAIN, B(config_sender)},
    {0x20004508u, 0x20004551u, PLAIN, KEYS, offsetof(lumi_keys, sounding_key)},
    {VM_SIDES, VM_SIDES + 8 * LUMI_SENSOR_KEYS, VM, 0, 0},
    {0x20004614u, 0x20004654u, PLAIN, B(key_header)},
    {0x20004654u, 0x20006754u, KEY, 0, 0},
    {0x20006754u, 0x20006755u, GLOBAL, 0, 0},
    {0x2000678Cu, 0x2000C0A5u, PLAIN, TOPOLOGY, offsetof(lumi_topology, image)},
    {0x2000C0AAu, 0x2000C10Au, PLAIN, B(handler)},
    {0x2000C10Au, 0x2000C122u, PLAIN, KEYS, offsetof(lumi_keys, littlefoot_pressure)},
    {0x2000C122u, 0x2000C13Au, PLAIN, B(handler[0x78])},
    {0x2000C304u, 0x2000CB60u, ENTRY, 0, 0},
    {0x2000CB60u, 0x2000D3BCu, PLAIN, B(config_defaults)},
    {0x2000D3BCu, 0x2000FA3Cu, ZERO, 0, 0}, /* 32 slots of 0x134 bytes */
    {0x2000FA3Cu, 0x2000FA3Eu, PLAIN, B(config_tail)},
    {0x2000FA3Eu, 0x2000FA3Fu, PLAIN, CONFIG, offsetof(lumi_config, table.memo_id)},
    {0x2000FA3Fu, 0x2000FA40u, PLAIN, B(config_tail[2])},
    {0x2000FA40u, 0x2000FA44u, PLAIN, CONFIG, offsetof(lumi_config, table.memo_index)},
    {0x2000FA44u, 0x2000FA48u, PLAIN, LIGHTING, offsetof(lumi_lighting, previous)},
    {0x2000FA48u, 0x2000FA4Cu, PLAIN, CONFIG, offsetof(lumi_config, first)},
    {0x2000FA5Au, 0x2000FA5Bu, PLAIN, IN, offsetof(lumi_midi_in, state71)},
    {0x2000FA88u, 0x2000FA89u, PLAIN, VM_OBJECT, offsetof(lumi_vm, power)},
    {0x2000FB00u, 0x2000FB01u, PLAIN, VM_OBJECT, offsetof(lumi_vm, scale_leds)},
    {0x2000FB01u, 0x2000FB19u, PLAIN, OUT, offsetof(lumi_midi_out, key_note)},
    {0x2000FB19u, 0x2000FB31u, PLAIN, LIGHTING, offsetof(lumi_lighting, fade)},
    {0x2000FB31u, 0x2000FB32u, PLAIN, OUT, offsetof(lumi_midi_out, keys_changed)},
    {0x2000FB34u, 0x2000FB98u, PLAIN, LIGHTING, offsetof(lumi_lighting, crossfade)},
    {0x2000FB98u, 0x2000FC08u, PLAIN, OUT, offsetof(lumi_midi_out, notes)},
    {0x2000FC08u, 0x200101C4u, PLAIN, SCAN, 0},
    {0x200101D0u, 0x20010230u, PLAIN, SCAN, offsetof(lumi_scan, reference)},
    {0x20010230u, 0x20010231u, PLAIN, CONSUMER, offsetof(lumi_consumer, ready)},
    {0x200102F8u, 0x200102FCu, PLAIN, SERVICE, offsetof(lumi_service, tick)},
    {0x2001036Cu, 0x2001042Cu, PLAIN, IN, offsetof(lumi_midi_in, leds)},
    {0x2001044Cu, 0x20010458u, PLAIN, BUTTONS, offsetof(lumi_buttons, down)},
    {0x20010458u, 0x2001045Cu, PLAIN, USB, offsetof(lumi_usb, state)},
    {0x2001045Cu, 0x20010464u, PLAIN, IN, offsetof(lumi_midi_in, usb_mode)},
    {0x20010464u, 0x20010468u, PLAIN, B(usb_gap)},
    {0x20010468u, 0x2001046Cu, PLAIN, LIGHTING, offsetof(lumi_lighting, link)},
    {0x20010474u, 0x20010478u, PLAIN, IN, offsetof(lumi_midi_in, usb_base)},
    {0x200110C4u, 0x200110C8u, PLAIN, LIGHTING, offsetof(lumi_lighting, ui_guard)},
    {0x200110C8u, 0x200110D0u, PLAIN, B(guards)},
    {0x200110D0u, 0x200118D0u, PLAIN, LEDS, offsetof(lumi_leds, curve)},
    {0x200118D0u, 0x20011C64u, PLAIN, B(pairs)},
    {0x20011C68u, 0x20011CA8u, PLAIN, LIGHTING, offsetof(lumi_lighting, ui)},
    {VM_TABLE, VM_TABLE + 12 * LUMI_VM_NATIVES, NATIVE, 0, 0},
    {0x20012194u, 0x20012198u, PLAIN, B(store_vtable)},
    {0x20012198u, 0x20012798u, RECORD, 0, 0},
    {0x20012798u, 0x200127A0u, PLAIN, STORE, offsetof(lumi_store, active)},
    {0x200127A0u, 0x200127A4u, PLAIN, B(store_tail)},
};

/* Each typed run above has exactly the stock run's bytes. */
#define SPAN(type, first, last) (offsetof(type, last) + sizeof(((type *)0)->last) - offsetof(type, first))
_Static_assert(sizeof(((lumi_nordic *)0)->block) == 0xF4, "Nordic block");
_Static_assert(sizeof(((lumi_nordic *)0)->buffers) == 0x800, "Nordic buffers");
_Static_assert(sizeof(((lumi_midi_out *)0)->ports) == 0x101, "port table");
_Static_assert(sizeof(((lumi_leds *)0)->block) == 0x360, "LED block");
_Static_assert(SPAN(lumi_consumer, topology_started, topology_sent) == 8, "topology times");
_Static_assert(SPAN(lumi_keys, sounding_key, sounding_count) == 0x49, "sounding layout");
_Static_assert(sizeof(((lumi_topology *)0)->image) == 0x5919, "topology");
_Static_assert(sizeof(((lumi_keys *)0)->littlefoot_pressure) == 0x18, "LittleFoot pressures");
_Static_assert(sizeof(((lumi_config *)0)->table.memo_id) == 1, "memo id");
_Static_assert(sizeof(((lumi_config *)0)->table.memo_index) == 4, "memo index");
_Static_assert(sizeof(((lumi_lighting *)0)->previous) == 4, "previous");
_Static_assert(SPAN(lumi_config, first, mpe) == 4, "channels");
_Static_assert(sizeof(((lumi_midi_out *)0)->key_note) == 0x18, "key notes");
_Static_assert(sizeof(((lumi_lighting *)0)->fade) == 0x18, "fades");
_Static_assert(sizeof(((lumi_lighting *)0)->crossfade) == 0x60, "crossfade");
_Static_assert(SPAN(lumi_lighting, crossfade, level) == 0x64, "level");
_Static_assert(SPAN(lumi_midi_out, notes, key_colour) == 0x70, "notes, key colours");
_Static_assert(offsetof(lumi_scan, ring) == 0x13C && SPAN(lumi_scan, frame, ring) == 0x5BC, "scan");
_Static_assert(sizeof(((lumi_scan *)0)->reference) == 0x60, "startup samples");
_Static_assert(sizeof(((lumi_midi_in *)0)->leds) == 0xC0, "MIDI LEDs");
_Static_assert(sizeof(((lumi_buttons *)0)->down) == 12, "buttons");
_Static_assert(SPAN(lumi_midi_in, usb_mode, usb_cluster) == 8, "USB mode, cluster");
_Static_assert(sizeof(((lumi_leds *)0)->curve) == 0x800, "curve");
_Static_assert(sizeof(((lumi_lighting *)0)->ui) == 0x40, "UI");
_Static_assert(SPAN(lumi_store, active, counter) == 8, "store state");

/* A record's stock bytes a typed field holds: from stock offset, size bytes. */
typedef struct {
    uint16_t stock;
    uint8_t size;
    uint16_t typed;
} field;

#define K(at, name) {at, sizeof(((lumi_key_state *)0)->name), offsetof(lumi_key_state, name)}
static const field key_fields[] = {
    K(0x38, glide_state), K(0x3C, contact), K(0x40, pressure_rate), K(0x44, position_rate),
    K(0x48, side_delta), K(0x4C, glide_centre), K(0x50, glide_baseline),
    K(0x58, recentre_pressure), K(0x5C, range), K(0x64, glide_window), K(0x68, glide_gain),
    K(0x70, last_pressure), K(0x78, position), K(0x7C, extreme), K(0x88, recentre_count),
    K(0x98, filter.estimate), K(0x9C, filter.variance), K(0xA4, channel), K(0xA5, note),
    K(0xA6, velocity), K(0xA7, pressure), K(0xA8, pressure_sent), K(0xA9, pressure_peak),
    K(0xAC, pressure_reference), K(0xB2, held_ticks), K(0xB4, output_ticks),
    K(0xBC, release_baseline), K(0xC0, bend_sent), K(0xC4, glide), K(0xE8, curve.lower_shape),
    K(0xEC, curve.upper_shape), K(0xF0, curve.minimum), K(0xF4, curve.maximum),
    K(0x100, attack_count), K(0x110, first), K(0x114, last), K(0x124, state),
    K(0x128, quiet_count), K(0x134, sensor_transform), K(0x13C, pressure_signal),
    K(0x140, filtered), K(0x144, onset_pressure), K(0x158, peak_signal),
    K(0x15C, pressure_calibration)};

#define E(at, name) {at, sizeof(((lumi_config_entry *)0)->name), offsetof(lumi_config_entry, name)}
static const field entry_fields[] = {E(0, id), E(4, min), E(8, max), E(0xC, value), E(0x10, save),
                                     E(0x11, active)};

#define R(at, name) {at, sizeof(((lumi_store_record *)0)->name), offsetof(lumi_store_record, name)}
static const field record_fields[] = {R(0, data.address), R(4, length), R(8, key), R(0x10, stored),
                                      R(0x18, tag), R(0x1B, name), R(0x2C, replace), R(0x2D, bit6)};

static const field native_fields[] = {{8, 2, 0}}; /* the name's id */

typedef struct {
    uint32_t stride;
    const field *fields;
    unsigned int count;
    uint32_t backing;
} record_kind;

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
static const record_kind records[] = {
    {0x160, key_fields, COUNT(key_fields), offsetof(lumi_construct_backing, key)},
    {20, entry_fields, COUNT(entry_fields), offsetof(lumi_construct_backing, config_entry)},
    {0x30, record_fields, COUNT(record_fields), offsetof(lumi_construct_backing, store_record)},
    {12, native_fields, COUNT(native_fields), offsetof(lumi_construct_backing, native)}};

_Static_assert(sizeof(((lumi_key_state *)0)->range) == 8 && sizeof(((lumi_key_state *)0)->extreme) == 8 &&
                   sizeof(((lumi_key_state *)0)->glide_gain) == 8 &&
                   sizeof(((lumi_key_state *)0)->sensor_transform) == 8,
               "key pairs");
_Static_assert(sizeof(((lumi_store_record *)0)->name) == 17 && sizeof(((lumi_store_record *)0)->data.address) == 4,
               "store record");
#if !LUMI_FIX_NATIVE
_Static_assert(sizeof(((lumi_vm *)0)->id[0]) == 2, "native id");
#endif

/* Where one stock byte is. */
enum { CELL_BYTE, CELL_VM, CELL_VALUE, CELL_RING };

typedef struct {
    int kind;
    uint8_t *at;              /* CELL_BYTE */
    uint32_t address;         /* CELL_VM */
    uint8_t value;            /* CELL_VALUE: what it reads, and the only byte it takes */
    unsigned int ring, shift; /* CELL_RING: the ring's buffer word */
} cell;

/* NULL when the caller has not bound it. */
static uint8_t *object(const lumi_construct_map *m, unsigned int which)
{
    const lumi_vm_env *env = m->vm_env;

    if (env == NULL)
        return NULL;
    switch (which) {
    case NORDIC: return (uint8_t *)m->nordic;
    case OUT: return (uint8_t *)env->out;
    case LEDS: return (uint8_t *)m->leds;
    case CONSUMER: return (uint8_t *)m->consumer;
    case KEYS: return (uint8_t *)env->keys;
    case TOPOLOGY: return (uint8_t *)env->topology;
    case CONFIG: return (uint8_t *)env->config;
    case LIGHTING: return (uint8_t *)m->lighting;
    case IN: return (uint8_t *)env->in;
    case VM_OBJECT: return (uint8_t *)m->vm;
    case SCAN: return (uint8_t *)m->scan;
    case BUTTONS: return (uint8_t *)m->buttons;
    case USB: return (uint8_t *)m->usb;
    case SERVICE: return (uint8_t *)m->service;
    case STORE: return (uint8_t *)env->store;
    default: return (uint8_t *)m->backing;
    }
}

/* The constructor's fills walk one segment at a time: the last one first. */
static const segment *find(lumi_construct_map *m, uint32_t address)
{
    size_t low = 0, high = COUNT(segments);

    if (m->hint < COUNT(segments) && address - segments[m->hint].begin < segments[m->hint].end - segments[m->hint].begin)
        return &segments[m->hint];
    while (low < high) {
        size_t middle = (low + high) / 2;

        if (address < segments[middle].begin)
            high = middle;
        else if (address >= segments[middle].end)
            low = middle + 1;
        else {
            m->hint = (uint32_t)middle;
            return &segments[middle];
        }
    }
    return NULL;
}

/* Fields are sorted by stock offset and do not overlap. */
static const field *find_field(const record_kind *r, uint32_t k)
{
    unsigned int low = 0, high = r->count;

    while (low < high) {
        unsigned int middle = (low + high) / 2;
        const field *f = &r->fields[middle];

        if (k < f->stock)
            high = middle;
        else if (k - f->stock >= f->size)
            low = middle + 1;
        else
            return f;
    }
    return NULL;
}

static int byte_cell(cell *c, uint8_t *at)
{
    c->kind = CELL_BYTE;
    c->at = at;
    return at != NULL;
}

static int value_cell(cell *c, int value)
{
    c->kind = CELL_VALUE;
    c->value = (uint8_t)(value != 0);
    return 1;
}

/* The rings: {u32 buffer, u16 size, read, write, two bytes padding}. */
static int ring_cell(const lumi_construct_map *m, uint32_t offset, cell *c)
{
    unsigned int i = offset / 12, k = offset % 12;
    lumi_queue *ring;

    if (m->nordic == NULL || m->backing == NULL)
        return 0;
    ring = &m->nordic->rings[i];
    if (k < 4) {
        c->kind = CELL_RING;
        c->ring = i;
        c->shift = 8 * k;
        return 1;
    }
    if (k < 6)
        return byte_cell(c, (uint8_t *)&ring->size + (k - 4));
    if (k < 8)
        return byte_cell(c, (uint8_t *)&ring->read + (k - 6));
    if (k < 10)
        return byte_cell(c, (uint8_t *)&ring->write + (k - 8));
    return byte_cell(c, &m->backing->ring_pad[i][k - 10]);
}

static int record_cell(const lumi_construct_map *m, unsigned int kind, uint32_t offset, cell *c)
{
    const record_kind *r = &records[kind - KEY];
    const lumi_vm_env *env = m->vm_env;
    uint32_t i = offset / r->stride, k = offset % r->stride;
    const field *f;
    uint8_t *typed;

    if (env == NULL || m->backing == NULL)
        return 0;
    switch (kind) {
    case KEY:
        if (env->keys == NULL)
            return 0;
        if (k == 0) /* the key's handler flag */
            return value_cell(c, env->keys->config.key_handler != LUMI_KEYS_HANDLER_LITTLEFOOT);
        typed = (uint8_t *)&env->keys->key[i];
        break;
    case ENTRY:
        if (env->config == NULL)
            return 0;
        typed = (uint8_t *)&env->config->table.entries[i];
        break;
    case RECORD:
        if (env->store == NULL || (k < 4 && env->store->record[i].data.buffer != NULL))
            return 0; /* the constructor's records hold flash, never a RAM buffer */
        typed = (uint8_t *)&env->store->record[i];
        break;
    default:
#if LUMI_FIX_NATIVE
        /* No VM, so no native table (lumi_vm.h): stock's bytes are the backing's. */
        return byte_cell(c, (uint8_t *)m->backing + r->backing + offset);
#else
        if (m->vm == NULL)
            return 0;
        typed = (uint8_t *)&m->vm->id[i];
        break;
#endif
    }
    f = find_field(r, k);
    if (f != NULL)
        return byte_cell(c, typed + f->typed + (k - f->stock));
    return byte_cell(c, (uint8_t *)m->backing + r->backing + offset);
}

static int locate(lumi_construct_map *m, uint32_t address, cell *c)
{
    const segment *s = find(m, address);
    uint8_t *at;

    if (s == NULL)
        return 0;
    switch (s->kind) {
    case PLAIN:
        at = object(m, s->object);
        return byte_cell(c, at == NULL ? NULL : at + s->offset + (address - s->begin));
    case VM:
        c->kind = CELL_VM;
        c->address = address;
        return 1;
    case ZERO: return value_cell(c, 0);
    case GLOBAL:
        if (m->vm_env == NULL || m->vm_env->keys == NULL)
            return 0;
        return value_cell(c, m->vm_env->keys->config.key_handler == LUMI_KEYS_HANDLER_APP_DEFAULT);
    case RING: return ring_cell(m, address - s->begin, c);
    default: return record_cell(m, s->kind, address - s->begin, c);
    }
}

/* A ring's buffer as a stock address: none, or the Nordic's own. */
static int ring_word(const lumi_construct_map *m, unsigned int i, uint32_t *word)
{
    const uint8_t *buffer = m->nordic->rings[i].buffer;

    if (buffer == NULL)
        *word = 0;
    else if (buffer == m->nordic->buffers[i])
        *word = LUMI_NORDIC_BUFFERS + LUMI_NORDIC_RING * i;
    else
        return 0;
    return 1;
}

static int set_ring_word(const lumi_construct_map *m, unsigned int i, uint32_t word)
{
    if (word == 0)
        m->nordic->rings[i].buffer = NULL;
    else if (word == LUMI_NORDIC_BUFFERS + LUMI_NORDIC_RING * i)
        m->nordic->rings[i].buffer = m->nordic->buffers[i];
    else
        return 0;
    return 1;
}

static int get(const lumi_construct_map *m, const cell *c, uint8_t *byte)
{
    lumi_vm_call call;
    uint32_t word;

    switch (c->kind) {
    case CELL_BYTE: *byte = *c->at; return 1;
    case CELL_VALUE: *byte = c->value; return 1;
    case CELL_RING:
        if (!ring_word(m, c->ring, &word))
            return 0;
        *byte = (uint8_t)(word >> c->shift);
        return 1;
    default:
        if (!lumi_vm_begin(&call, m->vm, m->vm_env))
            return 0;
        *byte = (uint8_t)lumi_vm_get(&call, c->address, 1);
        return call.status == LUMI_KEYS_OK;
    }
}

static int set(const lumi_construct_map *m, const cell *c, uint8_t byte)
{
    lumi_vm_call call;
    uint32_t word;

    switch (c->kind) {
    case CELL_BYTE: *c->at = byte; return 1;
    case CELL_VALUE: return byte == c->value;
    case CELL_RING:
        if (!ring_word(m, c->ring, &word))
            return 0;
        return set_ring_word(m, c->ring, (word & ~(0xFFu << c->shift)) | (uint32_t)byte << c->shift);
    default:
        if (!lumi_vm_begin(&call, m->vm, m->vm_env))
            return 0;
        lumi_vm_set(&call, c->address, byte, 1);
        return call.status == LUMI_KEYS_OK;
    }
}

static void refuse(lumi_construct_map *m, uint32_t address)
{
    if (m->refusals++ == 0)
        m->refused = address;
}

static int in_ram(uint32_t address, unsigned int size)
{
    return address >= LUMI_CONSTRUCT_RAM && address - LUMI_CONSTRUCT_RAM <= LUMI_CONSTRUCT_RAM_END - LUMI_CONSTRUCT_RAM - size;
}

/* The segment that holds all size bytes from address, or NULL. */
static const segment *whole(lumi_construct_map *m, uint32_t address, unsigned int size)
{
    const segment *s = find(m, address);

    return s != NULL && size <= s->end - s->begin && address - s->begin <= s->end - s->begin - size ? s : NULL;
}

uint32_t lumi_construct_map_read(void *context, uint32_t address, unsigned int size)
{
    lumi_construct_map *m = context;
    const segment *s;
    lumi_vm_call call;
    uint32_t value = 0;
    unsigned int k;
    uint8_t *at, byte;
    cell c;

    if (address >= LUMI_CONSTRUCT_RAM_END || address + size <= LUMI_CONSTRUCT_RAM) {
        if (m->outside == NULL || m->outside->read == NULL) {
            refuse(m, address);
            return 0;
        }
        return m->outside->read(m->outside->context, address, size);
    }
    if (size == 0 || size > 4 || !in_ram(address, size)) {
        refuse(m, address);
        return 0;
    }
    s = whole(m, address, size);
    if (s != NULL && s->kind == PLAIN && (at = object(m, s->object)) != NULL) {
        at += s->offset + (address - s->begin);
        for (k = 0; k < size; ++k)
            value |= (uint32_t)at[k] << 8 * k;
        return value;
    }
    if (s != NULL && s->kind == ZERO)
        return 0;
    if (s != NULL && s->kind == VM) {
        if (lumi_vm_begin(&call, m->vm, m->vm_env)) {
            value = lumi_vm_get(&call, address, size);
            if (call.status == LUMI_KEYS_OK)
                return value;
        }
        refuse(m, address);
        return 0;
    }
    for (k = 0; k < size; ++k) {
        if (!locate(m, address + k, &c) || !get(m, &c, &byte)) {
            refuse(m, address + k);
            return 0;
        }
        value |= (uint32_t)byte << 8 * k;
    }
    return value;
}

void lumi_construct_map_write(void *context, uint32_t address, unsigned int size, uint32_t value)
{
    lumi_construct_map *m = context;
    const segment *s;
    lumi_vm_call call;
    unsigned int k;
    uint8_t *at;
    cell c[4];

    if (address >= LUMI_CONSTRUCT_RAM_END || address + size <= LUMI_CONSTRUCT_RAM) {
        if (m->outside == NULL || m->outside->write == NULL)
            refuse(m, address);
        else
            m->outside->write(m->outside->context, address, size, value);
        return;
    }
    if (size == 0 || size > 4 || !in_ram(address, size)) {
        refuse(m, address);
        return;
    }
    s = whole(m, address, size);
    if (s != NULL && s->kind == PLAIN && (at = object(m, s->object)) != NULL) {
        at += s->offset + (address - s->begin);
        for (k = 0; k < size; ++k)
            at[k] = (uint8_t)(value >> 8 * k);
        return;
    }
    if (s != NULL && s->kind == ZERO) {
        if ((value & 0xFFFFFFFFu >> (32 - 8 * size)) != 0)
            refuse(m, address);
        return;
    }
    if (s != NULL && s->kind == VM) {
        if (!lumi_vm_begin(&call, m->vm, m->vm_env))
            refuse(m, address);
        else {
            lumi_vm_set(&call, address, value, size); /* all or nothing */
            if (call.status != LUMI_KEYS_OK)
                refuse(m, address);
        }
        return;
    }
    for (k = 0; k < size; ++k)
        if (!locate(m, address + k, &c[k]) || (c[k].kind == CELL_VALUE && c[k].value != (uint8_t)(value >> 8 * k))) {
            refuse(m, address + k);
            return;
        }
    /* A ring's buffer word whole: its bytes one by one would pass through
     * words that are no buffer. */
    if (size == 4 && c[0].kind == CELL_RING && c[0].shift == 0) {
        if (!set_ring_word(m, c[0].ring, value))
            refuse(m, address);
        return;
    }
    for (k = 0; k < size; ++k)
        if (!set(m, &c[k], (uint8_t)(value >> 8 * k))) {
            refuse(m, address + k); /* the bytes before it are written */
            return;
        }
}
