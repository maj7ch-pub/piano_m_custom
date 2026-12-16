#include "lumi_fix.h"

/* c2.2.0 has no VM (LUMI_FIX_NATIVE): src/lumi_native.c in its place. */
#if !LUMI_FIX_NATIVE

#include "lumi_checks.h"
#include "lumi_diag.h"
#include "lumi_vm_core.h"

#include <stddef.h>

#include "lumi_f32.h"
#include "lumi_fix.h"
#include "lumi_packet.h"
#include "lumi_queue.h"
#include "lumi_vm_program_core.h"
#include "lumi_vm_reset_core.h"
#include "lumi_pace.h"
#ifdef LUMI_DEVICE
#include "lumi_service.h"
#endif

/* Not in lumi_fix.h yet: a pop with the stack empty (sp at the top) is a stack
 * underflow, where stock reads the word at the top and leaves sp past it. */
#ifndef LUMI_FIX_VM_POP
#define LUMI_FIX_VM_POP LUMI_FIX
#endif

/* lumi_midi_in's bytes inside the image. */
#define IN_RPN_CHANNEL 0x200036B8u
#define IN_RPN_PARAMETER 0x200036BAu
#define IN_RPN_VALUE 0x200036BCu
#define IN_RPN 0x200036BEu /* 16 x {msb, lsb, kind, data_lsb} */
#define IN_RPN_END 0x200036FEu

/* The image bytes the VM holds itself, as three runs of image offsets. */
#define PLAIN_A_END (IN_RPN_CHANNEL - LUMI_VM_OBJECT)
#define PLAIN_B (IN_RPN_END - LUMI_VM_OBJECT)
#define PLAIN_B_END (IN_TOPOLOGY_DUE - LUMI_VM_OBJECT)
#define PLAIN_C (PLAIN_B_END + 1)

#define ROUTER_END VM_SLOTS
#define SLIDE_END 0x20004430u

enum { TOP, EXIT }; /* where the task goes on from the 1000 ms check */

/* Stock's error texts (0x08031B30). */
static const char *const errors[8] = {"OK",
                                      "Timed-out",
                                      "Illegal instruction",
                                      "Stack overflow",
                                      "Stack underflow",
                                      "Illegal access",
                                      "Division by zero",
                                      "Unknown function"};

static void put16(uint8_t *at, uint32_t value)
{
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8);
}

static void put32(uint8_t *at, uint32_t value)
{
    put16(at, value);
    put16(at + 2, value >> 16);
}

/* Where one stock byte lives here: a byte, or one byte of a 16- or 32-bit field
 * or of a float's bits.
 */
typedef struct {
    void *at;
    unsigned int size, shift;
    int real;  /* at is a float */
    int fixed; /* stock's constant, never written */
} cell;

/* The router's own fields as stock's constructor sets them (0x0802ED3C,
 * 0x0802ED72) and nothing changes after: a word 0x3001, then its sender, P.
 */
static const uint8_t router_fields[8] = {0x01, 0x30, 0x00, 0x00,
                                         (uint8_t)LUMI_VM_OBJECT, (uint8_t)(LUMI_VM_OBJECT >> 8),
                                         (uint8_t)(LUMI_VM_OBJECT >> 16), (uint8_t)(LUMI_VM_OBJECT >> 24)};

static int field(cell *cell, void *at, unsigned int size, uint32_t index)
{
    cell->at = at;
    cell->size = size;
    cell->shift = 8 * index;
    cell->real = cell->fixed = 0;
    return 1;
}

static int byte_at(cell *cell, uint8_t *at)
{
    return field(cell, at, 1, 0);
}

static int real_byte(cell *cell, float *at, uint32_t index)
{
    field(cell, at, 4, index);
    cell->real = 1;
    return 1;
}

static int fixed_byte(cell *cell, const uint8_t *at)
{
    field(cell, (void *)at, 1, 0);
    cell->fixed = 1;
    return 1;
}

/* fits() fails from here on too: the fast loop finds both in vm->sane. */
int lumi_vm_unsupported(lumi_vm_call *c)
{
    c->status = LUMI_KEYS_UNSUPPORTED;
    c->vm->sane = 0;
    return 0;
}

static int in_byte(lumi_midi_in *in, uint32_t address, cell *cell)
{
    lumi_midi_in_rpn *rpn;
    uint32_t i;

    if (address == IN_RPN_CHANNEL)
        return byte_at(cell, &in->rpn_channel);
    if (address - IN_RPN_PARAMETER < 2)
        return field(cell, &in->rpn_parameter, 2, address - IN_RPN_PARAMETER);
    if (address - IN_RPN_VALUE < 2)
        return field(cell, &in->rpn_value, 2, address - IN_RPN_VALUE);
    i = address - IN_RPN;
    rpn = &in->rpn[i >> 2];
    switch (i & 3) {
    case 0:
        return byte_at(cell, &rpn->msb);
    case 1:
        return byte_at(cell, &rpn->lsb);
    case 2:
        return byte_at(cell, &rpn->kind);
    default:
        return byte_at(cell, &rpn->data_lsb);
    }
}

/* The duplicate filter and the SysEx collector, from VM_FILTER. */
static int filter_byte(lumi_vm *vm, lumi_midi_out *out, uint32_t i, cell *cell)
{
    if (i == 0)
        return byte_at(cell, &out->filter);
    if (i == 1)
        return byte_at(cell, &vm->spare[3]);
    if (i < 0x22)
        return field(cell, &out->last_bend[(i - 2) >> 1], 2, (i - 2) & 1);
    if (i < 0x32)
        return byte_at(cell, &out->last_pressure[i - 0x22]);
    if (i < 0x52)
        return byte_at(cell, &vm->filter_gap[i - 0x32]);
    if (i < 0x62)
        return byte_at(cell, &out->last_slide[i - 0x52]);
    if (i < 0xAA)
        return byte_at(cell, &out->poly[(i - 0x62) / 3][(i - 0x62) % 3]);
    if (i < 0x12A)
        return byte_at(cell, &out->sysex[i - 0xAA]);
    if (i == 0x12A)
        return byte_at(cell, &out->sysex_length);
    return byte_at(cell, &vm->spare[4]);
}

static int bend_byte(lumi_midi_out_bend *bend, uint32_t i, cell *cell)
{
    if (i < 4)
        return field(cell, &bend->counter, 4, i);
    if (i < 6)
        return field(cell, &bend->current, 2, i - 4);
    return field(cell, &bend->target, 2, i - 6);
}

static int slot_byte(lumi_chord_slot *slot, uint32_t i, cell *cell)
{
    if (i == 0)
        return byte_at(cell, &slot->channel);
    if (i == 1)
        return byte_at(cell, &slot->note);
    if (i < 4)
        return field(cell, &slot->offsets, 2, i - 2);
    return field(cell, &slot->scale, 2, i - 4);
}

/* Stock's byte at address as the VM reaches it; 0, and the call unsupported,
 * where it is not modelled.
 */
static int locate(lumi_vm_call *c, uint32_t address, cell *cell)
{
    lumi_vm *vm = c->vm;
    const lumi_vm_env *env = c->env;
    lumi_keys_channels *channels = &env->keys->channels;
    lumi_config *config = env->config;
    uint32_t i;

    if (c->status != LUMI_KEYS_OK)
        return 0;
    if (address - VM_SIDES < 8 * LUMI_SENSOR_KEYS) {
        i = (address - VM_SIDES) >> 2;
        return real_byte(cell, &env->sides[i % LUMI_SENSOR_KEYS].side[i / LUMI_SENSOR_KEYS], address & 3);
    }
    if (address < LUMI_VM_OBJECT || address >= VM_MAP_END)
        return lumi_vm_unsupported(c);
    if (address < VM_ALLOCATOR) {
        if (address - IN_RPN_CHANNEL < IN_RPN_END - IN_RPN_CHANNEL && address != IN_RPN_CHANNEL + 1)
            return in_byte(env->in, address, cell);
        if (address == IN_TOPOLOGY_DUE)
            return byte_at(cell, &env->in->topology_due);
        return byte_at(cell, &vm->image[address - LUMI_VM_OBJECT]);
    }
    if (address == VM_ALLOCATOR)
        return byte_at(cell, &channels->mode);
    if (address == VM_ALLOCATOR + 1)
        return byte_at(cell, &channels->zone);
    if (address < VM_ALLOCATOR + 4)
        return byte_at(cell, &vm->spare[address - (VM_ALLOCATOR + 2)]);
    if (address < VM_ALLOCATOR + 0x27) {
        i = address - (VM_ALLOCATOR + 4);
        if (i == 0)
            return byte_at(cell, &channels->lo);
        if (i == 1)
            return byte_at(cell, &channels->hi);
        if (i == 2)
            return byte_at(cell, &channels->last);
        if (i < 19)
            return byte_at(cell, &channels->count[i - 3]);
        return byte_at(cell, &channels->released[i - 19]);
    }
    if (address < VM_FILTER)
        return byte_at(cell, &vm->spare[2]);
    if (address < VM_SEED)
        return filter_byte(vm, env->out, address - VM_FILTER, cell);
    if (address < VM_SYNC_INDEX)
        return byte_at(cell, &vm->seed[address - VM_SEED]);
    if (address < VM_SYNC_DUE)
        return field(cell, &config->sync_index, 4, address - VM_SYNC_INDEX);
    if (address < VM_SYNC)
        return field(cell, &config->sync_due, 4, address - VM_SYNC_DUE);
    if (address == VM_SYNC)
        return byte_at(cell, &config->sync);
    if (address < VM_BENDS)
        return byte_at(cell, &vm->spare[5 + address - (VM_SYNC + 1)]);
    if (address < VM_GLIDE)
        return bend_byte(&env->out->bend[(address - VM_BENDS) >> 3], (address - VM_BENDS) & 7, cell);
    if (address == VM_GLIDE)
        return byte_at(cell, &vm->glide_divider);
    if (address < VM_ROUTER)
        return byte_at(cell, &vm->spare[8 + address - (VM_GLIDE + 1)]);
    if (address < ROUTER_END)
        return fixed_byte(cell, &router_fields[address - VM_ROUTER]);
    if (address < VM_SLIDE)
        return slot_byte(&env->chord->slot[(address - VM_SLOTS) / 6], (address - VM_SLOTS) % 6, cell);
    if (address < SLIDE_END)
        return byte_at(cell, &env->chord->slide[address - VM_SLIDE]);
    if (address < VM_API)
        return lumi_vm_unsupported(c);
    if (address == VM_API)
        return byte_at(cell, &vm->api);
    if (address < VM_SENDER)
        return byte_at(cell, &vm->spare[11 + address - (VM_API + 1)]);
    return lumi_vm_unsupported(c); /* the config sender */
}

static uint8_t cell_get(const cell *cell)
{
    if (cell->size == 1)
        return *(const uint8_t *)cell->at;
    if (cell->size == 2)
        return (uint8_t)(*(const uint16_t *)cell->at >> cell->shift);
    if (cell->real)
        return (uint8_t)(lumi_vfp_bits(*(const float *)cell->at) >> cell->shift);
    return (uint8_t)(*(const uint32_t *)cell->at >> cell->shift);
}

static void cell_set(const cell *cell, uint8_t value)
{
    if (cell->fixed) {
        return; /* lumi_vm_set lets only its own value through */
    } else if (cell->size == 1) {
        *(uint8_t *)cell->at = value;
    } else if (cell->size == 2) {
        uint16_t *at = cell->at;

        *at = (uint16_t)((*at & ~(0xFFu << cell->shift)) | (uint32_t)value << cell->shift);
    } else if (cell->real) {
        float *at = cell->at;

        *at = lumi_vfp_float((lumi_vfp_bits(*at) & ~(0xFFu << cell->shift)) | (uint32_t)value << cell->shift);
    } else {
        uint32_t *at = cell->at;

        *at = (*at & ~(0xFFu << cell->shift)) | (uint32_t)value << cell->shift;
    }
}

/* Whether size bytes from address are all image bytes the VM holds itself. */
static inline __attribute__((always_inline)) int plain(uint32_t address, unsigned int size, uint32_t *offset)
{
    uint32_t o = address - LUMI_VM_OBJECT;

    *offset = o;
    return o <= PLAIN_A_END - size || o - PLAIN_B <= PLAIN_B_END - PLAIN_B - size ||
           o - PLAIN_C <= LUMI_VM_IMAGE - PLAIN_C - size;
}

/* The image offsets of the fields fits() reads: the object's from its table
 * to its heap size, the context's from its object to its global count.
 */
#define FITS_OBJECT OBJ_TABLE
#define FITS_OBJECT_END (OBJ_HEAP_SIZE + 2)
#define FITS_CONTEXT (VM_C - LUMI_VM_OBJECT + CTX_OBJECT)
#define FITS_CONTEXT_END (VM_C - LUMI_VM_OBJECT + CTX_GLOBAL_COUNT + 2)

/* Whether size bytes from image offset o reach a field fits() reads. */
static inline __attribute__((always_inline)) int unfits(uint32_t o, unsigned int size)
{
    return (o + size > FITS_OBJECT && o < FITS_OBJECT_END) || (o + size > FITS_CONTEXT && o < FITS_CONTEXT_END);
}

uint32_t lumi_vm_get(lumi_vm_call *c, uint32_t address, unsigned int size)
{
    uint32_t value = 0, offset;
    unsigned int k;
    cell cell;

    if (c->status != LUMI_KEYS_OK)
        return 0;
    if (plain(address, size, &offset)) {
        const uint8_t *at = c->vm->image + offset;

        if (size == 4) {
            return *(const lumi_vm_any32 *)at;
        }
        for (k = 0; k < size; ++k)
            value |= (uint32_t)at[k] << 8 * k;
        return value;
    }
    for (k = 0; k < size; ++k) {
        if (!locate(c, address + k, &cell))
            return 0;
        value |= (uint32_t)cell_get(&cell) << 8 * k;
    }
    return value;
}

void lumi_vm_set(lumi_vm_call *c, uint32_t address, uint32_t value, unsigned int size)
{
    uint32_t offset;
    unsigned int k;
    cell cells[4];

    if (c->status != LUMI_KEYS_OK)
        return;
    if (plain(address, size, &offset)) {
        uint8_t *at = c->vm->image + offset;

        if (size == 4)
            *(lumi_vm_any32 *)at = value;
        else
            for (k = 0; k < size; ++k)
                at[k] = (uint8_t)(value >> 8 * k);
        if (unfits(offset, size))
            c->vm->sane = 0;
        return;
    }
    for (k = 0; k < size; ++k) {
        if (!locate(c, address + k, &cells[k]))
            return;
        if (cells[k].fixed && cell_get(&cells[k]) != (uint8_t)(value >> 8 * k)) {
            lumi_vm_unsupported(c); /* stock changes what it otherwise keeps */
            return;
        }
    }
    for (k = 0; k < size; ++k)
        cell_set(&cells[k], (uint8_t)(value >> 8 * k));
}

void lumi_vm_result(lumi_vm_call *c, int status)
{
    if (status == LUMI_KEYS_UNSUPPORTED)
        lumi_vm_unsupported(c);
}

/* The reads and writes the checked loop and the slow ops make. An access wholly inside the
 * image's first run (below the object's input fields) is a plain image access, made in
 * place; anything else goes through the map.
 */
