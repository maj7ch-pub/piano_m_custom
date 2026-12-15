/* Native low-level callees for lumi_construct, retaining stock's address-bus
 * layout rather than replacing dirty-RAM objects by zero-initialised structs.
 * PROGRAM_LOAD and UI still require the caller's explicit services. This is
 * not yet the shared-state bridge to lumi_vm/lumi_lighting or full firmware.
 */
#ifndef LUMI_CONSTRUCT_NATIVE_H
#define LUMI_CONSTRUCT_NATIVE_H

#include "lumi_construct.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* read/write: the shared address bus; call: PROGRAM_LOAD/UI services ONLY.
     * Image bindings are inherited unchanged. No fallback to vendor code.
     */
    const lumi_construct_env *body;
    uint32_t store_vtable;
    uint32_t store_tag;        /* source-built "NUL", read as halfword + byte */
    uint32_t store_empty_name; /* source-built empty string */
    uint32_t side0, side1;     /* the 24 decoded floats on each side */
} lumi_construct_native_env;

/* Run the complete body with ten native callee roles. Missing environment,
 * bus, service or body tables: LUMI_KEYS_INVALID, without effects.
 */
int lumi_construct_with_native(const lumi_construct_native_env *env);

/* The role dispatcher, also usable in a larger application address-bus map.
 * context is a valid lumi_construct_native_env; arguments follow lumi_construct.
 * Non-value roles return 0. Invalid roles return 0 without effects.
 */
uint32_t lumi_construct_native_call(void *context, lumi_construct_call role,
                                    uint32_t a, uint32_t b, uint32_t c);

#ifdef __cplusplus
}
#endif
#endif
