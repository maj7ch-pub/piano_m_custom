#include "lumi_frame.h"
#include "lumi_vm_core.h"

#include <stddef.h>

typedef struct {
    lumi_vm_call call;
    const lumi_frame_binding *binding;
} frame_call;

static void emit(void *context, const lumi_keys_event *event)
{
    frame_call *frame = context;
    lumi_vm_call *c = &frame->call;
    const lumi_vm_env *env = c->env;
    uint8_t channel = event->midi[0] & 15;
    int status = LUMI_KEYS_OK;

    switch (event->kind) {
    case LUMI_KEYS_NOTE_ON:
    case LUMI_KEYS_NOTE_OFF:
        lumi_vm_note(c, event->midi[0] & 0xF0u, channel, event->midi[1], event->midi[2]);
        status = c->status;
        break;
    case LUMI_KEYS_PITCH_BEND:
        status = lumi_midi_out_pitch_bend(env->out, lumi_vm_route(c), channel,
                                          (uint16_t)(event->midi[1] | event->midi[2] << 7));
        break;
    case LUMI_KEYS_POLY_PRESSURE:
        status = lumi_midi_out_poly_pressure(env->out, lumi_vm_route(c), channel, event->midi[1], event->midi[2]);
        break;
    case LUMI_KEYS_CHANNEL_PRESSURE:
        status = lumi_midi_out_send_two(env->out, lumi_vm_route(c), event->midi[0], event->midi[1]);
        break;
    default:
        if (event->kind < LUMI_KEYS_KEY_STRIKE || event->kind > LUMI_KEYS_KEY_LIFT) {
            status = LUMI_KEYS_UNSUPPORTED;
            break;
        }
#if LUMI_NATIVE_FRAME_RATE
        /* c2.2.0: the program's handler in the frame, when the queue holds nothing before
         * it (the scheduler's tasks do not preempt one another). */
        if (lumi_native_key(c, 9u + event->kind - LUMI_KEYS_KEY_STRIKE, event->key, event->value[0],
                            event->value[1])) {
            status = c->status;
            break;
        }
#endif
        status = lumi_vm_queue(c->vm, 9u + event->kind - LUMI_KEYS_KEY_STRIKE, event->key,
                                 event->value[0], event->value[1]);
        break;
    }
    if (status != LUMI_KEYS_OK) {
        frame->binding->stop(status);
        for (;;)
            ;
    }
}

int lumi_frame_keys(void *context, lumi_consumer *consumer)
{
    const lumi_frame_binding *binding = context;
    lumi_keys_config config;
    frame_call frame;
    lumi_keys_report report;
    lumi_keys_sink sink = {&frame, emit};
    int status;

    if (binding == NULL || consumer == NULL || binding->board_variant == NULL || binding->stop == NULL ||
        !lumi_vm_begin(&frame.call, binding->vm, binding->env))
        return LUMI_KEYS_INVALID;
    frame.binding = binding;
    config = binding->env->keys->config;
    config.board_variant = *binding->board_variant;
    if ((status = lumi_store_keys_config_live(&binding->env->config->table, &config)) != LUMI_KEYS_OK)
        return status;
    binding->env->keys->config = config;
    report.packet = &consumer->packet;
    report.frames = &consumer->frames;
    report.send = &consumer->send;
    report.api = &binding->vm->api;
    report.suppress = binding->env->topology->image + LUMI_TOPOLOGY_RECORD + 0x1A;
    return lumi_keys_run_pairs(binding->env->keys, consumer->pairs, &report, &sink);
}

int lumi_frame_send(void *context, const uint8_t *message, uint16_t length)
{
    const lumi_frame_binding *binding = context;
    lumi_vm_call call;
    uint8_t bytes[LUMI_PACKET_LARGE_SIZE];
    unsigned int i;

    if (binding == NULL || message == NULL || length > sizeof bytes ||
        !lumi_vm_begin(&call, binding->vm, binding->env))
        return LUMI_KEYS_INVALID;
    for (i = 0; i < length; ++i)
        bytes[i] = message[i];
    return lumi_midi_out_route(binding->env->out, lumi_vm_route(&call), bytes, length);
}