typedef uint16_t __attribute__((may_alias, aligned(1))) map16;

static inline uint32_t get8(lumi_vm_call *c, uint32_t address)
{
    uint32_t o = address - LUMI_VM_OBJECT;

    if (c->status == LUMI_KEYS_OK && (o <= PLAIN_A_END - 1 || o - PLAIN_B <= PLAIN_B_END - PLAIN_B - 1))
        return c->vm->image[o];
    return lumi_vm_get(c, address, 1);
}

static inline __attribute__((always_inline)) uint32_t get16(lumi_vm_call *c, uint32_t address)
{
    uint32_t o = address - LUMI_VM_OBJECT;

    if (c->status == LUMI_KEYS_OK && o <= PLAIN_A_END - 2)
        return *(const map16 *)(c->vm->image + o);
    return lumi_vm_get(c, address, 2);
}

static inline uint32_t get32(lumi_vm_call *c, uint32_t address)
{
    uint32_t o = address - LUMI_VM_OBJECT;

    if (c->status == LUMI_KEYS_OK && (o <= PLAIN_A_END - 4 || o - PLAIN_B <= PLAIN_B_END - PLAIN_B - 4))
        return *(const lumi_vm_any32 *)(c->vm->image + o);
    return lumi_vm_get(c, address, 4);
}

/* The addresses leave() and the task read every pass sit in plain run C or are single
 * mapped bytes, so they are read where they live. Checked at compile time. */
_Static_assert(VM_SAVE_BLOCK - LUMI_VM_OBJECT >= PLAIN_C && VM_CHANGED - LUMI_VM_OBJECT >= PLAIN_C &&
               VM_ENABLED - LUMI_VM_OBJECT >= PLAIN_C &&
               VM_CHANGED + 4 - LUMI_VM_OBJECT <= LUMI_VM_IMAGE && VM_ENABLED - LUMI_VM_OBJECT < LUMI_VM_IMAGE,
               "pass addresses in plain run C");
_Static_assert(VM_INIT - LUMI_VM_OBJECT >= PLAIN_C && VM_INIT - LUMI_VM_OBJECT < LUMI_VM_IMAGE &&
               VM_C + CTX_COUNT - LUMI_VM_OBJECT >= PLAIN_B && VM_C + CTX_COUNT - LUMI_VM_OBJECT <= PLAIN_B_END - 1,
               "pass addresses in plain runs B and C");

static inline uint32_t get8_c(lumi_vm_call *c, uint32_t address)
{
    if (c->status != LUMI_KEYS_OK)
        return 0;
    return c->vm->image[address - LUMI_VM_OBJECT];
}

static inline uint32_t get32_c(lumi_vm_call *c, uint32_t address)
{
    if (c->status != LUMI_KEYS_OK)
        return 0;
    return *(const lumi_vm_any32 *)(c->vm->image + (address - LUMI_VM_OBJECT));
}

static inline void set8(lumi_vm_call *c, uint32_t address, uint32_t value)
{
    uint32_t o = address - LUMI_VM_OBJECT;

    if (c->status == LUMI_KEYS_OK && (o <= PLAIN_A_END - 1 || o - PLAIN_B <= PLAIN_B_END - PLAIN_B - 1)) {
        c->vm->image[o] = (uint8_t)value;
        if (unfits(o, 1))
            c->vm->sane = 0;
        return;
    }
    lumi_vm_set(c, address, value, 1);
}

static inline __attribute__((always_inline)) void set16(lumi_vm_call *c, uint32_t address, uint32_t value)
{
    uint32_t o = address - LUMI_VM_OBJECT;

    if (c->status == LUMI_KEYS_OK && o <= PLAIN_A_END - 2) {
        *(map16 *)(c->vm->image + o) = (uint16_t)value;
        if (unfits(o, 2))
            c->vm->sane = 0;
        return;
    }
    lumi_vm_set(c, address, value, 2);
}

static inline __attribute__((always_inline)) void set32(lumi_vm_call *c, uint32_t address, uint32_t value)
{
    uint32_t o = address - LUMI_VM_OBJECT;

    if (c->status == LUMI_KEYS_OK && o <= PLAIN_A_END - 4) {
        *(lumi_vm_any32 *)(c->vm->image + o) = value;
        if (unfits(o, 4))
            c->vm->sane = 0;
        return;
    }
    lumi_vm_set(c, address, value, 4);
}

static uint32_t ctx(lumi_vm_call *c, uint32_t field)
{
    return lumi_vm_ctx(c, field);
}

static void set_ctx(lumi_vm_call *c, uint32_t field, uint32_t value)
{
    lumi_vm_set_ctx(c, field, value);
}

/* Scalar callers still supply USB activity. Other inputs come from the
 * VM's live objects only if the sender actually needs them. This shares the
 * connected application's input contract without taking an early snapshot.
 */
static int32_t vm_route_input(void *context, lumi_midi_out_input input)
{
    lumi_vm_call *c = context;
    uint32_t id;

    switch (input) {
    case LUMI_MIDI_OUT_USB_ACTIVE: return c->env->route->usb_active;
    case LUMI_MIDI_OUT_MASTER: return lumi_topology_master(c->env->topology);
    case LUMI_MIDI_OUT_USB_CHANNELS:
        return lumi_topology_record(c->env->topology, 0)[LUMI_TOPOLOGY_RANGE];
    case LUMI_MIDI_OUT_SLIDE_CC: id = 6; break;
    case LUMI_MIDI_OUT_OCTAVE: id = 4; break;
    case LUMI_MIDI_OUT_TRANSPOSE: id = 5; break;
    case LUMI_MIDI_OUT_TOPOLOGY_OCTAVE: id = 8; break;
    default: return 0;
    }
    return lumi_config_table_value(&c->env->config->table, id);
}

const lumi_midi_out_config *lumi_vm_route(lumi_vm_call *c)
{
    if (c->env->route->inputs != NULL)
        return c->env->route;
    c->route_inputs.context = c;
    c->route_inputs.read = vm_route_input;
    c->route.inputs = &c->route_inputs;
    return &c->route;
}

/* Stock's broadcast reads the topology itself, so the view is taken from it at
 * each change: the block ids run on into the records, as stock's 256 words do;
 * lumi_topology keeps the record count within LUMI_TOPOLOGY_RECORDS.
 */
void lumi_vm_config_env(lumi_vm_call *c, lumi_config_env *env)
{
    env->out = c->env->out;
    env->route = lumi_vm_route(c);
    env->host = c->vm->api;
    env->device = c->env->in->device;
    env->tick = c->env->tick;
    env->topology = NULL; /* the callers pass the topology itself: lumi_config_set_cluster() */
}

void lumi_vm_commit(lumi_vm_call *c)
{
    lumi_midi_in *in = c->env->in;
    unsigned int i;

    if (c->status != LUMI_KEYS_OK || in->state71 == 5)
        return;
    for (i = 0; i < LUMI_VM_PIXELS; ++i)
        in->leds[i / LUMI_MIDI_IN_LEDS][i % LUMI_MIDI_IN_LEDS] = get32(c, VM_DISPLAY + 4 * i);
}

void lumi_vm_power(lumi_vm_call *c, uint32_t on)
{
    uint8_t message[9] = {0xF0, 0x00, 0x21, 0x10, 0x78, 0x3D, 0x34, 0, 0xF7};

    if (c->status != LUMI_KEYS_OK)
        return;
    c->vm->power = (uint8_t)(on ^ 1);
    message[7] = c->vm->power;
    if (c->env->out->nordic != NULL)
        lumi_queue_push_sysex(c->env->out->nordic, message, sizeof message);
}

void lumi_vm_log(lumi_vm_call *c, const char *text)
{
    lumi_packet packet;

    if (c->status != LUMI_KEYS_OK)
        return;
    lumi_packet_begin_timed(&packet, 0, c->env->in->device);
    lumi_packet_bits(&packet, 0x30, 7);
    for (; *text != '\0' && lumi_packet_room(&packet, 14); ++text)
        lumi_packet_bits(&packet, (uint8_t)*text & 0x7F, 7);
    lumi_packet_finish(&packet);
    lumi_vm_result(c, lumi_midi_out_route(c->env->out, lumi_vm_route(c), packet.data,
                                          lumi_packet_length(&packet)));
}

/* The interpreter's stack helpers (stock 0x080282DC to 0x08028850). Each
 * reads and writes the context in stock's order: a stray push can change it.
 */

/* Error and pc = end, with end re-read. */
static void fail(lumi_vm_call *c, uint32_t error)
{
    set8(c, VM_C + CTX_ERROR, error);
    set_ctx(c, CTX_PC, ctx(c, CTX_END));
}

/* Error and pc = end as the loop test loaded it. */
static void stop(lumi_vm_call *c, uint32_t error, uint32_t end)
{
    set8(c, VM_C + CTX_ERROR, error);
    set_ctx(c, CTX_PC, end);
}

/* Stock 0x080282DC. */
static int check(lumi_vm_call *c)
{
    uint32_t top = ctx(c, CTX_TOP);

    if (ctx(c, CTX_SP) > top) {
        fail(c, 4);
        return 0;
    }
    return 1;
}

/* check() where a word is about to be popped: fixed, an empty stack fails too. */
static int check_pop(lumi_vm_call *c)
{
    if (LUMI_FIX_VM_POP && ctx(c, CTX_SP) == ctx(c, CTX_TOP)) {
        fail(c, 4);
        return 0;
    }
    return check(c);
}

/* Stock 0x08028390: sp moves also when it fails. */
static int push(lumi_vm_call *c)
{
    uint32_t sp = ctx(c, CTX_SP) - 4, limit = ctx(c, CTX_LIMIT);

    set_ctx(c, CTX_SP, sp);
    if (sp < limit) {
        fail(c, 3);
        return 0;
    }
    set32(c, sp, ctx(c, CTX_TOS));
    return 1;
}

/* Stock 0x0802832C; 0 when it fails. */
static int pop(lumi_vm_call *c)
{
    uint32_t sp, value;

    if (!check_pop(c))
        return 0;
    sp = ctx(c, CTX_SP);
    value = get32(c, sp);
    set_ctx(c, CTX_SP, sp + 4);
    set_ctx(c, CTX_TOS, value);
    return 1;
}

/* Whether the stack word n words above sp lies within the stack. */
static int in_stack(lumi_vm_call *c, uint32_t n, uint32_t *at)
{
    *at = ctx(c, CTX_SP) + n * 4;
    if (*at < ctx(c, CTX_LIMIT) || *at >= ctx(c, CTX_TOP)) {
        fail(c, 5);
        return 0;
    }
    return 1;
}

/* Stock 0x0802834C. */
static void drop_to_stack(lumi_vm_call *c, uint32_t n)
{
    uint32_t at;

    if (!in_stack(c, n, &at))
        return;
    set32(c, at, ctx(c, CTX_TOS));
    pop(c);
}

/* Stock 0x080283FC. */
static void dup_offset(lumi_vm_call *c, uint32_t n)
{
    uint32_t at;

    if (push(c) && in_stack(c, n, &at))
        set_ctx(c, CTX_TOS, get32(c, at));
}

/* Stock 0x0802843C. */
static uint32_t fetch16(lumi_vm_call *c)
{
    uint32_t pc = ctx(c, CTX_PC), value = (uint32_t)lumi_vm_s16(get16(c, pc));

    set_ctx(c, CTX_PC, pc + 2);
    return value;
}

/* Stock 0x0802844C. */
static void jump(lumi_vm_call *c, uint32_t offset)
{
    offset &= 0xFFFF;
    if (get16(c, VM_C + CTX_SIZE) > offset)
        set_ctx(c, CTX_PC, offset + ctx(c, CTX_BASE));
    else
        fail(c, 5);
}

/* Stock 0x080283C8: after it the stack holds, top down, 0, a, b, d. */
static void push3(lumi_vm_call *c, uint32_t a, uint32_t b, uint32_t d)
{
    push(c);
    set_ctx(c, CTX_TOS, d);
    push(c);
    set_ctx(c, CTX_TOS, b);
    push(c);
    set_ctx(c, CTX_TOS, a);
    push(c);
    set_ctx(c, CTX_TOS, 0);
}

/* Stock 0x08028850. */
static void push_float(lumi_vm_call *c, float value)
{
    push(c);
    set_ctx(c, CTX_TOS, lumi_vfp_bits(value));
}

static uint32_t int_op(uint32_t op, uint32_t x, uint32_t y)
{
    switch (op) {
    case 0x20:
        return x + y;
    case 0x22:
        return x * y;
    case 0x24:
        return x - y;
    case 0x26:
        return lumi_vm_sdiv(x, y);
    case 0x28:
        return x - lumi_vm_sdiv(x, y) * y;
    case 0x29:
        return x | y;
    case 0x2A:
        return x & y;
    case 0x2B:
        return x ^ y;
    case 0x2D:
        return lumi_vm_lsl(x, y);
    case 0x2E:
        return lumi_vm_asr(x, y);
    case 0x2F:
        return (x | y) != 0;
    default:
        return x != 0 && y != 0;
    }
}

static float float_op(uint32_t op, float x, float y)
{
    switch (op) {
    case 0x21:
        return lumi_vfp_add(x, y);
    case 0x23:
        return lumi_vfp_mul(x, y);
    case 0x25:
        return lumi_vfp_sub(x, y);
    default:
        return lumi_vfp_div(x, y);
    }
}

/* Stock 0x08028304: x op tos with x popped; tos is read first. */
static void int_binop(lumi_vm_call *c, uint32_t op)
{
    uint32_t sp, tos, x;

    if (!check_pop(c))
        return;
    sp = ctx(c, CTX_SP);
    tos = ctx(c, CTX_TOS);
    x = get32(c, sp);
    set_ctx(c, CTX_SP, sp + 4);
    set_ctx(c, CTX_TOS, int_op(op, x, tos));
}

/* Stock 0x08029270: as int_binop, but tos is read after sp moves. */
static void float_binop(lumi_vm_call *c, uint32_t op)
{
    uint32_t sp, x;

    if (!check_pop(c))
        return;
    sp = ctx(c, CTX_SP);
    x = get32(c, sp);
    set_ctx(c, CTX_SP, sp + 4);
    set_ctx(c, CTX_TOS,
            lumi_vfp_bits(float_op(op, lumi_vfp_float(x), lumi_vfp_float(ctx(c, CTX_TOS)))));
}

static uint32_t float_test(uint32_t op, float value)
{
    switch (op) {
    case 0x38:
        return value == 0.0f;
    case 0x39:
        return !(value == 0.0f);
    case 0x3A:
        return value > 0.0f;
    case 0x3B:
        return value >= 0.0f;
    case 0x3C:
        return value < 0.0f;
    default:
        return value <= 0.0f;
    }
}

/* Op 0x0A, pushMultiple0. */
static void push_zeros(lumi_vm_call *c, uint32_t pc, uint32_t end)
{
    uint32_t count, sp, at, k;
    int32_t s;

    set_ctx(c, CTX_PC, pc + 2);
    s = lumi_vm_s8(get8(c, pc + 1));
    count = get8(c, pc + 1);
    /* Fixed (F23): the room is tested for the count as it is written, unsigned. */
    if (ctx(c, CTX_SP) - (LUMI_FIX_F23 ? count : (uint32_t)s) * 4 <= ctx(c, CTX_LIMIT)) {
        stop(c, 3, end);
        return;
    }
    push(c);
    sp = ctx(c, CTX_SP);
    for (k = 1, at = sp; k < count; ++k) {
        at -= 4;
        set32(c, at, 0);
    }
    /* Stock moves sp when its frame word, the enabled byte, is nonzero: always
     * once the task reaches the interpreter. */
    if (count >= 2)
        set_ctx(c, CTX_SP, sp - (count - 1) * 4);
    set_ctx(c, CTX_TOS, 0);
}

