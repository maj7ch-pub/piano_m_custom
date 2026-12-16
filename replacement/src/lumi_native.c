/* c2.2.0 (LUMI_FIX_NATIVE, docs/fixes/v2-6.md): the VM's shell without the VM. What the other
 * modules call of lumi_vm (lumi_vm.h, lumi_vm_core.h) stays, with the VM's own code where it
 * has no program in it: the event queue, the 2 kHz task's passes, the program reset, the load's
 * Block Config slot, the autosave, the factory reset, the glide flush, the display commit, the
 * power message and the log. Where the VM ran a handler of the program, the task runs the
 * owner's program natively (src/lumi_custom.c), to its end, then does what the VM did after a
 * run: the error logged with a host in charge, the display committed.
 *
 * The map keeps only the stock addresses the reset and the host packets reach (the image up to
 * the allocator, the topology request, the seed, the config sync, the glide divider and the API
 * byte); any other access is LUMI_KEYS_UNSUPPORTED, as where the VM did not model stock.
 *
 * Copied from src/lumi_vm.c (named there): the error texts, put16/put32, lumi_vm_unsupported,
 * lumi_vm_result, vm_route_input, lumi_vm_route, lumi_vm_config_env, lumi_vm_commit,
 * lumi_vm_power, lumi_vm_log, queue_event and the queue's entries, the reset's accesses and
 * lumi_vm_reset_program, lumi_vm_begin, lumi_vm_init without the native table, deliver's and
 * initialise's and pass's choices, use_block, lumi_vm_load_program's slot rule,
 * lumi_vm_factory_reset, glide/glide_channel, leave, idle_pass and the entry points.
 */
#include "lumi_fix.h"

#if LUMI_FIX_NATIVE

#include "lumi_checks.h"
#include "lumi_diag.h"
#include "lumi_vm_core.h"

#include <stddef.h>

#include "lumi_f32.h"
#include "lumi_queue.h"
#include "lumi_vm_program_core.h"
#include "lumi_vm_reset_core.h"
#ifdef LUMI_DEVICE
#include "lumi_service.h"
#endif

/* lumi_midi_in's RPN bytes inside the image, which the VM reached as lumi_midi_in's: none of
 * the shell's accesses reaches them, so the map refuses them rather than give image bytes. */
#define IN_RPN_CHANNEL 0x200036B8u
#define IN_RPN_END 0x200036FEu

/* The program's state: what initialise's clear and its setup leave. The VM's heap word is
 * the program's address past its end; the shell has none, and keeps the word nonzero (the
 * lighting draws the "no program" ring while it is 0). */
#define NATIVE_HEAP LUMI_VM_OBJECT

enum { TOP, EXIT }; /* where the task goes on from a pass */

/* Stock's error texts (0x08031B30): the program's only error, a division by zero. */
#define DIVISION_BY_ZERO "Division by zero"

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

static uint32_t get_le(const uint8_t *at, unsigned int size)
{
    uint32_t value = 0;
    unsigned int k;

    for (k = 0; k < size; ++k)
        value |= (uint32_t)at[k] << 8 * k;
    return value;
}

static void set_le(uint8_t *at, unsigned int size, uint32_t value)
{
    unsigned int k;

    for (k = 0; k < size; ++k)
        at[k] = (uint8_t)(value >> 8 * k);
}

int lumi_vm_unsupported(lumi_vm_call *c)
{
    c->status = LUMI_KEYS_UNSUPPORTED;
    c->vm->sane = 0;
    return 0;
}

void lumi_vm_result(lumi_vm_call *c, int status)
{
    if (status == LUMI_KEYS_UNSUPPORTED)
        lumi_vm_unsupported(c);
}

/* The image's bytes the shell holds: up to the allocator, but for the topology request and
 * lumi_midi_in's RPN bytes. */
static int image_run(uint32_t address, unsigned int size)
{
    uint32_t o = address - LUMI_VM_OBJECT;

    return o <= (VM_ALLOCATOR - LUMI_VM_OBJECT) - size && IN_TOPOLOGY_DUE - address >= size &&
           !(address < IN_RPN_END && address + size > IN_RPN_CHANNEL);
}

