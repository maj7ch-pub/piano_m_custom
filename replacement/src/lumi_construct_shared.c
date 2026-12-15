/* TEST ONLY: oracle. Stock's start-up constructor through the address map, or
 * one of its callees: not in the image (build_application.py's ORACLE).
 * scripts/construct_direct_differential.py checks lumi_application_construct.c
 * against it. */
#include "lumi_construct_shared.h"
#include "lumi_lighting.h"
#include "lumi_vm_shared.h"

#include <stddef.h>

typedef struct {
    const lumi_construct_shared_env *input;
    lumi_address_bus bus;
    lumi_construct_env body;
    lumi_construct_native_env native;
    lumi_config_shared_env config;
    lumi_store_shared_env store;
    lumi_vm_loader_shared_env loader;
} bridge;

static uint32_t read_bus(void *context, uint32_t at, unsigned int size)
{
    const bridge *b = context;
    const lumi_construct_env *body = b->input->native->body;
    return body->read(body->context, at, size);
}

static void write_bus(void *context, uint32_t at, unsigned int size, uint32_t value)
{
    const bridge *b = context;
    const lumi_construct_env *body = b->input->native->body;
    body->write(body->context, at, size, value);
}

static uint32_t store_singleton(void *context)
{
    bridge *b = context;
    return lumi_construct_native_call(&b->native, LUMI_CONSTRUCT_STORE, 0, 0, 0);
}

static uint32_t config_singleton(void *context)
{
    const bridge *b = context;
    return lumi_config_shared_singleton(&b->config);
}

static void ui(void *context)
{
    const bridge *b = context;
    (void)lumi_lighting_ui_shared(&b->config);
}

static void trap(void *context)
{
    const bridge *b = context;
    b->input->trap(b->input->trap_context);
}

static uint32_t service(void *context, lumi_construct_call role, uint32_t a, uint32_t c, uint32_t d)
{
    const bridge *b = context;
    (void)c;
    (void)d;
    if (role == LUMI_CONSTRUCT_PROGRAM_LOAD)
        (void)lumi_vm_load_program_shared(&b->loader, a);
    else if (role == LUMI_CONSTRUCT_UI)
        ui(context);
    return 0;
}

int lumi_construct_with_shared(const lumi_construct_shared_env *env)
{
    bridge b;
    if (env == NULL || env->native == NULL || env->native->body == NULL ||
        env->native->body->read == NULL || env->native->body->write == NULL ||
        env->native->body->natives == NULL || env->native->body->driver_vtables == NULL ||
        env->trap == NULL)
        return LUMI_KEYS_INVALID;
    b.input = env;
    b.bus = (lumi_address_bus){&b, read_bus, write_bus};
    b.body = *env->native->body;
    b.body.context = &b;
    b.body.read = read_bus;
    b.body.write = write_bus;
    b.body.call = service;
    b.native = *env->native;
    b.native.body = &b.body;
    b.config = (lumi_config_shared_env){&b.bus, env->config_defaults};
    b.store = (lumi_store_shared_env){&b.bus, &b, store_singleton, config_singleton, ui, trap,
                                   env->native->store_tag, env->native->store_empty_name,
                                   env->block_name, env->bfs_name, env->program_method};
    b.loader = (lumi_vm_loader_shared_env){&b.config, &b.store, env->program_name,
                                         env->default_program, env->default_capacity};
    return lumi_construct_with_native(&b.native);
}