/* The table record's return type and argument count, from the signature. */
static const char *signature(unsigned int index)
{
    const char *name = lumi_vm_native_name(index);

    while (*name != '/')
        ++name;
    return name + 1;
}

static uint32_t argument_count(unsigned int index)
{
    const char *s = signature(index);
    uint32_t n = 0;

    while (s[n + 1] != '\0')
        ++n;
    return n;
}

/* After native index returned result: the arguments dropped, and the result
 * too for a void one.
 */
static void native_end(lumi_vm_call *c, unsigned int index, uint32_t result)
{
    set_ctx(c, CTX_TOS, result);
    set_ctx(c, CTX_SP, ctx(c, CTX_SP) + c->vm->arguments[index] * 4u);
    if (check(c) && c->vm->returns[index] == 'v')
        pop(c);
}

/* Op 0x07: the first record of stock's table with the id. */
static void call_native(lumi_vm_call *c, uint32_t id)
{
    uint32_t object = ctx(c, CTX_OBJECT), count = get32(c, object + OBJ_NATIVES);
    uint32_t table = get32(c, object + OBJ_TABLE), sp, context, result, i;

    if (count - 1 >= 0x7FFFFFFFu) { /* no record */
        fail(c, 7);
        return;
    }
    if (table != VM_TABLE) {
        lumi_vm_unsupported(c); /* records outside stock's table */
        return;
    }
    {
        const int16_t *ids = c->vm->id;
        uint32_t limit = count < LUMI_VM_NATIVES ? count : LUMI_VM_NATIVES;

        for (i = 0; i < limit && (uint32_t)(int32_t)ids[i] != id; ++i)
            ;
        if (i == limit) {
            if (count > LUMI_VM_NATIVES)
                lumi_vm_unsupported(c); /* records outside stock's table */
            else
                fail(c, 7);
            return;
        }
    }
    if (!push(c))
        return;
    object = ctx(c, CTX_OBJECT);
    sp = ctx(c, CTX_SP);
    context = get32(c, object + OBJ_CONTEXT);
    if (c->status != LUMI_KEYS_OK)
        return;
    /* Fixed: the arguments are words of the stack, or the native is not called. */
    if (LUMI_FIX_VM_POP && sp + c->vm->arguments[i] * 4u > ctx(c, CTX_TOP)) {
        fail(c, 4);
        return;
    }
    result = lumi_vm_native_checked(c, i, context, sp);
    native_end(c, i, result);
}

/* Op 0x40, getHeapBits: n bits from bit tos of the heap. */
static void heap_bits(lumi_vm_call *c)
{
    uint32_t object, sp, s, n, p, k, v, r, m, j, q, t;

    if (!check_pop(c))
        return;
    object = ctx(c, CTX_OBJECT);
    sp = ctx(c, CTX_SP);
    s = ctx(c, CTX_TOS);
    n = get32(c, sp);
    t = get16(c, object + OBJ_HEAP_SIZE);
    set_ctx(c, CTX_SP, sp + 4);
    /* Fixed (F33): a sum that wraps is past the heap too. */
    if (s + n > t << 3 || (LUMI_FIX_F33 && s + n < s)) {
        set_ctx(c, CTX_TOS, 0);
        return;
    }
    p = get32(c, object + OBJ_HEAP) + (s >> 3);
    k = s & 7;
    if (k != 0) {
        r = 8 - k;
        v = get8(c, p) >> k;
        if (n <= r) {
            set_ctx(c, CTX_TOS, v & ~lumi_vm_lsl(0xFFFFFFFFu, n));
            return;
        }
        m = n + k - 8;
        p += 1;
    } else {
        v = r = 0;
        m = n;
    }
    for (q = p, j = m; j > 7 && c->status == LUMI_KEYS_OK; j -= 8)
        v |= lumi_vm_lsl(get8(c, q++), m + r - j);
    t = m & 7;
    if (t != 0)
        v |= lumi_vm_lsl(get8(c, p + (m >> 3)) & ~lumi_vm_lsl(0xFFFFFFFFu, t), r + (m & ~7u));
    set_ctx(c, CTX_TOS, v);
}

/* Op 0x41, setHeapByte: the word below tos, at heap + tos below the heap end. */
static void set_heap_byte(lumi_vm_call *c)
{
    uint32_t object, sp, at, heap;

    if (check_pop(c)) {
        object = ctx(c, CTX_OBJECT);
        sp = ctx(c, CTX_SP);
        at = ctx(c, CTX_TOS);
        set_ctx(c, CTX_SP, sp + 4);
        heap = get32(c, object + OBJ_HEAP);
        /* Fixed (F24): not below the heap either, where a wrapped sum lands. */
        if (heap + at < get32(c, object + OBJ_HEAP_END) && !(LUMI_FIX_F24 && heap + at < heap))
            set8(c, heap + at, get32(c, sp));
    }
    pop(c);
}

/* Op 0x42, setHeapInt: four byte stores, each on its own. */
static void set_heap_int(lumi_vm_call *c)
{
    uint32_t object, sp, at, heap, value;
    unsigned int k;

    if (check_pop(c)) {
        object = ctx(c, CTX_OBJECT);
        sp = ctx(c, CTX_SP);
        at = ctx(c, CTX_TOS);
        set_ctx(c, CTX_SP, sp + 4);
        /* Fixed (F24): indices -3 to -1, whose sum wraps, are outside. */
        if (at + 3 < get16(c, object + OBJ_HEAP_SIZE) && !(LUMI_FIX_F24 && at + 3 < at)) {
            heap = get32(c, object + OBJ_HEAP);
            value = get32(c, sp);
            for (k = 0; k < 4; ++k)
                set8(c, heap + at + k, value >> 8 * k);
        }
    }
    pop(c);
}

/* One op of stock's interpreter (jump table 0x0802D958). pc: the op's
 * address; end: the end as the loop test loaded it.
 */
static void execute(lumi_vm_call *c, uint32_t op, uint32_t pc, uint32_t end)
{
    uint32_t a, b, sp, object;

    switch (op) {
    case 0x00: /* halt */
        stop(c, 0, end);
        break;
    case 0x01: /* jump */
        jump(c, fetch16(c));
        break;
    case 0x02: /* jumpIfTrue */
    case 0x03: /* jumpIfFalse */
        a = fetch16(c);
        b = ctx(c, CTX_TOS);
        /* Fixed (F32): no jump after a failed pop, which has stopped the program. */
        if (!pop(c) && LUMI_FIX_F32)
            break;
        if ((b != 0) == (op == 0x02))
            jump(c, a);
        break;
    case 0x04: /* call */
        a = fetch16(c);
        if (push(c)) {
            b = ctx(c, CTX_PC);
            set_ctx(c, CTX_TOS, b - ctx(c, CTX_BASE));
            jump(c, a);
        }
        break;
    case 0x05: /* retVoid */
        a = ctx(c, CTX_TOS);
        set_ctx(c, CTX_PC, pc + 2);
        if (a == 0) {
            stop(c, 0, end);
            break;
        }
        b = get8(c, pc + 1);
        /* Fixed (F25): the return address's word lies below the top, or sp stays. */
        if (LUMI_FIX_F25 && ctx(c, CTX_SP) + b * 4 >= ctx(c, CTX_TOP)) {
            fail(c, 4);
            break;
        }
        set_ctx(c, CTX_SP, ctx(c, CTX_SP) + b * 4);
        if (!check(c))
            break;
        sp = ctx(c, CTX_SP);
        b = get32(c, sp);
        set_ctx(c, CTX_SP, sp + 4);
        set_ctx(c, CTX_TOS, b);
        jump(c, a);
        break;
    case 0x06: /* retValue: tos is kept */
        set_ctx(c, CTX_PC, pc + 2);
        sp = ctx(c, CTX_SP);
        b = get8(c, pc + 1);
        /* Fixed (F25): the return address is a word of the stack, and sp stays
         * where dropping the frame would take it past the top. */
        if (LUMI_FIX_F25 && sp >= ctx(c, CTX_TOP)) {
            fail(c, 4);
            break;
        }
        a = get16(c, sp);
        set_ctx(c, CTX_SP, sp + 4);
        if (a == 0) {
            stop(c, 0, end);
            break;
        }
        if (LUMI_FIX_F25 && sp + 4 + b * 4 > ctx(c, CTX_TOP)) {
            fail(c, 4);
            break;
        }
        set_ctx(c, CTX_SP, sp + 4 + b * 4);
        if (check(c))
            jump(c, a);
        break;
    case 0x07: /* callNative */
        call_native(c, fetch16(c));
        break;
    case 0x08: /* drop */
        pop(c);
        break;
    case 0x09: /* dropMultiple */
        set_ctx(c, CTX_PC, pc + 2);
        a = (uint32_t)lumi_vm_s8(get8(c, pc + 1));
        sp = ctx(c, CTX_SP);
        /* Fixed: sp stays where the drop would take it past the last word. */
        if (LUMI_FIX_VM_POP && (a & 0x80000000u ? sp - a * 4 > ctx(c, CTX_TOP) : sp + (a - 1) * 4 >= ctx(c, CTX_TOP))) {
            fail(c, 4);
        } else if (a & 0x80000000u) {
            set_ctx(c, CTX_SP, sp - a * 4);
            check(c);
        } else {
            set_ctx(c, CTX_SP, sp + (a - 1) * 4);
            pop(c);
        }
        break;
    case 0x0A:
        push_zeros(c, pc, end);
        break;
    case 0x0B: /* push0 */
    case 0x0C: /* push1 */
        push(c);
        set_ctx(c, CTX_TOS, op - 0x0B);
        break;
    case 0x0D: /* push8 */
        set_ctx(c, CTX_PC, pc + 2);
        a = (uint32_t)lumi_vm_s8(get8(c, pc + 1));
        push(c);
        set_ctx(c, CTX_TOS, a);
        break;
    case 0x0E: /* push16 */
        a = fetch16(c);
        push(c);
        set_ctx(c, CTX_TOS, a);
        break;
    case 0x0F: /* push32 */
        a = get32(c, pc + 1);
        set_ctx(c, CTX_PC, pc + 5);
        push(c);
        set_ctx(c, CTX_TOS, a);
        break;
    case 0x10: /* dup */
        push(c);
        break;
    case 0x11: /* dupOffset_01 .. _07 */
    case 0x12:
    case 0x13:
    case 0x14:
    case 0x15:
    case 0x16:
    case 0x17:
        dup_offset(c, op - 0x10);
        break;
    case 0x18: /* dupOffset */
        set_ctx(c, CTX_PC, pc + 2);
        dup_offset(c, get8(c, pc + 1));
        break;
    case 0x19: /* dupOffset16 */
        dup_offset(c, fetch16(c));
        break;
    case 0x1A: /* dropToStack */
        set_ctx(c, CTX_PC, pc + 2);
        drop_to_stack(c, get8(c, pc + 1));
        break;
    case 0x1B: /* dropToStack16 */
        drop_to_stack(c, fetch16(c));
        break;
    case 0x1C: /* dupFromGlobal */
        a = fetch16(c) & 0xFFFF;
        if (!push(c))
            break;
        if (get16(c, VM_C + CTX_GLOBAL_COUNT) > a)
            set_ctx(c, CTX_TOS, get32(c, ctx(c, CTX_GLOBALS) + a * 4));
        else
            fail(c, 5);
        break;
    case 0x1D: /* dropToGlobal */
        a = fetch16(c) & 0xFFFF;
        if (get16(c, VM_C + CTX_GLOBAL_COUNT) > a) {
            b = ctx(c, CTX_GLOBALS) + a * 4;
            set32(c, b, ctx(c, CTX_TOS));
            pop(c);
        } else {
            fail(c, 5);
        }
        break;
    case 0x1E: /* int32ToFloat */
        set_ctx(c, CTX_TOS, lumi_vfp_bits((float)lumi_vm_signed(ctx(c, CTX_TOS))));
        break;
    case 0x1F: /* floatToInt32 */
        set_ctx(c, CTX_TOS, (uint32_t)lumi_vfp_i32(lumi_vfp_float(ctx(c, CTX_TOS))));
        break;
    case 0x21: /* add, mul, sub: float */
    case 0x23:
    case 0x25:
        float_binop(c, op);
        break;
    case 0x26: /* div_int32 */
    case 0x28: /* mod_int32 */
        if (ctx(c, CTX_TOS) == 0)
            stop(c, 6, end);
        else
            int_binop(c, op);
        break;
    case 0x27: /* div_float: only +0.0 is caught */
        if (ctx(c, CTX_TOS) == 0)
            stop(c, 6, end);
        else
            float_binop(c, op);
        break;
    case 0x2C: /* bitwiseNot */
        set_ctx(c, CTX_TOS, ~ctx(c, CTX_TOS));
        break;
    case 0x31: /* logicalNot */
    case 0x32: /* testZE_int32 */
        set_ctx(c, CTX_TOS, ctx(c, CTX_TOS) == 0);
        break;
    case 0x33: /* testNZ_int32 */
        set_ctx(c, CTX_TOS, ctx(c, CTX_TOS) != 0);
        break;
    case 0x34: /* testGT_int32 */
        set_ctx(c, CTX_TOS, lumi_vm_signed(ctx(c, CTX_TOS)) > 0);
        break;
    case 0x35: /* testGE_int32 */
        set_ctx(c, CTX_TOS, lumi_vm_signed(ctx(c, CTX_TOS)) >= 0);
        break;
    case 0x36: /* testLT_int32 */
        set_ctx(c, CTX_TOS, lumi_vm_signed(ctx(c, CTX_TOS)) < 0);
        break;
    case 0x37: /* testLE_int32 */
        set_ctx(c, CTX_TOS, lumi_vm_signed(ctx(c, CTX_TOS)) <= 0);
        break;
    case 0x38: /* float tests: of a NaN only NZ holds */
    case 0x39:
    case 0x3A:
    case 0x3B:
    case 0x3C:
    case 0x3D:
        set_ctx(c, CTX_TOS, float_test(op, lumi_vfp_float(ctx(c, CTX_TOS))));
        break;
    case 0x3E: /* getHeapByte: any byte below the heap end */
        object = ctx(c, CTX_OBJECT);
        a = ctx(c, CTX_TOS);
        b = get32(c, object + OBJ_HEAP) + a;
        /* Fixed (F24): 0 below the heap too, where a wrapped sum lands. */
        if (LUMI_FIX_F24 && b < b - a)
            set_ctx(c, CTX_TOS, 0);
        else
            set_ctx(c, CTX_TOS, b >= get32(c, object + OBJ_HEAP_END) ? 0 : get8(c, b));
        break;
    case 0x3F: /* getHeapInt */
        object = ctx(c, CTX_OBJECT);
        a = ctx(c, CTX_TOS);
        /* Fixed (F24): indices -3 to -1, whose sum wraps, are outside. */
        if (a + 3 >= get16(c, object + OBJ_HEAP_SIZE) || (LUMI_FIX_F24 && a + 3 < a))
            set_ctx(c, CTX_TOS, 0);
        else
            set_ctx(c, CTX_TOS, get32(c, get32(c, object + OBJ_HEAP) + a));
        break;
    case 0x40:
        heap_bits(c);
        break;
    case 0x41:
        set_heap_byte(c);
        break;
    case 0x42:
        set_heap_int(c);
        break;
    default: /* the int binops: x op tos */
        int_binop(c, op);
        break;
    }
}