uint32_t lumi_vm_get(lumi_vm_call *c, uint32_t address, unsigned int size)
{
    lumi_vm *vm = c->vm;
    lumi_config *config = c->env->config;

    if (c->status != LUMI_KEYS_OK)
        return 0;
    if (image_run(address, size))
        return get_le(&vm->image[address - LUMI_VM_OBJECT], size);
    if (size == 1 && address == IN_TOPOLOGY_DUE)
        return c->env->in->topology_due;
    if (size == 4 && (address == VM_SEED || address == VM_SEED + 4))
        return get_le(&vm->seed[address - VM_SEED], 4);
    if (size == 4 && address == VM_SYNC_INDEX)
        return (uint32_t)config->sync_index;
    if (size == 4 && address == VM_SYNC_DUE)
        return config->sync_due;
    if (size == 1 && address == VM_SYNC)
        return config->sync;
    if (size == 1 && address == VM_GLIDE)
        return vm->glide_divider;
    if (size == 1 && address == VM_API)
        return vm->api;
    return (uint32_t)lumi_vm_unsupported(c);
}

void lumi_vm_set(lumi_vm_call *c, uint32_t address, uint32_t value, unsigned int size)
{
    lumi_vm *vm = c->vm;
    lumi_config *config = c->env->config;

    if (c->status != LUMI_KEYS_OK)
        return;
    if (image_run(address, size))
        set_le(&vm->image[address - LUMI_VM_OBJECT], size, value);
    else if (size == 1 && address == IN_TOPOLOGY_DUE)
        c->env->in->topology_due = (uint8_t)value;
    else if (size == 4 && (address == VM_SEED || address == VM_SEED + 4))
        set_le(&vm->seed[address - VM_SEED], 4, value);
    else if (size == 4 && address == VM_SYNC_INDEX)
        config->sync_index = lumi_vm_signed(value);
    else if (size == 4 && address == VM_SYNC_DUE)
        config->sync_due = value;
    else if (size == 1 && address == VM_SYNC)
        config->sync = (uint8_t)value;
    else if (size == 1 && address == VM_GLIDE)
        vm->glide_divider = (uint8_t)value;
    else if (size == 1 && address == VM_API)
        vm->api = (uint8_t)value;
    else
        lumi_vm_unsupported(c);
}

/* The image's own bytes the task reads at every pass, where they live. */
static uint8_t *at(lumi_vm *vm, uint32_t address)
{
    return &vm->image[address - LUMI_VM_OBJECT];
}

static uint32_t get8(lumi_vm_call *c, uint32_t address)
{
    return lumi_vm_get(c, address, 1);
}

static void set8(lumi_vm_call *c, uint32_t address, uint32_t value)
{
    lumi_vm_set(c, address, value, 1);
}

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

/* Stock 0x0802B0DC and 0x0802B10E (lumi_vm_natives.c's, which the frame's notes take too):
 * expanded notes use the raw sender; generated control changes go directly to the transport
 * router. */
void lumi_vm_note(lumi_vm_call *c, uint8_t status, uint8_t channel, uint8_t note, uint8_t velocity)
{
    lumi_chord_config config;
    lumi_chord_output output;
    unsigned int i;

    if (c->status != LUMI_KEYS_OK || channel > 15)
        return;
    if (lumi_store_chord_config(&c->env->config->table, &config) != LUMI_KEYS_OK ||
        lumi_chord_note(c->env->chord, &config, status, channel, note, velocity, &output) != LUMI_KEYS_OK) {
        /* Fixed (C5): no chord or scale id fails; a call that cannot be made sends nothing. */
        if (!LUMI_FIX_C5)
            lumi_vm_unsupported(c);
        return;
    }
    for (i = 0; i < output.count && c->status == LUMI_KEYS_OK; ++i) {
        if ((output.midi[i][0] & 0xF0u) == 0xB0u)
            lumi_vm_result(c, lumi_midi_out_route(c->env->out, lumi_vm_route(c), output.midi[i], 3));
        else
            lumi_vm_result(c, lumi_midi_out_send(c->env->out, lumi_vm_route(c), output.midi[i][0],
                                                 output.midi[i][1], output.midi[i][2]));
    }
}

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
    const uint8_t *display = at(c->vm, VM_DISPLAY);
    unsigned int i;

    if (c->status != LUMI_KEYS_OK || in->state71 == 5)
        return;
    for (i = 0; i < LUMI_VM_PIXELS; ++i)
        in->leds[i / LUMI_MIDI_IN_LEDS][i % LUMI_MIDI_IN_LEDS] = get_le(display + 4 * i, 4);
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

