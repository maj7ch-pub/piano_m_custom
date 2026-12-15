#include "lumi_live.h"
#include "lumi_vm_core.h"

#include <stddef.h>

/* A view has call duration, including nested synchronous callbacks. It never
 * owns module state. A nested USB input obtains a fresh view of the same state.
 */
typedef struct {
    lumi_vm_env vm;
    lumi_midi_in_env in;
    lumi_midi_out_config route;
    lumi_midi_out_inputs inputs;
} live_view;

static void refuse(const lumi_live_binding *b, int status)
{
    if (b != NULL && b->stop != NULL)
        b->stop(status);
    for (;;)
        ;
}

static int32_t read_input(void *context, lumi_midi_out_input input)
{
    const lumi_live_binding *b = context;
    uint8_t active;
    uint32_t id;
    int status;

    switch (input) {
    case LUMI_MIDI_OUT_USB_ACTIVE:
        status = lumi_live_usb_active(context, &active);
        if (status != LUMI_KEYS_OK)
            refuse(b, status);
        return active;
    case LUMI_MIDI_OUT_MASTER:
        return lumi_topology_master(b->env->topology);
    case LUMI_MIDI_OUT_USB_CHANNELS:
        return lumi_topology_record(b->env->topology, 0)[LUMI_TOPOLOGY_RANGE];
    case LUMI_MIDI_OUT_SLIDE_CC: id = 6; break;
    case LUMI_MIDI_OUT_OCTAVE: id = 4; break;
    case LUMI_MIDI_OUT_TRANSPOSE: id = 5; break;
    case LUMI_MIDI_OUT_TOPOLOGY_OCTAVE: id = 8; break;
    default:
        refuse(b, LUMI_KEYS_INVALID);
        return 0;
    }
    return lumi_config_table_value(&b->env->config->table, id);
}

#ifdef LUMI_DEVICE
/* On the device the sources are const and every caller passes the service's
 * tick, so one view is built on first use and only its tick changes. */
static live_view shared_view;
static const lumi_live_binding *shared_for;
#endif

static __attribute__((noinline)) const live_view *build_view(const lumi_live_binding *b, uint32_t tick,
                                                              live_view *v)
{
    lumi_vm_call call;
    const lumi_vm_env *env;
    const lumi_midi_in_env *in;

#ifdef LUMI_DEVICE
    v = &shared_view;
#endif
    if (b == NULL || b->service == NULL || !lumi_vm_begin(&call, b->vm, b->env))
        return NULL;
    env = b->env;
    in = env->in_env;
    /* Refuse a split typed binding, rather than parse into a second copy of
     * the config, clock or transport state and reconcile it afterwards. */
    if (in->out != env->out || in->topology != env->topology || in->table != &env->config->table ||
        in->clock == NULL || in->route == NULL || in->hooks == NULL)
        return NULL;
    v->vm = *env;
    v->in = *in;
    v->route = *env->route;
    v->inputs = (lumi_midi_out_inputs){(void *)b, read_input};
    v->route.inputs = &v->inputs;
    v->vm.tick = v->in.tick = tick;
    v->vm.in_env = &v->in;
    v->vm.route = v->in.route = &v->route;
#ifdef LUMI_DEVICE
    shared_for = b;
#endif
    return v;
}

static inline __attribute__((always_inline)) const live_view *view(const lumi_live_binding *b, uint32_t tick, live_view *v)
{
#ifdef LUMI_DEVICE
    if (b != NULL && b == shared_for) {
        shared_view.vm.tick = shared_view.in.tick = tick;
        return &shared_view;
    }
#endif
    return build_view(b, tick, v);
}

int lumi_live_usb(void *context)
{
    const lumi_live_binding *b = context;

    if (b == NULL)
        return LUMI_KEYS_INVALID;
    return lumi_usb_service(b->usb, b->usb_env);
}

