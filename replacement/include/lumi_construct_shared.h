/* Complete native constructor callees on one live address bus. */
#ifndef LUMI_CONSTRUCT_SHARED_H
#define LUMI_CONSTRUCT_SHARED_H

#include "lumi_construct_native.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* Body read/write and all existing pointer bindings are retained. Its call
     * member is replaced by real native loader/UI services, never invoked. */
    const lumi_construct_native_env *native;
    uint32_t config_defaults;
    uint32_t program_name, default_program, default_capacity;
    uint32_t block_name, bfs_name, program_method;
    void *trap_context;
    void (*trap)(void *context);
} lumi_construct_shared_env;

/* No aggregate initializers for application state or delayed copy-back.
 * All data/function identities are caller-bound, not proprietary defaults.
 * Missing env, bus, tables or trap: INVALID with no effects. */
int lumi_construct_with_shared(const lumi_construct_shared_env *env);

#ifdef __cplusplus
}
#endif
#endif