/* The program memory is the image's first bytes: the VM's, which nothing reads now. */
static void reset_clear(void *context, uint32_t address, uint32_t size)
{
    lumi_vm_call *c = context;
    uint32_t i;

    if (c->status != LUMI_KEYS_OK)
        return;
    for (i = 0; i < size; ++i)
        c->vm->image[address - LUMI_VM_OBJECT + i] = 0;
}

void lumi_vm_reset_program(lumi_vm_call *c)
{
    const lumi_address_bus bus = {c, reset_read, reset_write};
    const lumi_vm_reset_access access = {&bus, c, reset_commit, reset_power, reset_clear};

    if (c->status == LUMI_KEYS_OK)
        lumi_vm_reset_core(&access, LUMI_VM_OBJECT);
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
    uint8_t *custom;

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
    custom = (uint8_t *)&vm->custom;
    for (i = 0; i < sizeof vm->custom; ++i)
        custom[i] = 0;
}

int lumi_vm_reset(lumi_vm *vm, const lumi_vm_env *env)
{
    lumi_vm_call c;

    if (!lumi_vm_begin(&c, vm, env))
        return LUMI_KEYS_INVALID;
    lumi_vm_reset_program(&c);
    return c.status;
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

/* What the VM did at a handler's end (lumi_vm.c, run()'s done): the error logged with a host
 * in charge, then the display committed. */
void lumi_native_after(lumi_vm_call *c)
{
    if (c->status != LUMI_KEYS_OK)
        return;
    if (c->vm->custom.fault != 0 && c->vm->api != 0)
        lumi_vm_log(c, DIVISION_BY_ZERO);
    lumi_vm_commit(c);
}

/* The event at the queue's head (stock 0x0802D576): taken off, then its handler run, if the
 * program has one; 1 when it had. */
static int deliver(lumi_vm_call *c)
{
    lumi_vm *vm = c->vm;
    uint8_t *context = at(vm, VM_C);
    const uint8_t *entry = at(vm, VM_EVENTS + 16 * context[CTX_HEAD]);
    uint32_t id = entry[12], a = get_le(entry, 4), b = get_le(entry + 4, 4), d = get_le(entry + 8, 4);
    int button = id == 4 && (a & 0x80000000u) == 0, key = id >= 9 && id <= 12;

    /* Buttons: the power button (a < 0) has no handler in the program, so its flag keeps its
     * value; the others are handleButtonDown/Up. Keys: keyStrike, keyPress, keyMove, keyLift.
     * The program has no other handler. */
    if (button)
        *at(vm, VM_BUTTON_DONE) = 1;
    if (context[CTX_COUNT] != 0)
        context[CTX_COUNT] = (uint8_t)(context[CTX_COUNT] - 1);
    context[CTX_HEAD] = (uint8_t)((context[CTX_HEAD] + 1) & 0x7F);
    if (button)
        lumi_custom_button(c, a, b != 0);
    else if (key)
        lumi_custom_key(c, id, a, b, d);
    else
        return 0;
    lumi_native_after(c);
    return 1;
}

/* Stock 0x0802D624 without the program: its memory cleared (the program's state), the key
 * handler and the config made ready for it, then its initialise run. */
static void initialise(lumi_vm_call *c)
{
    lumi_vm *vm = c->vm;
    lumi_config_env env;
    uint8_t *custom = (uint8_t *)&vm->custom;
    unsigned int i;

    for (i = 0; i < sizeof vm->custom; ++i)
        custom[i] = 0;
    put32(at(vm, LUMI_VM_OBJECT + OBJ_HEAP), NATIVE_HEAP);
    c->env->keys->config.key_handler = LUMI_KEYS_HANDLER_LITTLEFOOT;
    vm->scale_leds = 0;
    lumi_config_table_clear_flags(&c->env->config->table);
    lumi_vm_config_env(c, &env);
    lumi_vm_result(c, lumi_config_set_cluster(c->env->config, &env, c->env->topology, 0x21, 0));
    if (c->status != LUMI_KEYS_OK)
        return;
    if (vm->api != 0) {
        c->env->config->sync = 1;
        c->env->config->sync_index = 0;
        c->env->config->sync_due = c->env->tick + 100;
    }
    *at(vm, VM_POWER_DONE) = 0;
    *at(vm, VM_BUTTON_DONE) = 0;
    *at(vm, VM_INIT) = 0;
    lumi_custom_initialise(c);
    lumi_native_after(c);
}

/* From the task's top (stock 0x0802D542): initialise, else the queued events' handlers until
 * one runs, else repaint. Events follow one another without the timer check. A handler runs
 * to its end: there is no run left to go on with. */
static int pass(lumi_vm_call *c)
{
    lumi_vm *vm = c->vm;

    if (timer(c) > 0x14) {
        LUMI_DIAG_DROP(LUMI_DIAG_VM_BUDGET);
        LUMI_DIAG_SCHED_COUNT(vm_stops);
        return EXIT;
    }
    if (*at(vm, VM_INIT) != 0) {
        initialise(c);
        return TOP;
    }
    while (c->status == LUMI_KEYS_OK) {
        if (*at(vm, VM_C + CTX_COUNT) == 0) {
            vm->repaint = (uint8_t)(vm->repaint + 1);
            if (vm->repaint != 2)
                return EXIT;
            lumi_custom_repaint(c);
            lumi_native_after(c);
            return TOP;
        }
        if (deliver(c))
            return TOP;
    }
    return EXIT;
}

int lumi_native_key(lumi_vm_call *c, uint32_t id, uint32_t key, uint32_t b, uint32_t d)
{
    lumi_vm *vm = c->vm;

    /* Straight to the program only when the queue would deliver the key next: the program
     * running, initialised, and no event waiting before it. */
    if (c->status != LUMI_KEYS_OK || *at(vm, VM_ENABLED) == 0 || *at(vm, VM_INIT) != 0 ||
        *at(vm, VM_C + CTX_COUNT) != 0)
        return 0;
    lumi_custom_key(c, id, key, b, d);
    if (c->status != LUMI_KEYS_OK)
        return 1;
    if (vm->custom.fault != 0 && vm->api != 0)
        lumi_vm_log(c, DIVISION_BY_ZERO);
    /* Of the keys' handlers only keyStrike draws (a settings page's key). */
    if (id == 9)
        lumi_vm_commit(c);
    return 1;
}

/* The program's stored copy, through stock's {header, length} view of its entry: read as
 * lumi_vm.c's view_read() reads IN_STORE. */
typedef struct {
    lumi_vm_call *c;
    const lumi_store_record *record;
} stored_view;

static uint32_t stored_word(void *context, uint32_t view, unsigned int field)
{
    const stored_view *s = context;

    (void)view;
    return field == 0 ? s->record->data.address : s->record->length;
}

/* The store's halfword as stock's ldrh reads it, at any alignment. */
typedef struct __attribute__((packed)) { uint16_t value; } unaligned16;

static uint32_t stored_read(void *context, uint32_t view, uint32_t address, unsigned int size)
{
    const stored_view *s = context;
    lumi_vm_call *c = s->c;
    const lumi_store_bus *store;
    uint32_t mask = size == 1 ? 0xFFu : 0xFFFFu, k = address - LUMI_STORE_BASE;

    (void)view;
    if (c->status != LUMI_KEYS_OK)
        return 0;
    if (s->record->data.buffer != NULL) /* a lookup's record points at flash */
        return (uint32_t)lumi_vm_unsupported(c);
    if (c->store_flash != NULL && k <= LUMI_STORE_SIZE - size)
        return size == 1 ? c->store_flash[k] : ((const volatile unaligned16 *)(c->store_flash + k))->value;
    store = c->env->store->bus;
    return store->read(store->context, address, size) & mask;
}

static void stored_write(void *context, uint32_t address, unsigned int size, uint32_t value)
{
    const stored_view *s = context;

    lumi_vm_set(s->c, address, value, size);
}

static int stored_running(void *context)
{
    const stored_view *s = context;

    return s->c->status == LUMI_KEYS_OK;
}

static int stored_valid(lumi_vm_call *c, const lumi_store_record *record)
{
    stored_view context = {c, record};
    const lumi_vm_program_access access = {&context, stored_word, stored_read, stored_write, stored_running};

    return lumi_vm_program_valid_core(&access, 0);
}

static const char program_name[] = "littlefoot_v1";

/* The end of a load: the config saved into the old slot, then the slot's loaded (stock
 * 0x0802C768 with the UI refresh), repaired and announced. */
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

/* The VM's load() as it ends with a program copied in afresh after a reset: the program
 * unprepared, enabled. */
static void load(lumi_vm_call *c)
{
    if (c->status != LUMI_KEYS_OK)
        return;
    put32(at(c->vm, LUMI_VM_OBJECT + OBJ_HEAP), 0);
    *at(c->vm, VM_ENABLED) = 1;
}

/* Stock 0x0802D2E4's Block Config slot, with no program to load: a stored program with a valid
 * checksum (the owner's custom program, saved under c1.4.0) keeps a slot in 1..9 (else 1) and
 * stays stored; an invalid one is deleted; without a valid one, slot 0, which ROLI's built-in
 * program had. */
void lumi_vm_load_program(lumi_vm_call *c)
{
    lumi_store *store = c->env->store;
    lumi_store_record *record;

    lumi_vm_reset_program(c);
    if (c->status != LUMI_KEYS_OK)
        return;
    record = lumi_store_find_name(store, program_name);
    if (record != NULL && (record->data.address != 0 || record->data.buffer != NULL)) {
        if (stored_valid(c, record)) {
            load(c);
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
    load(c);
    if (get8(c, VM_SLOT) != 0)
        use_block(c, 0);
}

/* Stock 0x0802D05C up to the store: only a dirty program, the flag cleared first. There is no
 * program in memory to store: the stored one, if any, stays as it is. */
void lumi_vm_save_program(lumi_vm_call *c)
{
    if (c->status != LUMI_KEYS_OK || get8(c, VM_DIRTY) == 0)
        return;
    set8(c, VM_DIRTY, 0);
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

/* Stock 0x0802E008, every 32nd call: each gliding channel's bend a step on, sent as it is
 * (0x0802AD28), not through its bend record. */
static __attribute__((noinline)) void glide_channel(lumi_vm_call *c, lumi_midi_out *out, uint32_t channel)
{
    lumi_midi_out_bend *bend = &out->bend[channel];
    uint32_t value;
    float f;

    /* Fixed (F10): the last step, after which less than a step remains, ends on the target;
     * stock's does only when exactly a step remained. */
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
        c->vm->glide_divider = 32;
    for (channel = 0; channel < 16; ++channel) {
        if (out->bend[channel].counter <= 31)
            continue;
        if (c->status != LUMI_KEYS_OK)
            return;
        glide_channel(c, out, channel);
    }
}

/* Stock 0x0802D6E8: 5 s after the last change, with a host in charge and no Block Config save
 * asked for, the program "saved" and, unless it was dirty, loaded again; then the glide
 * divider. */
static void leave(lumi_vm_call *c)
{
    lumi_vm *vm = c->vm;
    uint32_t dirty, divider;

    if (c->status != LUMI_KEYS_OK)
        return;
    if (get_le(at(vm, VM_CHANGED), 4) + 5000 < c->env->tick && *at(vm, VM_SAVE_BLOCK) == 0 && vm->api != 0) {
        dirty = *at(vm, VM_DIRTY);
        vm->api = 0;
        lumi_vm_save_program(c);
        if (dirty == 0)
            lumi_vm_load_program(c);
        if (c->status != LUMI_KEYS_OK)
            return;
    }
    divider = (vm->glide_divider - 1u) & 0xFF;
    if (divider == 0)
        glide(c);
    else
        vm->glide_divider = (uint8_t)divider;
}

#ifdef LUMI_DEVICE
/* The glide flush alone, after an idle pass: the call's status. */
static __attribute__((noinline)) int glide_task(lumi_vm *vm, const lumi_vm_env *env)
{
    lumi_vm_call c;

    if (!lumi_vm_begin(&c, vm, env))
        return LUMI_KEYS_INVALID;
    glide(&c);
    return c.status;
}

/* The task's pass with nothing for the program, which is nearly always: the paint count's
 * step, the autosave and the glide divider, where they live. Any other state is left to the
 * general pass, with nothing touched. The status of the task, or -1 when the pass is not idle. */
static inline __attribute__((always_inline)) int idle_pass(lumi_vm *vm, const lumi_vm_env *env)
{
    uint32_t divider;

    if (get_le(at(vm, VM_CHANGED), 4) + 5000 < env->tick && *at(vm, VM_SAVE_BLOCK) == 0 && vm->api != 0)
        return -1;
    divider = (vm->glide_divider - 1u) & 0xFF;
    if (*at(vm, VM_ENABLED) != 0) {
        if (*at(vm, VM_INIT) != 0 || *at(vm, VM_C + CTX_COUNT) != 0 || (uint8_t)(vm->repaint + 1) == 2)
            return -1;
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
    if (*at(vm, VM_ENABLED) != 0)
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
typedef int lumi_native_unused;
#endif