/* TIM4's count: on the device the register itself, as stock reads it. */
static uint32_t timer(lumi_vm_call *c)
{
#ifdef LUMI_DEVICE
    (void)c;
    return *(const volatile uint32_t *)(uintptr_t)LUMI_SERVICE_TIM4_CNT;
#else
    return c->env->hooks->timer(c->env->hooks->context);
#endif
}

/* Stock 0x0802DA18: back to the task's top within 1000 ms of the setup;
 * else the program stops and the task leaves.
 */
static int in_time(lumi_vm_call *c)
{
    if (c->env->tick - ctx(c, CTX_MS) <= 1000)
        return TOP;
    set_ctx(c, CTX_PC, 0);
    lumi_vm_commit(c);
    return EXIT;
}

/* The fast loop's direct accesses: words and halfwords at any alignment, as
 * the Cortex-M4's LDR, LDRH and STR take them, and the context's own fields.
 */
typedef uint32_t __attribute__((may_alias, aligned(1))) any32;
typedef uint16_t __attribute__((may_alias, aligned(1))) any16;
typedef uint32_t __attribute__((may_alias)) word32;
typedef uint16_t __attribute__((may_alias)) word16;

/* The image offsets the fast loop reaches directly: it reads below READ_END
 * (run A) and writes below WRITE_END, short of the fields fits() reads. An
 * end at most FETCH_END keeps the bytes of an op below the end inside run A.
 */
#define READ_END PLAIN_A_END
#define WRITE_END FITS_OBJECT
#define FETCH_END (READ_END - 4)

/* A native's arguments from a pushed sp are direct reads: 9 words at most
 * (initControl).
 */
_Static_assert(WRITE_END - 4 + 9 * 4 <= READ_END, "a native's arguments reach past the direct reads");

/* Whether the run can go on in the fast loop: stock's object and native
 * table (a count of records from stock's 105 up: those past the table are an unsupported
 * call, where a native is not found), the end and the base at most FETCH_END into the object, pc in it
 * while below the end, and the globals and the heap (its end, and its start
 * and size) below WRITE_END, where lumi_vm_setup() puts them. The stack, which
 * a program can move anywhere, is checked where it is used; a heap address
 * that wraps around is checked where it is formed.
 */
static int fits(const lumi_vm_call *c)
{
    const uint8_t *image = c->vm->image, *cx = image + (VM_C - LUMI_VM_OBJECT);
    uint32_t pc = *(const word32 *)(cx + CTX_PC), end = *(const word32 *)(cx + CTX_END);
    uint32_t globals = *(const word32 *)(cx + CTX_GLOBALS) - LUMI_VM_OBJECT;
    uint32_t heap = *(const word32 *)(image + OBJ_HEAP) - LUMI_VM_OBJECT;

    return c->status == LUMI_KEYS_OK && *(const word32 *)(cx + CTX_OBJECT) == LUMI_VM_OBJECT &&
           *(const word32 *)(image + OBJ_TABLE) == VM_TABLE &&
           *(const word32 *)(image + OBJ_NATIVES) - LUMI_VM_NATIVES <= 0x7FFFFFFFu - LUMI_VM_NATIVES &&
           end - LUMI_VM_OBJECT <= FETCH_END &&
           *(const word32 *)(cx + CTX_BASE) - LUMI_VM_OBJECT <= FETCH_END &&
           (pc >= end || pc >= LUMI_VM_OBJECT) && globals <= WRITE_END &&
           *(const word16 *)(cx + CTX_GLOBAL_COUNT) * 4u <= WRITE_END - globals && heap <= WRITE_END &&
           *(const word32 *)(image + OBJ_HEAP_END) - LUMI_VM_OBJECT <= WRITE_END &&
           *(const word16 *)(image + OBJ_HEAP_SIZE) <= WRITE_END - heap;
}

/* run()'s accesses: the context's fields, the object's, and stock's memory
 * by address, unchecked.
 */
#define CX(f) (*(word32 *)(cx + (f)))
#define CX16(f) (*(word16 *)(cx + (f)))
#define OB(f) (*(word32 *)(image + (f)))
#define OB16(f) (*(word16 *)(image + (f)))
#define AT8(a) (*(uint8_t *)(bias + (uintptr_t)(uint32_t)(a)))
#define AT16(a) (*(any16 *)(bias + (uintptr_t)(uint32_t)(a)))
#define AT32(a) (*(any32 *)(bias + (uintptr_t)(uint32_t)(a)))
#define S8(a) ((uint32_t)lumi_vm_s8(AT8(a)))
#define S16(a) ((uint32_t)lumi_vm_s16(AT16(a)))

/* Whether size bytes from address a are direct reads or writes. */
/* The plain image's second run, where a stack the program moved there is still image bytes
 * the VM holds itself, as in the first: read in place, and written in place when no field
 * fits() reads is among the bytes (a write there clears vm->sane). */
#define IN_B(a, size) ((uint32_t)(a) - LUMI_VM_OBJECT - PLAIN_B <= PLAIN_B_END - PLAIN_B - (size))
#define B_CLEAR(a, size) \
    (!((uint32_t)(a) - LUMI_VM_OBJECT + (size) > FITS_CONTEXT && (uint32_t)(a) - LUMI_VM_OBJECT < FITS_CONTEXT_END))
#define READS(a, size) ((uint32_t)(a) - LUMI_VM_OBJECT <= READ_END - (size) || IN_B(a, size))
#define WRITES(a, size) ((uint32_t)(a) - LUMI_VM_OBJECT <= WRITE_END - (size))
#define B_WRITES(a, size) (IN_B(a, size) && B_CLEAR(a, size))

/* Whether pop() and push() from sp reach only direct words. */
#define POPS(sp) ((sp) > CX(CTX_TOP) || READS(sp, 4))
#define PUSHES(sp) ((sp) - 4 < CX(CTX_LIMIT) || WRITES((sp) - 4, 4) || B_WRITES((sp) - 4, 4))

/* check_pop()'s test: no word to pop at sp. */
#define EMPTY(sp) (LUMI_FIX_VM_POP ? (sp) >= CX(CTX_TOP) : (sp) > CX(CTX_TOP))

/* stop(), and fail() too: nothing in the fast loop moves the end. */
#define STOP(error) (cx[CTX_ERROR] = (error), CX(CTX_PC) = end)

/* The fast loop's ops take stock's cycles on each path through pads
 * (lumi_pace.h): id names an op's pads, PACE(id) one, and each macro's arms
 * have pads of their own named from the id it is given.
 */
#define PACE LUMI_PACE