int lumi_live_nordic(void *context, uint32_t tick)
{
    const lumi_live_binding *b = context;
    live_view store;
    const live_view *v;

    if ((v = view(b, tick, &store)) == NULL)
        return LUMI_KEYS_INVALID;
    return lumi_midi_in_nordic(v->vm.in, b->nordic_input, &v->in);
}

int lumi_live_usb_input(void *context, lumi_queue *ring)
{
    const lumi_live_binding *b = context;
    live_view store;
    const live_view *v;

    if (b == NULL || b->service == NULL || (v = view(b, b->service->tick, &store)) == NULL)
        return LUMI_KEYS_INVALID;
    return lumi_midi_in_usb(v->vm.in, ring, &v->in);
}

int lumi_live_vm(void *context, uint32_t tick)
{
    const lumi_live_binding *b = context;
    live_view store;
    const live_view *v;

    if ((v = view(b, tick, &store)) == NULL)
        return LUMI_KEYS_INVALID;
    return lumi_vm_task(b->vm, &v->vm);
}

int lumi_live_frame(void *context, lumi_consumer *consumer)
{
    const lumi_live_binding *b = context;
    lumi_frame_binding frame;
    live_view store;
    const live_view *v;

    if (b == NULL || b->service == NULL || (v = view(b, b->service->tick, &store)) == NULL)
        return LUMI_KEYS_INVALID;
    frame = (lumi_frame_binding){b->vm, &v->vm, b->board_variant, b->stop};
    return lumi_frame_keys(&frame, consumer);
}

int lumi_live_send(void *context, const uint8_t *message, uint16_t length)
{
    const lumi_live_binding *b = context;
    lumi_frame_binding frame;
    live_view store;
    const live_view *v;

    if (b == NULL || b->service == NULL || (v = view(b, b->service->tick, &store)) == NULL)
        return LUMI_KEYS_INVALID;
    frame = (lumi_frame_binding){b->vm, &v->vm, b->board_variant, b->stop};
    return lumi_frame_send(&frame, message, length);
}

int lumi_live_usb_active(void *context, uint8_t *active)
{
    const lumi_live_binding *b = context;

    if (b == NULL || b->usb_env == NULL)
        return LUMI_KEYS_INVALID;
    return lumi_usb_active(b->usb, b->usb_env->bus, active);
}

int lumi_live_packet(const lumi_live_binding *b, const uint8_t *message, uint16_t length)
{
    live_view store;
    const live_view *v;
    uintptr_t at, start;
    uint32_t readable = length;

    if (b == NULL || b->service == NULL || message == NULL || (v = view(b, b->service->tick, &store)) == NULL)
        return LUMI_KEYS_INVALID;
    at = (uintptr_t)message;
    start = (uintptr_t)v->vm.in->buffer;
    if (at >= start && at - start < sizeof v->vm.in->buffer)
        readable = (uint32_t)(sizeof v->vm.in->buffer - (at - start));
    return lumi_vm_packet(b->vm, &v->vm, message, length, readable);
}

int lumi_live_event(void *context, uint32_t id, uint32_t a, uint32_t b, uint32_t c)
{
    const lumi_live_binding *binding = context;

    if (binding == NULL)
        return LUMI_KEYS_INVALID;
    return lumi_vm_queue(binding->vm, id, a, b, c);
}

int lumi_live_factory_reset(void *context)
{
    const lumi_live_binding *b = context;
    live_view store;
    const live_view *v;
    lumi_vm_call call;

    if (b == NULL || b->service == NULL || (v = view(b, b->service->tick, &store)) == NULL ||
        !lumi_vm_begin(&call, b->vm, &v->vm))
        return LUMI_KEYS_INVALID;
    lumi_vm_factory_reset(&call);
    return call.status;
}

int lumi_live_overlay(void *context)
{
    const lumi_live_binding *b = context;

    return b == NULL ? LUMI_KEYS_INVALID : lumi_lighting_overlay(b->lighting);
}

