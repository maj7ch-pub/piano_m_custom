/* Offline bindings to stock INPUT data only, never replacement defaults. */
#include "lumi_construct_shared.h"
#include "lumi_lighting.h"
#include "lumi_vm_shared.h"

typedef struct {
    const lumi_construct_native_env *native;
    lumi_address_bus bus;
    lumi_config_shared_env config;
} fixture;

static uint32_t read_bus(void *context, uint32_t at, unsigned int size)
{
    const fixture *f = context;
    const lumi_construct_env *body = f->native->body;
    return body->read(body->context, at, size);
}

static void write_bus(void *context, uint32_t at, unsigned int size, uint32_t value)
{
    const fixture *f = context;
    const lumi_construct_env *body = f->native->body;
    body->write(body->context, at, size, value);
}

static uint32_t store(void *context)
{
    const fixture *f = context;
    return lumi_construct_native_call((void *)f->native, LUMI_CONSTRUCT_STORE, 0, 0, 0);
}

static uint32_t config(void *context)
{
    const fixture *f = context;
    return lumi_config_shared_singleton(&f->config);
}

static void ui(void *context)
{
    const fixture *f = context;
    (void)lumi_lighting_ui_shared(&f->config);
}

static void trap(void *context)
{
    (void)context;
    for (;;) { }
}

int construct_loader_fixture(const lumi_construct_native_env *input)
{
    const lumi_construct_shared_env env = {input, 0x080300ACu, 0x08030F71u, 0x08031B6Eu,
        0x145B, 0x08030F5Du, input->body->store_signature, 0x08022889u, 0, trap};
    return lumi_construct_with_shared(&env);
}

uint32_t construct_loader_call_fixture(const lumi_construct_native_env *input,
                                       lumi_construct_call role, uint32_t a, uint32_t b, uint32_t c)
{
    fixture f;
    lumi_store_shared_env shared_store;
    lumi_vm_loader_shared_env loader;
    f.native = input;
    f.bus = (lumi_address_bus){&f, read_bus, write_bus};
    f.config = (lumi_config_shared_env){&f.bus, 0x080300ACu};
    shared_store = (lumi_store_shared_env){&f.bus, &f, store, config, ui, trap, input->store_tag,
        input->store_empty_name, 0x08030F5Du, input->body->store_signature, 0x08022889u};
    loader = (lumi_vm_loader_shared_env){&f.config, &shared_store, 0x08030F71u, 0x08031B6Eu, 0x145B};
    (void)b;
    (void)c;
    if (role == LUMI_CONSTRUCT_PROGRAM_LOAD)
        return (uint32_t)lumi_vm_load_program_shared(&loader, a);
    if (role == LUMI_CONSTRUCT_UI) {
        ui(&f);
        return 0;
    }
    return lumi_construct_native_call((void *)input, role, a, b, c);
}
