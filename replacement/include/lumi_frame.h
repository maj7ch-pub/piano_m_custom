/* The consumer's real two-pass key hook, on the same typed objects that the VM
 * and output modules use. No new initializers and no deferred event replay.
 * This does not by itself supply the constructor-to-typed-state address map. */
#ifndef LUMI_FRAME_H
#define LUMI_FRAME_H

#include "lumi_consumer.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    lumi_vm *vm;
    const lumi_vm_env *env;
    const uint8_t *board_variant;
    /* Required terminal handler for a native output-domain refusal. It must
     * not return; a returning test/diagnostic hook is followed by a spin. */
    void (*stop)(int status);
} lumi_frame_binding;

/* Install these directly as lumi_consumer_hooks.frame/send with the binding
 * as context. Caller refreshes the env's ms tick and route inputs at task
 * entry. Config and route settings are read from the shared typed objects.
 * A key numeric failure keeps prefix state and effects; invalid bindings
 * refuse before effects. Assumes no config/engine mutation from interrupts
 * or synchronous senders. Sensor pairs must be consumer->pairs, not aliases
 * into engine state. The report uses VM api and topology's live suppress byte. */
int lumi_frame_keys(void *context, lumi_consumer *consumer);
int lumi_frame_send(void *context, const uint8_t *message, uint16_t length);

#ifdef __cplusplus
}
#endif
#endif