int lumi_live_button(const lumi_live_binding *b, uint32_t button, uint32_t down)
{
    lumi_buttons_env env;
    const lumi_buttons_hooks hooks = {(void *)b, lumi_live_event, lumi_live_factory_reset, lumi_live_overlay};

    if (b == NULL || b->service == NULL || b->env == NULL || b->env->in == NULL || b->consumer == NULL)
        return LUMI_KEYS_INVALID;
    env = (lumi_buttons_env){b->consumer->button_down, b->consumer->button_changed,
                            &b->env->in->activity, b->service->tick, &hooks};
    return lumi_buttons_edge(b->buttons, &env, button, down);
}

int lumi_live_ui(const lumi_live_binding *b)
{
    lumi_lighting_env env;

    if (b == NULL || b->service == NULL || b->env == NULL || b->env->config == NULL ||
        b->env->in == NULL || b->usb == NULL)
        return LUMI_KEYS_INVALID;
    /* UI reads only these fields, not task 4's inherited s16 or render inputs. */
    env = (lumi_lighting_env){.config = &b->env->config->table, .tick = b->service->tick,
                              .usb_state = b->usb->state, .usb_mode = b->env->in->usb_mode,
                              .usb_cluster = b->env->in->usb_cluster};
    return lumi_lighting_ui(b->lighting, &env);
}

int lumi_live_save(const lumi_live_binding *b)
{
    live_view store;
    const live_view *v;
    lumi_vm_call call;
    unsigned int i, slot;
    int status;

    if (b == NULL || b->service == NULL || b->leds == NULL || b->leds_env == NULL ||
        (v = view(b, b->service->tick, &store)) == NULL || !lumi_vm_begin(&call, b->vm, &v->vm) ||
        v->vm.store->bus == NULL || v->vm.store->bus->read == NULL ||
        v->vm.store->bus->write == NULL || v->vm.store->bus->trap == NULL)
        return LUMI_KEYS_INVALID;
    for (i = 0; i < LUMI_LEDS_KEYS; ++i) {
        status = lumi_leds_key(b->leds, b->leds_env, (uint8_t)i, 0);
        if (status != LUMI_KEYS_OK)
            return status;
    }
    if ((status = lumi_leds_step(b->leds, b->leds_env)) != LUMI_KEYS_OK)
        return status;
    while (*(const volatile uint8_t *)(b->leds->block + LUMI_LEDS_LATCHED) == 0) {
        if ((status = lumi_leds_task(b->leds, b->leds_env)) != LUMI_KEYS_OK)
            return status;
    }
    /* State has never been copied out, so the drain's interrupts are seen.
     * Stock's save reads no ms tick, and neither does anything below. */
    lumi_vm_save_program(&call);
    if (call.status != LUMI_KEYS_OK)
        return call.status;
    slot = lumi_vm_get(&call, VM_SLOT, 1);
    if (call.status != LUMI_KEYS_OK)
        return call.status;
    lumi_store_save_block(v->vm.store, &v->vm.config->table, slot);
    return LUMI_KEYS_OK;
}

void lumi_live_packet_hook(void *context, const uint8_t *message, uint16_t length)
{
    int status = lumi_live_packet(context, message, length);
    if (status != LUMI_KEYS_OK)
        refuse(context, status);
}

void lumi_live_button_hook(void *context, uint32_t button, uint32_t down)
{
    int status = lumi_live_button(context, button, down);
    if (status != LUMI_KEYS_OK)
        refuse(context, status);
}

void lumi_live_save_hook(void *context)
{
    int status = lumi_live_save(context);
    if (status != LUMI_KEYS_OK)
        refuse(context, status);
}

void lumi_live_ui_hook(void *context)
{
    int status = lumi_live_ui(context);
    if (status != LUMI_KEYS_OK)
        refuse(context, status);
}