/* pop(), when POPS. */
#define POP(id)                     \
    do {                            \
        uint32_t s_ = CX(CTX_SP);   \
        if (EMPTY(s_)) {            \
            STOP(4);                \
            PACE(id##_pop4);        \
        } else {                    \
            CX(CTX_TOS) = AT32(s_); \
            CX(CTX_SP) = s_ + 4;    \
            PACE(id##_pop);         \
        }                           \
    } while (0)

/* push(), when PUSHES; ok is its result. */
#define PUSH(id)                       \
    do {                               \
        uint32_t s_ = CX(CTX_SP) - 4;  \
        CX(CTX_SP) = s_;               \
        ok = s_ >= CX(CTX_LIMIT);      \
        if (ok) {                      \
            AT32(s_) = CX(CTX_TOS);    \
            PACE(id##_push);           \
        } else {                       \
            STOP(3);                   \
            PACE(id##_push3);          \
        }                              \
    } while (0)

/* jump(). */
#define JUMP(offset, id)                    \
    do {                                    \
        uint32_t o_ = (offset) & 0xFFFF;    \
        if (CX16(CTX_SIZE) > o_) {          \
            CX(CTX_PC) = o_ + CX(CTX_BASE); \
            PACE(id##_jump);                \
        } else {                            \
            STOP(5);                        \
            PACE(id##_jump5);               \
        }                                   \
    } while (0)

/* int_binop() and float_binop(): result of x, popped, and y, the tos; the
 * slow loop when x is not direct.
 */
#define BINOP(result, id)          \
    do {                           \
        sp = CX(CTX_SP);           \
        if (EMPTY(sp)) {           \
            STOP(4);               \
            PACE(id##_pop4);       \
            break;                 \
        }                          \
        if (!READS(sp, 4))         \
            goto slow;             \
        x = AT32(sp);              \
        y = CX(CTX_TOS);           \
        CX(CTX_SP) = sp + 4;       \
        CX(CTX_TOS) = (result);    \
        PACE(id);                  \
    } while (0)

#define FLOATS(f) lumi_vfp_bits(f(lumi_vfp_float(x), lumi_vfp_float(y)))

/* dup_offset(n) after the push: reaches a direct word, or fails. */
#define DUPS(sp, n) \
    (PUSHES(sp) && ((sp) - 4 < CX(CTX_LIMIT) || !in_range(cx, (sp) - 4 + (n) * 4u) || READS((sp) - 4 + (n) * 4u, 4)))

#define DUP(n, id)                                \
    do {                                          \
        PUSH(id);                                 \
        if (ok) {                                 \
            uint32_t at_ = CX(CTX_SP) + (n) * 4u; \
            if (in_range(cx, at_)) {              \
                CX(CTX_TOS) = AT32(at_);          \
                PACE(id##_dup);                   \
            } else {                              \
                STOP(5);                          \
                PACE(id##_dup5);                  \
            }                                     \
        }                                         \
    } while (0)

/* drop_to_stack(n) reaches direct words, or fails. */
#define DROPS(sp, n) (!in_range(cx, (sp) + (n) * 4u) || (WRITES((sp) + (n) * 4u, 4) && POPS(sp)))

#define DROP(n, id)                           \
    do {                                      \
        uint32_t at_ = CX(CTX_SP) + (n) * 4u; \
        if (in_range(cx, at_)) {              \
            AT32(at_) = CX(CTX_TOS);          \
            POP(id);                          \
        } else {                              \
            STOP(5);                          \
            PACE(id##_drop5);                 \
        }                                     \
    } while (0)

/* in_stack()'s test. */
static inline int in_range(const uint8_t *cx, uint32_t at)
{
    return at >= *(const word32 *)(cx + CTX_LIMIT) && at < *(const word32 *)(cx + CTX_TOP);
}

/* A run (stock 0x0802D78A): error 2, then ops while pc < end, with the timer
 * read every 64 ops; then the error's log and the 1000 ms check.
 *
 * The fast loop does what execute() does, with the image reached directly
 * while fits() holds; an op that would reach anything else runs in
 * execute() instead (slow), before it has changed anything. A write by
 * lumi_vm_set() to a field fits() reads clears vm->sane; the run goes on
 * in the checked loop when fits() then fails.
 */
__attribute__((noinline)) static int run(lumi_vm_call *c)
{
    lumi_vm *vm = c->vm;
    uint8_t *const image = vm->image, *const cx = image + (VM_C - LUMI_VM_OBJECT);
    const uintptr_t bias = (uintptr_t)image - LUMI_VM_OBJECT;
    uint32_t pc, end, op, n = 0, a, b, sp, x, y, error;
    unsigned int i;
    int ok;

    LUMI_MARK(vm_run);
    vm->sane = (uint8_t)fits(c);
    if (!vm->sane) {
        set8(c, VM_C + CTX_ERROR, 2);
        goto checked;
    }
    cx[CTX_ERROR] = 2;
    for (;;) {
        pc = CX(CTX_PC);
        end = CX(CTX_END);
        if (pc >= end)
            goto done;
        n = (n + 1) & 0xFFFF;
        if ((n & 63) == 0 && timer(c) > 0x1E)
            return in_time(c);
        LUMI_MARK(vm_op);
        CX(CTX_PC) = pc + 1;
        op = AT8(pc);
        switch (op) {
        case 0x00: /* halt */
            STOP(0);
            PACE(o00);
            break;
        case 0x01: /* jump */
            CX(CTX_PC) = pc + 3;
            JUMP(S16(pc + 1), o01);
            break;
        case 0x02: /* jumpIfTrue; fixed (F32), a pop that fails is execute()'s */
            if (!POPS(CX(CTX_SP)) || (LUMI_FIX_F32 && EMPTY(CX(CTX_SP))))
                goto slow;
            a = S16(pc + 1);
            CX(CTX_PC) = pc + 3;
            b = CX(CTX_TOS);
            POP(o02);
            if (b != 0)
                JUMP(a, o02);
            else
                PACE(o02_on);
            break;
        case 0x03: /* jumpIfFalse */
            if (!POPS(CX(CTX_SP)) || (LUMI_FIX_F32 && EMPTY(CX(CTX_SP))))
                goto slow;
            a = S16(pc + 1);
            CX(CTX_PC) = pc + 3;
            b = CX(CTX_TOS);
            POP(o03);
            if (b == 0)
                JUMP(a, o03);
            else
                PACE(o03_on);
            break;
        case 0x04: /* call */
            /* A stack in the second run has the native's nine argument words there too. */
            sp = CX(CTX_SP);
            if (!(sp - 4 < CX(CTX_LIMIT) || WRITES(sp - 4, 4)) && !B_WRITES(sp - 4, 40))
                goto slow;
            a = S16(pc + 1);
            CX(CTX_PC) = pc + 3;
            PUSH(o04);
            if (ok) {
                CX(CTX_TOS) = pc + 3 - CX(CTX_BASE);
                JUMP(a, o04);
            }
            break;
        case 0x05: /* retVoid */
            a = CX(CTX_TOS);
            sp = CX(CTX_SP) + AT8(pc + 1) * 4u;
            if (a != 0 && !POPS(sp))
                goto slow;
            CX(CTX_PC) = pc + 2;
            if (a == 0) {
                STOP(0);
                PACE(o05_halt);
                break;
            }
            if (LUMI_FIX_F25 && sp >= CX(CTX_TOP)) { /* fixed: sp stays */
                STOP(4);
                break;
            }
            CX(CTX_SP) = sp;
            if (sp > CX(CTX_TOP)) {
                STOP(4);
                PACE(o05_pop4);
                break;
            }
            CX(CTX_TOS) = AT32(sp);
            CX(CTX_SP) = sp + 4;
            JUMP(a, o05);
            break;
        case 0x06: /* retValue: tos is kept */
            sp = CX(CTX_SP);
            if (!READS(sp, 2))
                goto slow;
            CX(CTX_PC) = pc + 2;
            a = AT16(sp);
            CX(CTX_SP) = sp + 4;
            if (a == 0) {
                if (LUMI_FIX_F25 && sp >= CX(CTX_TOP))
                    goto unwound;
                STOP(0);
                PACE(o06_halt);
                break;
            }
            x = sp;
            sp += 4 + AT8(pc + 1) * 4u;
            CX(CTX_SP) = sp;
            if (sp > CX(CTX_TOP)) {
                if (LUMI_FIX_F25) { /* fixed: the op again in execute(), which keeps sp in the stack */
                    sp = x;
                unwound:
                    CX(CTX_SP) = sp;
                    CX(CTX_PC) = pc + 1;
                    goto slow;
                }
                STOP(4);
                PACE(o06_pop4);
            } else {
                JUMP(a, o06);
            }
            break;
        case 0x07: /* callNative */
            if (!PUSHES(CX(CTX_SP)))
                goto slow;
            a = S16(pc + 1);
            CX(CTX_PC) = pc + 3;
#pragma clang loop unroll_count(4)
            for (i = 0; i < LUMI_VM_NATIVES && (uint32_t)(int32_t)vm->id[i] != a; ++i)
                PACE(o07_seek); /* each record passed takes stock's cycles */
            if (i == LUMI_VM_NATIVES) {
                if (OB(OBJ_NATIVES) != LUMI_VM_NATIVES) { /* records beyond stock's table */
                    lumi_vm_unsupported(c);
                    return EXIT;
                }
                STOP(7);
                PACE(o07_none);
                break;
            }
            PUSH(o07);
            if (!ok)
                break;
            /* The push leaves sp at most WRITE_END - 4 into the image: the
             * arguments are direct reads.
             */
            if (LUMI_FIX_VM_POP && CX(CTX_SP) + vm->arguments[i] * 4u > CX(CTX_TOP)) { /* fixed: no call */
                STOP(4);
                break;
            }
            b = lumi_vm_natives[i].call(c, OB(OBJ_CONTEXT), CX(CTX_SP), (const uint8_t *)(bias + CX(CTX_SP)));
            if (!vm->sane) {
                if (c->status != LUMI_KEYS_OK)
                    return EXIT;
                native_end(c, i, b);
                if (c->status != LUMI_KEYS_OK)
                    return EXIT;
                if (!(vm->sane = (uint8_t)fits(c)))
                    goto checked;
                break;
            }
            CX(CTX_TOS) = b;
            sp = CX(CTX_SP) + vm->arguments[i] * 4u;
            CX(CTX_SP) = sp;
            if (sp > CX(CTX_TOP)) {
                STOP(4);
                PACE(o07_pop4);
            } else if (vm->returns[i] == 'v') {
                if (LUMI_FIX_VM_POP && sp == CX(CTX_TOP)) { /* fixed: no word to pop */
                    STOP(4);
                } else if (READS(sp, 4)) {
                    CX(CTX_TOS) = AT32(sp);
                    CX(CTX_SP) = sp + 4;
                    PACE(o07_void);
                } else {
                    pop(c);
                    if (c->status != LUMI_KEYS_OK)
                        return EXIT;
                    if (!vm->sane && !(vm->sane = (uint8_t)fits(c)))
                        goto checked;
                }
            } else {
                PACE(o07_value);
            }
            break;
        case 0x08: /* drop */
            if (!POPS(CX(CTX_SP)))
                goto slow;
            POP(o08);
            break;
        case 0x09: /* dropMultiple */
            a = S8(pc + 1);
            sp = CX(CTX_SP);
            if (a & 0x80000000u) {
                CX(CTX_PC) = pc + 2;
                sp -= a * 4;
                if (sp > CX(CTX_TOP)) {
                    if (!LUMI_FIX_VM_POP) /* fixed: sp stays */
                        CX(CTX_SP) = sp;
                    STOP(4);
                    PACE(o09_less4);
                } else {
                    CX(CTX_SP) = sp;
                    PACE(o09_less);
                }
                break;
            }
            sp += (a - 1) * 4;
            if (!POPS(sp))
                goto slow;
            CX(CTX_PC) = pc + 2;
            if (LUMI_FIX_VM_POP && EMPTY(sp)) { /* fixed: sp stays */
                STOP(4);
                break;
            }
            CX(CTX_SP) = sp;
            POP(o09);
            break;
        case 0x0A: /* pushMultiple0: the frame word as in push_zeros() */
            a = AT8(pc + 1);
            sp = CX(CTX_SP);
            if (sp - (LUMI_FIX_F23 ? a : (uint32_t)lumi_vm_s8(a)) * 4 <= CX(CTX_LIMIT)) {
                CX(CTX_PC) = pc + 2;
                STOP(3);
                PACE(o0a_full);
                break;
            }
            b = sp - 4 * (a != 0 ? a : 1);
            if (!WRITES(b, sp - b))
                goto slow;
            CX(CTX_PC) = pc + 2;
            PUSH(o0a);
            sp = CX(CTX_SP);
            for (b = sp, i = 1; i < a; ++i) {
                b -= 4;
                AT32(b) = 0;
                PACE(o0a_zero);
            }
            if (a >= 2) {
                CX(CTX_SP) = sp - (a - 1) * 4;
                PACE(o0a_more);
            } else {
                PACE(o0a_one);
            }
            CX(CTX_TOS) = 0;
            break;
        case 0x0B: /* push0 */
            if (!PUSHES(CX(CTX_SP)))
                goto slow;
            PUSH(o0b);
            CX(CTX_TOS) = 0;
            break;
        case 0x0C: /* push1 */
            if (!PUSHES(CX(CTX_SP)))
                goto slow;
            PUSH(o0c);
            CX(CTX_TOS) = 1;
            break;
        case 0x0D: /* push8 */
            if (!PUSHES(CX(CTX_SP)))
                goto slow;
            a = S8(pc + 1);
            CX(CTX_PC) = pc + 2;
            PUSH(o0d);
            CX(CTX_TOS) = a;
            break;
        case 0x0E: /* push16 */
            if (!PUSHES(CX(CTX_SP)))
                goto slow;
            a = S16(pc + 1);
            CX(CTX_PC) = pc + 3;
            PUSH(o0e);
            CX(CTX_TOS) = a;
            break;
        case 0x0F: /* push32 */
            if (!PUSHES(CX(CTX_SP)))
                goto slow;
            a = AT32(pc + 1);
            CX(CTX_PC) = pc + 5;
            PUSH(o0f);
            CX(CTX_TOS) = a;
            break;
        case 0x10: /* dup */
            if (!PUSHES(CX(CTX_SP)))
                goto slow;
            PUSH(o10);
            break;
        case 0x11: /* dupOffset_01 .. _07 */
            if (!DUPS(CX(CTX_SP), 1))
                goto slow;
            DUP(1, o11);
            break;
        case 0x12:
            if (!DUPS(CX(CTX_SP), 2))
                goto slow;
            DUP(2, o12);
            break;
        case 0x13:
            if (!DUPS(CX(CTX_SP), 3))
                goto slow;
            DUP(3, o13);
            break;
        case 0x14:
            if (!DUPS(CX(CTX_SP), 4))
                goto slow;
            DUP(4, o14);
            break;
        case 0x15:
            if (!DUPS(CX(CTX_SP), 5))
                goto slow;
            DUP(5, o15);
            break;
        case 0x16:
            if (!DUPS(CX(CTX_SP), 6))
                goto slow;
            DUP(6, o16);
            break;
        case 0x17:
            if (!DUPS(CX(CTX_SP), 7))
                goto slow;
            DUP(7, o17);
            break;
        case 0x18: /* dupOffset */
            a = AT8(pc + 1);
            if (!DUPS(CX(CTX_SP), a))
                goto slow;
            CX(CTX_PC) = pc + 2;
            DUP(a, o18);
            break;
        case 0x19: /* dupOffset16 */
            a = S16(pc + 1);
            if (!DUPS(CX(CTX_SP), a))
                goto slow;
            CX(CTX_PC) = pc + 3;
            DUP(a, o19);
            break;
        case 0x1A: /* dropToStack */
            a = AT8(pc + 1);
            if (!DROPS(CX(CTX_SP), a))
                goto slow;
            CX(CTX_PC) = pc + 2;
            DROP(a, o1a);
            break;
        case 0x1B: /* dropToStack16 */
            a = S16(pc + 1);
            if (!DROPS(CX(CTX_SP), a))
                goto slow;
            CX(CTX_PC) = pc + 3;
            DROP(a, o1b);
            break;
        case 0x1C: /* dupFromGlobal */
            if (!PUSHES(CX(CTX_SP)))
                goto slow;
            a = AT16(pc + 1);
            CX(CTX_PC) = pc + 3;
            PUSH(o1c);
            if (!ok)
                break;
            if (CX16(CTX_GLOBAL_COUNT) > a) {
                CX(CTX_TOS) = AT32(CX(CTX_GLOBALS) + a * 4);
                PACE(o1c_get);
            } else {
                STOP(5);
                PACE(o1c_get5);
            }
            break;
        case 0x1D: /* dropToGlobal */
            a = AT16(pc + 1);
            if (CX16(CTX_GLOBAL_COUNT) > a) {
                if (!POPS(CX(CTX_SP)))
                    goto slow;
                CX(CTX_PC) = pc + 3;
                AT32(CX(CTX_GLOBALS) + a * 4) = CX(CTX_TOS);
                POP(o1d);
            } else {
                CX(CTX_PC) = pc + 3;
                STOP(5);
                PACE(o1d_set5);
            }
            break;
        case 0x1E: /* int32ToFloat */
            CX(CTX_TOS) = lumi_vfp_bits((float)lumi_vm_signed(CX(CTX_TOS)));
            PACE(o1e);
            break;
        case 0x1F: /* floatToInt32 */
            CX(CTX_TOS) = (uint32_t)lumi_vfp_i32(lumi_vfp_float(CX(CTX_TOS)));
            PACE(o1f);
            break;
        case 0x20: /* add_int32 */
            BINOP(x + y, o20);
            break;
        case 0x21: /* add_float */
            BINOP(FLOATS(lumi_vfp_add), o21);
            break;
        case 0x22: /* mul_int32 */
            BINOP(x * y, o22);
            break;
        case 0x23: /* mul_float */
            BINOP(FLOATS(lumi_vfp_mul), o23);
            break;
        case 0x24: /* sub_int32 */
            BINOP(x - y, o24);
            break;
        case 0x25: /* sub_float */
            BINOP(FLOATS(lumi_vfp_sub), o25);
            break;
        case 0x26: /* div_int32 */
            if (CX(CTX_TOS) == 0) {
                STOP(6);
                PACE(o26_zero);
            } else {
                BINOP(lumi_vm_sdiv(x, y), o26);
            }
            break;
        case 0x27: /* div_float: only +0.0 is caught */
            if (CX(CTX_TOS) == 0) {
                STOP(6);
                PACE(o27_zero);
            } else {
                BINOP(FLOATS(lumi_vfp_div), o27);
            }
            break;
        case 0x28: /* mod_int32 */
            if (CX(CTX_TOS) == 0) {
                STOP(6);
                PACE(o28_zero);
            } else {
                BINOP(x - lumi_vm_sdiv(x, y) * y, o28);
            }
            break;
        case 0x29: /* bitwiseOr */
            BINOP(x | y, o29);
            break;
        case 0x2A: /* bitwiseAnd */
            BINOP(x & y, o2a);
            break;
        case 0x2B: /* bitwiseXor */
            BINOP(x ^ y, o2b);
            break;
        case 0x2C: /* bitwiseNot */
            CX(CTX_TOS) = ~CX(CTX_TOS);
            PACE(o2c);
            break;
        case 0x2D: /* bitShiftLeft */
            BINOP(lumi_vm_lsl(x, y), o2d);
            break;
        case 0x2E: /* bitShiftRight */
            BINOP(lumi_vm_asr(x, y), o2e);
            break;
        case 0x2F: /* logicalOr */
            BINOP((x | y) != 0, o2f);
            break;
        case 0x30: /* logicalAnd: BINOP's steps, y tested only when x is not 0 */
            sp = CX(CTX_SP);
            if (EMPTY(sp)) {
                STOP(4);
                PACE(o30_pop4);
                break;
            }
            if (!READS(sp, 4))
                goto slow;
            x = AT32(sp);
            y = CX(CTX_TOS);
            CX(CTX_SP) = sp + 4;
            if (x != 0) {
                CX(CTX_TOS) = y != 0;
                PACE(o30);
            } else {
                CX(CTX_TOS) = 0;
                PACE(o30_zero);
            }
            break;
        case 0x31: /* logicalNot */
            CX(CTX_TOS) = CX(CTX_TOS) == 0;
            PACE(o31);
            break;
        case 0x32: /* testZE_int32 */
            CX(CTX_TOS) = CX(CTX_TOS) == 0;
            PACE(o32);
            break;
        case 0x33: /* testNZ_int32 */
            CX(CTX_TOS) = CX(CTX_TOS) != 0;
            PACE(o33);
            break;
        case 0x34: /* testGT_int32 */
            CX(CTX_TOS) = lumi_vm_signed(CX(CTX_TOS)) > 0;
            PACE(o34);
            break;
        case 0x35: /* testGE_int32 */
            CX(CTX_TOS) = lumi_vm_signed(CX(CTX_TOS)) >= 0;
            PACE(o35);
            break;
        case 0x36: /* testLT_int32 */
            CX(CTX_TOS) = lumi_vm_signed(CX(CTX_TOS)) < 0;
            PACE(o36);
            break;
        case 0x37: /* testLE_int32 */
            CX(CTX_TOS) = lumi_vm_signed(CX(CTX_TOS)) <= 0;
            PACE(o37);
            break;
        case 0x38: /* float tests: of a NaN only NZ holds */
            CX(CTX_TOS) = lumi_vfp_float(CX(CTX_TOS)) == 0.0f;
            PACE(o38);
            break;
        case 0x39:
            CX(CTX_TOS) = !(lumi_vfp_float(CX(CTX_TOS)) == 0.0f);
            PACE(o39);
            break;
        case 0x3A:
            CX(CTX_TOS) = lumi_vfp_float(CX(CTX_TOS)) > 0.0f;
            PACE(o3a);
            break;
        case 0x3B:
            CX(CTX_TOS) = lumi_vfp_float(CX(CTX_TOS)) >= 0.0f;
            PACE(o3b);
            break;
        case 0x3C:
            CX(CTX_TOS) = lumi_vfp_float(CX(CTX_TOS)) < 0.0f;
            PACE(o3c);
            break;
        case 0x3D:
            CX(CTX_TOS) = lumi_vfp_float(CX(CTX_TOS)) <= 0.0f;
            PACE(o3d);
            break;
        case 0x3E: /* getHeapByte: any byte below the heap end; fits() keeps the heap direct */
            a = OB(OBJ_HEAP) + CX(CTX_TOS);
            if (a >= OB(OBJ_HEAP_END)) {
                CX(CTX_TOS) = 0;
                PACE(o3e_out);
            } else if (a >= OB(OBJ_HEAP)) {
                CX(CTX_TOS) = AT8(a);
                PACE(o3e);
            } else {
                goto slow; /* the sum wrapped: below the heap */
            }
            break;
        case 0x3F: /* getHeapInt */
            a = CX(CTX_TOS);
            if (a + 3 >= OB16(OBJ_HEAP_SIZE)) {
                CX(CTX_TOS) = 0;
                PACE(o3f_out);
                break;
            }
            if (a + 3 < a)
                goto slow; /* below the heap */
            CX(CTX_TOS) = AT32(OB(OBJ_HEAP) + a);
            PACE(o3f);
            break;
        case 0x40: /* getHeapBits, as heap_bits() */
            sp = CX(CTX_SP);
            if (EMPTY(sp)) {
                STOP(4);
                PACE(o40_pop4);
                break;
            }
            if (!READS(sp, 4))
                goto slow;
            {
                uint32_t s = CX(CTX_TOS), bits = AT32(sp), v = 0, r = 0, m, k, j, p, q;

                if (s + bits <= (uint32_t)OB16(OBJ_HEAP_SIZE) << 3) {
                    /* Unless the sum wrapped, the bits are the heap's. */
                    if (s + bits < s)
                        goto slow;
                    p = OB(OBJ_HEAP) + (s >> 3);
                    k = s & 7;
                    if (k != 0 && bits <= 8 - k) {
                        v = (uint32_t)AT8(p) >> k & ~lumi_vm_lsl(0xFFFFFFFFu, bits);
                        PACE(o40_within);
                    } else {
                        m = bits;
                        if (k != 0) {
                            r = 8 - k;
                            v = (uint32_t)AT8(p) >> k;
                            m = bits + k - 8;
                            p += 1;
                            PACE(o40_first);
                        } else {
                            PACE(o40_aligned);
                        }
                        /* Whole byte i shifts by r + 8i, of which a register shift
                         * keeps the low byte: only the bytes of the groups of four g
                         * with g % 8 == 0 land, at r + 8 (i % 4). So a group is one
                         * word shifted by r, the bytes after the last whole group and
                         * the last bits land under that group's mask k, and no step
                         * tests a shift: each takes no more than stock's.
                         */
                        for (q = p, j = 0; j < m >> 5; ++j, q += 4) {
                            if ((j & 7) == 0) {
                                v |= ((uint32_t)AT8(q) | (uint32_t)AT8(q + 1) << 8 | (uint32_t)AT8(q + 2) << 16 |
                                      (uint32_t)AT8(q + 3) << 24)
                                     << r;
                                PACE(o40_word);
                            } else {
                                PACE(o40_skip);
                            }
                        }
                        k = (m >> 5 & 7) == 0 ? 0xFFFFFFFFu : 0;
                        /* At most three bytes remain after the full words.
                         * Assemble that bounded tail without a byte loop; the
                         * group mask and each shift still have the same value.
                         */
                        j = (m >> 3) & 3u;
                        switch (j) {
                        case 3:
                            v |= (((uint32_t)AT8(q) | (uint32_t)AT8(q + 1) << 8 |
                                   (uint32_t)AT8(q + 2) << 16) << r) & k;
                            PACE(o40_tail3);
                            break;
                        case 2:
                            v |= (((uint32_t)AT8(q) | (uint32_t)AT8(q + 1) << 8) << r) & k;
                            PACE(o40_tail2);
                            break;
                        case 1:
                            v |= ((uint32_t)AT8(q) << r) & k;
                            PACE(o40_tail1);
                            break;
                        default:
                            PACE(o40_tail0);
                            break;
                        }
                        q += j;
                        r += j << 3;
                        if ((m & 7) != 0) {
                            v |= (((uint32_t)AT8(q) & ~(0xFFFFFFFFu << (m & 7))) << r) & k;
                            PACE(o40_last);
                        } else {
                            PACE(o40_whole);
                        }
                    }
                } else {
                    PACE(o40_out);
                }
                CX(CTX_SP) = sp + 4;
                CX(CTX_TOS) = v;
                PACE(o40_common);
            }
            break;
        case 0x41: /* setHeapByte */
            sp = CX(CTX_SP);
            if (EMPTY(sp)) {
                STOP(4); /* and again in the pop */
                PACE(o41_pop4);
                break;
            }
            a = OB(OBJ_HEAP) + CX(CTX_TOS);
            ok = a < OB(OBJ_HEAP_END);
            if (!READS(sp, 4) || (ok && a < OB(OBJ_HEAP)) || !POPS(sp + 4))
                goto slow;
            CX(CTX_SP) = sp + 4;
            if (ok) {
                AT8(a) = (uint8_t)AT32(sp);
                PACE(o41_set);
            } else {
                PACE(o41_out);
            }
            POP(o41);
            break;
        case 0x42: /* setHeapInt */
            sp = CX(CTX_SP);
            if (EMPTY(sp)) {
                STOP(4);
                PACE(o42_pop4);
                break;
            }
            a = CX(CTX_TOS);
            ok = a + 3 < OB16(OBJ_HEAP_SIZE);
            if ((ok && (!READS(sp, 4) || a + 3 < a)) || !POPS(sp + 4))
                goto slow;
            a += OB(OBJ_HEAP);
            CX(CTX_SP) = sp + 4;
            if (ok) {
                AT32(a) = AT32(sp);
                PACE(o42_set);
            } else {
                PACE(o42_out);
            }
            POP(o42);
            break;
        default:
            STOP(2);
            PACE(obad);
            break;
        }
        continue;
    slow:
        execute(c, op, pc, end);
        if (c->status != LUMI_KEYS_OK)
            return EXIT;
        if (!vm->sane && !(vm->sane = (uint8_t)fits(c)))
            goto checked;
    }
checked:
    for (;;) {
        pc = ctx(c, CTX_PC);
        end = ctx(c, CTX_END);
        if (pc >= end)
            break;
        n = (n + 1) & 0xFFFF;
        if ((n & 63) == 0 && timer(c) > 0x1E)
            return in_time(c);
        LUMI_MARK(vm_op);
        set_ctx(c, CTX_PC, pc + 1);
        op = get8(c, pc);
        if (c->status != LUMI_KEYS_OK)
            return EXIT;
        if (op > 0x42)
            stop(c, 2, end);
        else
            execute(c, op, pc, end);
        if (c->status != LUMI_KEYS_OK)
            return EXIT;
    }
done:
    error = get8(c, VM_C + CTX_ERROR);
    if (error != 1) {
        if (error != 0 && get8(c, VM_API) != 0)
            lumi_vm_log(c, error <= 7 ? errors[error] : "Unknown error");
        set_ctx(c, CTX_PC, 0);
        lumi_vm_commit(c);
    }
    return in_time(c);
}

#undef CX
#undef CX16
#undef OB
#undef OB16
#undef AT8
#undef AT16
#undef AT32
#undef S8
#undef S16
#undef READS
#undef WRITES
#undef POPS
#undef PUSHES
#undef EMPTY
#undef STOP
#undef POP
#undef PUSH
#undef JUMP
#undef BINOP
#undef FLOATS
#undef DUPS
#undef DUP
#undef DROPS
#undef DROP
#undef PACE

/* The hash in one pass over the name. The character after the first '/' is left out, or
 * the first character when there is none: up to the '/', the sum is kept with and without
 * the first character. */
int16_t lumi_vm_hash(const char *name)
{
    uint32_t without_first = 0, all = 0, i, k;

    for (i = 0; name[i] != '\0' && name[i] != '/'; ++i) {
        uint32_t c = (uint32_t)(int32_t)(signed char)name[i];

        all = all * 31 + c;
        if (i != 0)
            without_first = without_first * 31 + c;
    }
    if (name[i] == '\0')
        return (int16_t)lumi_vm_s16(without_first + i);
    all = all * 31 + (uint32_t)'/';
    k = i + 1;
    if (name[k] != '\0')
        for (++k; name[k] != '\0'; ++k)
            all = all * 31 + (uint32_t)(int32_t)(signed char)name[k];
    return (int16_t)lumi_vm_s16(all + k);
}

/* A program as stock's size and checksum see it, through a {header, length}
 * view: the object's own in the map, or the loader's of a stored or the
 * built-in program.
 */
enum { IN_MAP, IN_STORE, IN_FLASH };

typedef struct {
    int from;
    uint32_t header, length; /* IN_MAP reads the object's */
    lumi_store_data data;    /* IN_STORE: the entry's */
} program_view;

static const program_view object_view = {IN_MAP, 0, 0, {0, NULL}};

static uint32_t view_header(lumi_vm_call *c, const program_view *view)
{
    return view->from == IN_MAP ? get32(c, LUMI_VM_OBJECT + OBJ_HEADER) : view->header;
}

/* The store's halfword as stock's ldrh reads it, at any alignment. */
typedef struct __attribute__((packed)) { uint16_t value; } unaligned16;

/* A byte or a halfword of the program in one access, as stock's ldrb and ldrh:
 * through the map, the store's sectors as the call has them, or the store's
 * or the flash's bus.
 */
static uint32_t view_read(lumi_vm_call *c, const program_view *view, uint32_t address, unsigned int size)
{
    const lumi_store_bus *store;
    const lumi_midi_in_bus *flash;
    uint32_t mask = size == 1 ? 0xFFu : 0xFFFFu, k = address - LUMI_STORE_BASE;

    if (view->from == IN_MAP)
        return lumi_vm_get(c, address, size);
    if (c->status != LUMI_KEYS_OK)
        return 0;
    if (view->from == IN_STORE) {
        if (view->data.buffer != NULL) /* a lookup's record points at flash */
            return (uint32_t)lumi_vm_unsupported(c);
        if (c->store_flash != NULL && k <= LUMI_STORE_SIZE - size)
            return size == 1 ? c->store_flash[k] : ((const volatile unaligned16 *)(c->store_flash + k))->value;
        store = c->env->store->bus;
        return store->read(store->context, address, size) & mask;
    }
    flash = c->env->in_env->bus;
    return flash->read(flash->context, address, size) & mask;
}

typedef struct {
    lumi_vm_call *call;
    const program_view *source;
} program_access;

/* View 0 is the caller's source; view 1 is the object's live destination. */
static uint32_t program_word(void *context, uint32_t view, unsigned int field)
{
    program_access *access = context;
    const program_view *v = view == 0 ? access->source : &object_view;

    if (field == 0)
        return view_header(access->call, v);
    return v->from == IN_MAP ? get32(access->call, LUMI_VM_OBJECT + OBJ_BUFFER) : v->length;
}

static uint32_t program_read(void *context, uint32_t view, uint32_t at, unsigned int size)
{
    program_access *access = context;

    return view_read(access->call, view == 0 ? access->source : &object_view, at, size);
}

static void program_write(void *context, uint32_t at, unsigned int size, uint32_t value)
{
    program_access *access = context;

    lumi_vm_set(access->call, at, value, size);
}

static int program_running(void *context)
{
    program_access *access = context;

    return access->call->status == LUMI_KEYS_OK;
}

/* Stock 0x08025E18. Shared core preserves the small-header/capacity branch. */
static uint32_t program_size(lumi_vm_call *c, const program_view *view)
{
    if (view->from == IN_MAP) {
        /* The object's own: the core's reads, made directly. */
        uint32_t size = get16(c, get32(c, LUMI_VM_OBJECT + OBJ_HEADER) + 2), capacity;

        if (size <= 9)
            return 10;
        capacity = get32(c, LUMI_VM_OBJECT + OBJ_BUFFER);
        return capacity < size ? capacity : size;
    }
    program_access context = {c, view};
    const lumi_vm_program_access access = {&context, program_word, program_read, program_write, program_running};

    return lumi_vm_program_size_core(&access, 0);
}

/* Stock 0x08025E2E. */
static int program_valid(lumi_vm_call *c, const program_view *view)
{
    program_access context = {c, view};
    const lumi_vm_program_access access = {&context, program_word, program_read, program_write, program_running};

    if (view->from == IN_MAP && c->status == LUMI_KEYS_OK) {
        /* The object's program lying in bytes the VM holds itself: the same checksum, over
         * the image, without a map access per byte (none of them can fail). */
        uint32_t size = lumi_vm_program_size_core(&access, 0), header = view_header(c, view), offset, sum, i;
        uint32_t span = size < 2 ? 2 : size;

        if (c->status == LUMI_KEYS_OK && plain(header, span, &offset)) {
            const uint8_t *bytes = c->vm->image + offset;

            sum = size & 0xFFFFu;
            for (i = 2; i < size; ++i)
                sum = (bytes[i] + 3 * sum) & 0xFFFFu;
            return (uint32_t)(bytes[0] | bytes[1] << 8) == sum;
        }
    }
    return lumi_vm_program_valid_core(&access, 0);
}

/* Stock 0x08028474. */
static inline __attribute__((always_inline)) int runnable(lumi_vm_call *c)
{
    if (ctx(c, CTX_PC) == 0)
        return 0;
    return get32(c, ctx(c, CTX_OBJECT) + OBJ_HEAP) != 0;
}

#ifdef LUMI_DEVICE
/* Every one of count entries of 4 bytes from entry is valid as the loop of setup_id() counts
 * them (inside size) and inside the plain image, where a read cannot fail. */
static inline __attribute__((always_inline)) int lumi_vm_check_plain_table(uint32_t entry, uint32_t count, uint32_t size)
{
    uint32_t o = entry - LUMI_VM_OBJECT;

    return o < PLAIN_A_END && 4 * (count - 1) + 10 <= size - 4 && 4 * (count - 1) <= PLAIN_A_END - 4 - o;
}
#endif

static int setup_id(lumi_vm_call *c, uint32_t id)
{
    const uint32_t object = LUMI_VM_OBJECT;
    const program_view *view = &object_view;
    uint32_t header, heap, heap_end, heap_size, globals, global_count, size, top, sp, pc, end = 0;
    uint32_t count, i, entry, at, limit = 0, entry_id, offset;
    int found = 0;

    set_ctx(c, CTX_MS, c->env->tick);
    heap = get32(c, object + OBJ_HEAP);
    header = view_header(c, view);
    if (heap == 0 && program_valid(c, view)) {
        global_count = get16(c, header + 6);
        globals = object + (2000 - global_count) * 4;
        set32(c, object + OBJ_GLOBALS, globals);
        heap = program_size(c, view) + object;
        set32(c, object + OBJ_HEAP, heap);
        heap_size = get16(c, header + 8);
        set16(c, object + OBJ_HEAP_SIZE, heap_size);
        set32(c, object + OBJ_STACK, globals);
        set32(c, object + OBJ_HEAP_END, heap + heap_size);
        if (globals < heap || globals < heap + heap_size + 0x80)
            set32(c, object + OBJ_HEAP, 0);
        else
            for (i = 0; i < global_count; ++i)
                set32(c, globals + 4 * i, 0);
    }
    heap_end = get32(c, object + OBJ_HEAP_END);
    globals = get32(c, object + OBJ_GLOBALS);
    heap_size = get16(c, object + OBJ_HEAP_SIZE);
    size = program_size(c, view);
    heap = get32(c, object + OBJ_HEAP);
    top = get32(c, object + OBJ_STACK);
    global_count = get16(c, header + 6);
    pc = 0;
    sp = top;
    if (heap != 0) {
        count = get16(c, header + 4);
        i = 0;
        entry = header + 10;
#ifdef LUMI_DEVICE
        /* The entries all inside the program and the plain image: found by a scan of the image,
         * and the loop below then runs for the one that matches, or for none. */
        if (count != 0 && c->status == LUMI_KEYS_OK && lumi_vm_check_plain_table(entry, count, program_size(c, view))) {
            const uint8_t *table = c->vm->image + (entry - LUMI_VM_OBJECT);

            limit = program_size(c, view);
            for (; i < count; ++i)
                if ((uint16_t)(*(const map16 *)(table + 4 * i)) == (uint16_t)id)
                    break;
            entry += 4 * i;
            if (i < count)
                count = i + 1;
        }
#endif
        for (; i < count && c->status == LUMI_KEYS_OK; ++i, entry += 4) {
            if (i == 0) /* the same at every entry: nothing in the loop writes */
                limit = program_size(c, view);
            if (4 * i + 10 <= limit - 4) {
                entry_id = (uint32_t)lumi_vm_s16(get16(c, entry));
                at = entry;
            } else {
                entry_id = at = 0;
            }
            if (entry_id != id)
                continue;
            if (at != 0) {
                offset = get16(c, at + 2);
                pc = limit > offset ? offset + header : 0;
            }
            set32(c, top - 4, 0);
            sp = top - 4;
            end = heap;
            found = 1;
            break;
        }
    }
    set16(c, VM_C + CTX_SIZE, size);
    set_ctx(c, CTX_HEAP, heap);
    set_ctx(c, CTX_SP, sp);
    set16(c, VM_C + CTX_GLOBAL_COUNT, global_count);
    set_ctx(c, CTX_LIMIT, heap_end);
    set_ctx(c, CTX_TOP, top);
    set_ctx(c, CTX_GLOBALS, globals);
    set16(c, VM_C + CTX_HEAP_SIZE, heap_size);
    set_ctx(c, CTX_OBJECT, object);
    set_ctx(c, CTX_PC, pc);
    if (found) /* else stock stores a stale stack word; it is kept here */
        set_ctx(c, CTX_END, end);
    set_ctx(c, CTX_BASE, header);
    set_ctx(c, CTX_TOS, 0);
    return runnable(c);
}

/* The event ids' handlers (stock's jump table 0x0802D598); id 4 chooses its own. */
static const char *const handlers[15] __attribute__((unused)) = {"handleMessage/viii",
                                         "touchStart/viffff",
                                         "touchMove/viffff",
                                         "touchEnd/viffff",
                                         NULL,
                                         "handleMIDI/viii",
                                         "handleMIDIClockQuarterBeat/vi",
                                         "handleMIDIClockBeat/vi",
                                         "handleMIDIClockBar/vi",
                                         "keyStrike/viii",
                                         "keyPress/viii",
                                         "keyMove/viii",
                                         "keyLift/viii",
                                         "handleRPN/vbiiii",
                                         "handleConfigChange/viii"};
/* Their hashes (lumi_vm_hash), checked outside the device build at every use. */
static const int16_t handler_hash[15] = {-5621, -7986, -22950, -32059, 0, 23954, 19956, -31477, 8253, 31545, -1045, 5014, 22992, -18549, -14421};

int lumi_vm_setup(lumi_vm_call *c, const char *name)
{
    return setup_id(c, (uint32_t)(int32_t)lumi_vm_hash(name));
}

/* A setup by a name whose hash is known: the name's hash, here as a constant. Outside the
 * device build the constant is checked against the name's. */
#ifdef LUMI_DEVICE
#define SETUP(c, name, hash) setup_id(c, (uint32_t)(int32_t)(hash))
#else
static int setup_known(lumi_vm_call *c, const char *name, int hash)
{
    if (lumi_vm_hash(name) != hash)
        return lumi_vm_unsupported(c);
    return setup_id(c, (uint32_t)(int32_t)hash);
}
#define SETUP(c, name, hash) setup_known(c, name, hash)
#endif

/* Stock 0x08029424: setup, then the touch's floats and the index. */
static void touch(lumi_vm_call *c, uint32_t index, uint32_t b, uint32_t d, uint32_t id)
{
    if (!SETUP(c, handlers[id], handler_hash[id]))
        return;
    push_float(c, lumi_vfp_div((float)(int32_t)(d & 0xFFFF), 8191.0f));
    push_float(c, lumi_vfp_div((float)(int32_t)(d >> 16), 8191.0f));
    push_float(c, lumi_vfp_div((float)(int32_t)(b & 0xFFFF), 8191.0f));
    push_float(c, lumi_vfp_div((float)(int32_t)(b >> 16), 8191.0f));
    push(c);
    set_ctx(c, CTX_TOS, index & 0xFF);
    push(c);
    set_ctx(c, CTX_TOS, 0);
}

/* Stock 0x0802C494: count 128 drops the event; the head is not moved. */
static void queue_event(uint8_t *image, uint32_t id, uint32_t a, uint32_t b, uint32_t d)
{
    uint8_t *context = &image[VM_C - LUMI_VM_OBJECT];
    int32_t n = lumi_vm_s8(context[CTX_COUNT]);
    uint8_t *entry;

    if (n < 0) {
        LUMI_DIAG_DROP(LUMI_DIAG_VM_FULL);
        return;
    }
    entry = &image[VM_EVENTS - LUMI_VM_OBJECT + 16 * ((context[CTX_HEAD] + (uint32_t)n) & 0x7F)];
    context[CTX_COUNT] = (uint8_t)(n + 1);
    put32(entry, a);
    put32(entry + 4, b);
    put32(entry + 8, d);
    entry[12] = (uint8_t)id;
}

void lumi_vm_push_event(lumi_vm_call *c, uint32_t id, uint32_t a, uint32_t b, uint32_t d)
{
    if (c->status == LUMI_KEYS_OK)
        queue_event(c->vm->image, id, a, b, d);
}

int lumi_vm_queue(lumi_vm *vm, uint32_t id, uint32_t a, uint32_t b, uint32_t c)
{
    if (vm == NULL)
        return LUMI_KEYS_INVALID;
    queue_event(vm->image, id, a, b, c);
    return LUMI_KEYS_OK;
}

void lumi_vm_event_push(void *context, uint32_t id, uint32_t a, uint32_t b, uint32_t c)
{
    lumi_vm_queue(context, id, a, b, c);
}

void lumi_vm_events(lumi_vm *vm, lumi_event_queue *events)
{
    if (vm == NULL || events == NULL)
        return;
    events->context = vm;
    events->push = lumi_vm_event_push;
}

static uint32_t reset_read(void *context, uint32_t address, unsigned int size)
{
    lumi_vm_call *c = context;

    return address == 0x200102F8u ? c->env->tick : lumi_vm_get(c, address, size);
}

static void reset_write(void *context, uint32_t address, unsigned int size, uint32_t value)
{
    lumi_vm_set(context, address, value, size);
}

static void reset_commit(void *context)
{
    lumi_vm_commit(context);
}

static void reset_power(void *context, uint32_t on)
{
    lumi_vm_power(context, on);
}

/* The program memory is the image's own bytes. */
static void reset_clear(void *context, uint32_t at, uint32_t size)
{
    lumi_vm_call *c = context;
    uint32_t offset, i;

    if (c->status != LUMI_KEYS_OK)
        return;
    if (!plain(at, size, &offset)) {
        for (i = 0; i < size; ++i)
            lumi_vm_set(c, at + i, 0, 1);
        return;
    }
    for (i = 0; i < size; ++i)
        c->vm->image[offset + i] = 0;
    if (unfits(offset, size))
        c->vm->sane = 0;
}

void lumi_vm_reset_program(lumi_vm_call *c)
{
    const lumi_address_bus bus = {c, reset_read, reset_write};
    const lumi_vm_reset_access access = {&bus, c, reset_commit, reset_power, reset_clear};

    if (c->status == LUMI_KEYS_OK)
        lumi_vm_reset_core(&access, LUMI_VM_OBJECT);
}

void lumi_vm_write_byte(lumi_vm_call *c, uint32_t offset, uint32_t value)
{
    const uint32_t object = LUMI_VM_OBJECT;

    if (offset < 0x1C20) {
        if (offset < program_size(c, &object_view) && get8(c, object + offset) != value)
            set32(c, object + OBJ_HEAP, 0);
        set8(c, object + offset, value);
    }
    if (get32(c, object + OBJ_HEAP) == 0 || offset == 0) {
        set_ctx(c, CTX_PC, 0);
        set16(c, VM_ENABLED, 0x0100); /* not enabled, initialise due */
    }
}

int lumi_vm_begin(lumi_vm_call *c, lumi_vm *vm, const lumi_vm_env *env)
{
    LUMI_REQUIRE(vm != NULL && env != NULL && env->out != NULL && env->route != NULL && env->chord != NULL &&
                     env->config != NULL && env->keys != NULL && env->sides != NULL && env->topology != NULL &&
                     env->in != NULL && env->in_env != NULL && env->in_env->bus != NULL && env->store != NULL &&
                     env->hooks != NULL && env->hooks->timer != NULL && env->hooks->ui_refresh != NULL,
                 0);
    c->vm = vm;
    c->env = env;
    c->status = LUMI_KEYS_OK;
    c->builtin = NULL;
    c->store_flash = NULL;
    c->topology = env->topology->image;
    c->records = &env->topology->image[LUMI_TOPOLOGY_COUNT];
    return 1;
}

void lumi_vm_init(lumi_vm *vm)
{
    unsigned int i;

    if (vm == NULL)
        return;
    for (i = 0; i < sizeof vm->image; ++i)
        vm->image[i] = 0;
    put32(&vm->image[OBJ_HEADER], LUMI_VM_OBJECT);
    put32(&vm->image[OBJ_BUFFER], LUMI_VM_MEMORY);
    put32(&vm->image[OBJ_TABLE], VM_TABLE);
    put32(&vm->image[OBJ_NATIVES], LUMI_VM_NATIVES);
    put32(&vm->image[OBJ_CONTEXT], LUMI_VM_OBJECT);
    for (i = 0; i < LUMI_VM_PIXELS; ++i)
        put32(&vm->image[LUMI_VM_DISPLAY + 4 * i], 0xFF000000u);
    vm->image[VM_AUTO_ROTATE - LUMI_VM_OBJECT] = 1;
    put16(&vm->image[VM_ACK - LUMI_VM_OBJECT], 0xFFFF);
    put16(&vm->image[VM_PRESSURE - LUMI_VM_OBJECT], 48);
    for (i = 0; i < sizeof vm->spare; ++i)
        vm->spare[i] = 0;
    vm->spare[0] = 0x0F;
    for (i = 0; i < sizeof vm->filter_gap; ++i)
        vm->filter_gap[i] = 0;
    for (i = 0; i < sizeof vm->seed; ++i)
        vm->seed[i] = 0;
    vm->glide_divider = 32;
    vm->api = 0;
    vm->repaint = 2;
    vm->scale_leds = 0;
    vm->power = 0;
    vm->sane = 0;
    for (i = 0; i < LUMI_VM_NATIVES; ++i) {
        vm->id[i] = lumi_vm_hash(lumi_vm_native_name(i));
        vm->arguments[i] = (uint8_t)argument_count(i);
        vm->returns[i] = (uint8_t)signature(i)[0];
    }
}

int lumi_vm_reset(lumi_vm *vm, const lumi_vm_env *env)
{
    lumi_vm_call c;

    if (!lumi_vm_begin(&c, vm, env))
        return LUMI_KEYS_INVALID;
    lumi_vm_reset_program(&c);
    return c.status;
}

static void push_value(lumi_vm_call *c, uint32_t value)
{
    push(c);
    set_ctx(c, CTX_TOS, value);
}

/* The event at the queue's head (stock 0x0802D576): its handler set up and its
 * arguments pushed, then the event taken off.
 */
__attribute__((noinline)) static void deliver(lumi_vm_call *c)
{
    uint32_t entry = VM_EVENTS + 16 * get8(c, VM_C + CTX_HEAD), id = get8(c, entry + 12);
    uint32_t a = get32(c, entry), b = get32(c, entry + 4), d = get32(c, entry + 8), count;
    int found;

    switch (id) {
    case 1: /* touches */
    case 2:
    case 3:
        touch(c, a, b, d, id);
        break;
    case 4: /* buttons, a < 0 the power button */
        if (a & 0x80000000u) {
            found = b != 0 ? SETUP(c, "handlePowerButtonDown/v", 9173) : SETUP(c, "handlePowerButtonUp/v", -16070);
            if (get8(c, VM_POWER_DONE) != 0 || found)
                set8(c, VM_POWER_DONE, 1);
        } else if ((b != 0 ? SETUP(c, "handleButtonDown/vi", -18839) : SETUP(c, "handleButtonUp/vi", 17568))) {
            push_value(c, a);
            push_value(c, 0);
            set8(c, VM_BUTTON_DONE, 1);
        }
        break;
    case 5:
        if (SETUP(c, handlers[id], handler_hash[id]))
            push3(c, (a >> 16) & 0xFF, (a >> 8) & 0x7F, a & 0x7F);
        break;
    case 6: /* the clock */
    case 7:
    case 8:
        if (SETUP(c, handlers[id], handler_hash[id])) {
            push_value(c, a);
            push_value(c, 0);
        }
        break;
    case 13:
        if (SETUP(c, handlers[id], handler_hash[id])) {
            push_value(c, d & 0x7F);
            push_value(c, (d >> 7) & 0x7F);
            push_value(c, b & ~0x8000u);
            push_value(c, a);
            push_value(c, (b & 0x8000) == 0);
            push_value(c, 0);
        }
        break;
    default: /* ids above 14 are skipped */
        if (id <= 14 && SETUP(c, handlers[id], handler_hash[id]))
            push3(c, a, b, d);
        break;
    }
    count = get8(c, VM_C + CTX_COUNT);
    if (count != 0)
        set8(c, VM_C + CTX_COUNT, count - 1);
    set8(c, VM_C + CTX_HEAD, (get8(c, VM_C + CTX_HEAD) + 1) & 0x7F);
}

/* Stock 0x0802D624: the object's bytes past the program cleared, the key
 * handler and config made ready for a program, then initialise/v set up;
 * 1 when it can run.
 */
__attribute__((noinline)) static int initialise(lumi_vm_call *c)
{
    lumi_config_env env;
    uint32_t at;
    int found;

    at = LUMI_VM_OBJECT + program_size(c, &object_view);
    if (c->status == LUMI_KEYS_OK && at >= LUMI_VM_OBJECT && at - LUMI_VM_OBJECT <= OBJ_HEADER &&
        OBJ_HEADER <= FITS_OBJECT && OBJ_HEADER <= PLAIN_A_END) {
        /* The cleared bytes all lie in plain image bytes short of the fields fits() reads:
         * the same bytes set to 0, without an access each. */
        uint8_t *clear = c->vm->image + (at - LUMI_VM_OBJECT), *last = c->vm->image + OBJ_HEADER;

        while (clear < last)
            *clear++ = 0;
        at = LUMI_VM_OBJECT + OBJ_HEADER;
    }
    for (; at < LUMI_VM_OBJECT + OBJ_HEADER && c->status == LUMI_KEYS_OK; ++at)
        set8(c, at, 0);
    if (c->status != LUMI_KEYS_OK)
        return 0;
    c->env->keys->config.key_handler = LUMI_KEYS_HANDLER_LITTLEFOOT;
    c->vm->scale_leds = 0;
    lumi_config_table_clear_flags(&c->env->config->table);
    lumi_vm_config_env(c, &env);
    lumi_vm_result(c, lumi_config_set_cluster(c->env->config, &env, c->env->topology, 0x21, 0));
    found = SETUP(c, "initialise/v", -29596);
    if (get8(c, VM_API) != 0) {
        set8(c, VM_SYNC, 1);
        set32(c, VM_SYNC_INDEX, 0);
        set32(c, VM_SYNC_DUE, c->env->tick + 100);
    }
    set8(c, VM_POWER_DONE, 0);
    set8(c, VM_BUTTON_DONE, 0);
    set8(c, VM_INIT, 0);
    return found;
}

/* From the task's top (stock 0x0802D542): the program's run, else initialise/v,
 * else the queued events' handlers until one can run, else repaint/v. Events
 * follow one another without the timer check. TOP to come round again.
 */
static int pass(lumi_vm_call *c)
{
    if (timer(c) > 0x14) {
        LUMI_DIAG_DROP(LUMI_DIAG_VM_BUDGET);
        LUMI_DIAG_SCHED_COUNT(vm_stops);
        return EXIT;
    }
    if (runnable(c))
        return run(c);
    if (get8_c(c, VM_INIT) != 0 && initialise(c))
        return runnable(c) ? run(c) : EXIT;
    while (c->status == LUMI_KEYS_OK) {
        if (get8_c(c, VM_C + CTX_COUNT) == 0) {
            c->vm->repaint = (uint8_t)(c->vm->repaint + 1);
            if (c->vm->repaint == 2)
                SETUP(c, "repaint/v", 28557);
            return runnable(c) ? run(c) : EXIT;
        }
        deliver(c);
        if (runnable(c))
            return run(c);
    }
    return EXIT;
}

/* Stock 0x08028A60: the view's program over the object's first bytes; a byte
 * that changes within the program's size unprepares it. With the object's
 * header at the object (as always but for a program's own writes), the
 * destination's size is fixed once bytes 2 and 3 are in, so the rest is one
 * pass over the image: nothing in it reads the heap word, which lies past
 * every byte copied, and the pass writes it once at its end. The source's
 * bytes are read as stock reads them, in order; the built-in program's come
 * from the call's copy when it has one.
 */
static void load(lumi_vm_call *c, const program_view *view)
{
    program_access context = {c, view};
    const lumi_vm_program_access access = {&context, program_word, program_read, program_write, program_running};
    uint8_t *image = c->vm->image;
    uint32_t n, header, size, i, byte;
    int unprepared = 0;

    if (c->status != LUMI_KEYS_OK || get32(c, LUMI_VM_OBJECT + OBJ_HEADER) != LUMI_VM_OBJECT) {
        lumi_vm_program_copy_core(&access, LUMI_VM_OBJECT, 1, 0);
        return;
    }
    n = program_size(c, view);
    if (n > 0x1C20)
        n = 0x1C20; /* not read */
    header = view_header(c, view);
    for (i = 0; i < n && i < 4 && c->status == LUMI_KEYS_OK; ++i) {
        byte = view_read(c, view, header + i, 1);
        if (i < program_size(c, &object_view) && get8(c, LUMI_VM_OBJECT + i) != byte)
            set32(c, LUMI_VM_OBJECT + OBJ_HEAP, 0);
        set8(c, LUMI_VM_OBJECT + i, byte);
    }
    size = program_size(c, &object_view);
    if (c->status == LUMI_KEYS_OK && view->from == IN_FLASH && c->builtin != NULL && header == LUMI_VM_BUILTIN) {
        /* The built-in program's bytes are the call's copy: nothing in this run can fail. */
        const uint8_t *source = c->builtin;
        uint32_t stop = n < LUMI_VM_BUILTIN_SIZE ? n : LUMI_VM_BUILTIN_SIZE;

        for (; i < stop; ++i) {
            byte = source[i];
            if (i < size && image[i] != byte)
                unprepared = 1;
            image[i] = (uint8_t)byte;
        }
    }
    for (; i < n && c->status == LUMI_KEYS_OK; ++i) {
        if (view->from == IN_FLASH && c->builtin != NULL && header == LUMI_VM_BUILTIN &&
            i < LUMI_VM_BUILTIN_SIZE)
            byte = c->builtin[i];
        else
            byte = view_read(c, view, header + i, 1);
        if (c->status != LUMI_KEYS_OK)
            break;
        if (i < size && image[i] != byte)
            unprepared = 1;
        image[i] = (uint8_t)byte;
    }
    if (unprepared)
        put32(&image[OBJ_HEAP], 0);
    set8(c, VM_ENABLED, 1);
}

static const char program_name[] = "littlefoot_v1";

/* The end of a load: the config saved into the old slot, then the slot's
 * loaded (stock 0x0802C768 with the UI refresh), repaired and announced.
 */
static void use_block(lumi_vm_call *c, uint32_t slot)
{
    lumi_config_table *table = &c->env->config->table;
    lumi_config_env env;

    if (c->status != LUMI_KEYS_OK)
        return;
    lumi_store_save_block(c->env->store, table, get8(c, VM_SLOT));
    set8(c, VM_SLOT, slot);
    lumi_config_table_clear_flags(table);
    lumi_store_load_block(c->env->store, table, slot);
    c->env->hooks->ui_refresh(c->env->hooks->context);
    lumi_config_repair(table);
    lumi_vm_config_env(c, &env);
    lumi_vm_result(c, lumi_config_announce(c->env->config, &env));
}

/* Stock 0x0802D2E4: a stored program with a valid checksum keeps a slot in
 * 1..9 (else 1); the built-in one, with no checksum check, has slot 0.
 */
void lumi_vm_load_program(lumi_vm_call *c)
{
    const program_view builtin = {IN_FLASH, LUMI_VM_BUILTIN, LUMI_VM_BUILTIN_SIZE, {0, NULL}};
    lumi_store *store = c->env->store;
    lumi_store_record *record;
    program_view stored;

    lumi_vm_reset_program(c);
    if (c->status != LUMI_KEYS_OK)
        return;
    record = lumi_store_find_name(store, program_name);
    if (record != NULL && (record->data.address != 0 || record->data.buffer != NULL)) {
        stored.from = IN_STORE;
        stored.header = record->data.address;
        stored.length = record->length;
        stored.data = record->data;
        if (program_valid(c, &stored)) {
            load(c, &stored);
            if (get8(c, VM_SLOT) - 1 > 8) /* slot 0 too */
                use_block(c, 1);
            if (c->status == LUMI_KEYS_OK)
                lumi_store_close(record);
            return;
        }
        if (c->status != LUMI_KEYS_OK)
            return;
        lumi_store_delete_key(store, record->key);
    }
    if (record != NULL)
        lumi_store_close(record);
    load(c, &builtin);
    if (get8(c, VM_SLOT) != 0)
        use_block(c, 0);
}

/* Stock 0x0802D05C up to the store: only a dirty program, the flag cleared
 * first, and only a valid one longer than 32 bytes.
 */
void lumi_vm_save_program(lumi_vm_call *c)
{
    lumi_store_data program;
    uint32_t length, offset;

    if (c->status != LUMI_KEYS_OK || get8(c, VM_DIRTY) == 0)
        return;
    set8(c, VM_DIRTY, 0);
    if (!program_valid(c, &object_view))
        return;
    length = program_size(c, &object_view);
    if (length <= 0x20)
        return;
    program.address = view_header(c, &object_view);
    offset = program.address - LUMI_VM_OBJECT;
    /* The store takes the program as one run of the image's bytes. */
    if (offset > PLAIN_A_END || length > PLAIN_A_END - offset)
        lumi_vm_unsupported(c);
    if (c->status != LUMI_KEYS_OK)
        return;
    program.buffer = &c->vm->image[offset];
    lumi_store_save_program(c->env->store, program, length);
}

/* Stock 0x0802E0D8. */
void lumi_vm_factory_reset(lumi_vm_call *c)
{
    lumi_config_table *table = &c->env->config->table;

    lumi_vm_reset_program(c);
    if (c->status != LUMI_KEYS_OK)
        return;
    lumi_store_delete_all(c->env->store);
    lumi_config_table_reset(table);
    lumi_vm_load_program(c);
    if (c->status == LUMI_KEYS_OK)
        lumi_config_table_reset(table);
}

/* Stock 0x0802E008, every 32nd call: each gliding channel's bend a step on,
 * sent as it is (0x0802AD28), not through its bend record.
 */
/* One gliding channel's step: the bend a step on, sent, its counter down by 32. */
static __attribute__((noinline)) void glide_channel(lumi_vm_call *c, lumi_midi_out *out, uint32_t channel)
{
    lumi_midi_out_bend *bend = &out->bend[channel];
    uint32_t value;
    float f;

    /* Fixed (F10): the last step, after which less than a step remains, ends
     * on the target; stock's does only when exactly a step remained.
     */
    if (LUMI_FIX_F10 && bend->counter < 64) {
        value = bend->target;
        goto send;
    }
    f = lumi_vfp_div(32.0f, (float)bend->counter);
    if (f < 0.0f)
        f = 0.0f;
    if (f >= 1.0f)
        value = bend->target;
    else
        value = lumi_vcvt_u32(lumi_fma(f, lumi_vfp_sub((float)bend->target, (float)bend->current),
                                       (float)bend->current)) &
                0xFFFF;
send:
    bend->current = (uint16_t)value;
    lumi_vm_result(c, lumi_midi_out_send(out, lumi_vm_route(c), (uint8_t)(0xE0 | channel), value & 0x7F,
                                         (value >> 7) & 0x7F));
    bend->counter -= 32;
}

__attribute__((noinline)) static void glide(lumi_vm_call *c)
{
    lumi_midi_out *out = c->env->out;
    uint32_t channel;

    if (c->status == LUMI_KEYS_OK)
        c->vm->glide_divider = 32; /* VM_GLIDE, a mapped byte, set where it lives */
    /* A failed access stops the rest, as it is tested where one is about to be made. */
#pragma clang loop unroll(full)
    for (channel = 0; channel < 16; ++channel) {
        if (out->bend[channel].counter <= 31)
            continue;
        if (c->status != LUMI_KEYS_OK)
            return;
        glide_channel(c, out, channel);
    }
}

/* Stock 0x0802D6E8: 5 s after the last change, with a host program in charge
 * and no Block Config save asked for, the program saved and, unless it was
 * dirty, the stored one reloaded; then the glide divider.
 */
static void leave(lumi_vm_call *c)
{
    uint32_t dirty, divider;

    if (c->status != LUMI_KEYS_OK)
        return;
    if (get32_c(c, VM_CHANGED) + 5000 < c->env->tick && get8_c(c, VM_SAVE_BLOCK) == 0 &&
        c->vm->api != 0) {
        dirty = get8(c, VM_DIRTY);
        set8(c, VM_API, 0);
        lumi_vm_save_program(c);
        if (dirty == 0)
            lumi_vm_load_program(c);
        if (c->status != LUMI_KEYS_OK)
            return;
    }
    divider = (c->vm->glide_divider - 1u) & 0xFF;
    if (divider == 0)
        glide(c);
    else
        c->vm->glide_divider = (uint8_t)divider;
}

#ifdef LUMI_DEVICE
/* The task's pass with the program idle, which it is nearly always: the paint count's step,
 * the autosave and the glide divider, from the image where they live. Any other state is
 * left to the general pass, with nothing touched. */
#define OFF(a) ((a) - LUMI_VM_OBJECT)
_Static_assert(OFF(VM_C + CTX_PC) >= PLAIN_B && OFF(VM_C + CTX_OBJECT) + 4 <= PLAIN_B_END &&
               OFF(VM_C + CTX_PC) + 4 <= PLAIN_B_END && OFF(VM_C + CTX_COUNT) < PLAIN_B_END &&
               OFF(VM_C + CTX_COUNT) >= PLAIN_B,
               "idle pass addresses in plain run B");
_Static_assert(OFF(VM_ENABLED) >= PLAIN_C && OFF(VM_INIT) >= PLAIN_C && OFF(VM_SAVE_BLOCK) >= PLAIN_C &&
               OFF(VM_CHANGED) + 4 <= LUMI_VM_IMAGE && OFF(VM_INIT) < LUMI_VM_IMAGE,
               "idle pass addresses in plain run C");

/* The glide flush alone, after an idle pass: the call's status. */
static __attribute__((noinline)) int glide_task(lumi_vm *vm, const lumi_vm_env *env)
{
    lumi_vm_call c;

    if (!lumi_vm_begin(&c, vm, env))
        return LUMI_KEYS_INVALID;
    glide(&c);
    return c.status;
}

/* The status of the task, or -1 when the pass is not idle. */
static inline __attribute__((always_inline)) int idle_pass(lumi_vm *vm, const lumi_vm_env *env)
{
    const uint8_t *image = vm->image;
    uint32_t object, divider;

    if (*(const lumi_vm_any32 *)(image + OFF(VM_CHANGED)) + 5000 < env->tick && image[OFF(VM_SAVE_BLOCK)] == 0 &&
        vm->api != 0)
        return -1;
    divider = (vm->glide_divider - 1u) & 0xFF;
    if (image[OFF(VM_ENABLED)] != 0) {
        if (image[OFF(VM_INIT)] != 0 || image[OFF(VM_C + CTX_COUNT)] != 0 || (uint8_t)(vm->repaint + 1) == 2)
            return -1;
        if (*(const lumi_vm_any32 *)(image + OFF(VM_C + CTX_PC)) != 0) {
            object = *(const lumi_vm_any32 *)(image + OFF(VM_C + CTX_OBJECT)) + OBJ_HEAP - LUMI_VM_OBJECT;
            if (object > PLAIN_A_END - 4 || *(const lumi_vm_any32 *)(image + object) != 0)
                return -1;
        }
        if (*(const volatile uint32_t *)(uintptr_t)LUMI_SERVICE_TIM4_CNT <= 0x14)
            vm->repaint = (uint8_t)(vm->repaint + 1);
    }
    if (divider == 0)
        return glide_task(vm, env);
    vm->glide_divider = (uint8_t)divider;
    return LUMI_KEYS_OK;
}
#endif

int lumi_vm_task(lumi_vm *vm, const lumi_vm_env *env)
{
    lumi_vm_call c;
#ifdef LUMI_DEVICE
    int idle = idle_pass(vm, env);

    if (idle >= 0)
        return idle;
#endif
    if (!lumi_vm_begin(&c, vm, env))
        return LUMI_KEYS_INVALID;
    if (get8_c(&c, VM_ENABLED) != 0)
        while (c.status == LUMI_KEYS_OK && pass(&c) == TOP)
            ;
    leave(&c);
    return c.status;
}

int lumi_vm_load(lumi_vm *vm, const lumi_vm_env *env)
{
    lumi_vm_call c;

    if (!lumi_vm_begin(&c, vm, env))
        return LUMI_KEYS_INVALID;
    lumi_vm_load_program(&c);
    return c.status;
}

int lumi_vm_boot_load(lumi_vm *vm, const lumi_vm_env *env, const uint8_t *builtin,
                      const volatile uint8_t *store_flash)
{
    lumi_vm_call c;

    if (!lumi_vm_begin(&c, vm, env))
        return LUMI_KEYS_INVALID;
    c.builtin = builtin;
    c.store_flash = store_flash;
    lumi_vm_load_program(&c);
    return c.status;
}

int lumi_vm_save(lumi_vm *vm, const lumi_vm_env *env)
{
    lumi_vm_call c;

    if (!lumi_vm_begin(&c, vm, env))
        return LUMI_KEYS_INVALID;
    lumi_vm_save_program(&c);
    return c.status;
}

#else
typedef int lumi_vm_unused;
#endif
