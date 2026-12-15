/* Test-only wiring: the loader is a Python stop, the UI is the real shared
 * C implementation. The defaults binding names the local stock INPUT data,
 * not a dependency or fallback in replacement production code. */
#include "lumi_construct_native.h"
#include "lumi_lighting.h"

typedef struct {
    const lumi_construct_env *body;
    lumi_address_bus bus;
} bridge;

static uint32_t read_bus(void *context, uint32_t at, unsigned int size)
{
    const bridge *b = context;
    return b->body->read(b->body->context, at, size);
}

static void write_bus(void *context, uint32_t at, unsigned int size, uint32_t value)
{
    const bridge *b = context;
    b->body->write(b->body->context, at, size, value);
}

static uint32_t service(void *context, lumi_construct_call role, uint32_t a, uint32_t c, uint32_t d)
{
    const bridge *b = context;
    if (role == LUMI_CONSTRUCT_UI) {
        const lumi_config_shared_env env = {&b->bus, 0x080300ACu};
        (void)lumi_lighting_ui_shared(&env);
        return 0;
    }
    return b->body->call(b->body->context, role, a, c, d);
}

static void bind(bridge *b, lumi_construct_env *body, lumi_construct_native_env *native,
                 const lumi_construct_native_env *input)
{
    b->body = input->body;
    b->bus.context = b;
    b->bus.read = read_bus;
    b->bus.write = write_bus;
    *body = *input->body;
    body->context = b;
    body->read = read_bus;
    body->write = write_bus;
    body->call = service;
    *native = *input;
    native->body = body;
}

int construct_ui_fixture(const lumi_construct_native_env *input)
{
    bridge b;
    lumi_construct_env body;
    lumi_construct_native_env native;
    bind(&b, &body, &native, input);
    return lumi_construct_with_native(&native);
}

uint32_t construct_ui_call_fixture(const lumi_construct_native_env *input, lumi_construct_call role,
                                   uint32_t a, uint32_t c, uint32_t d)
{
    bridge b;
    lumi_construct_env body;
    lumi_construct_native_env native;
    bind(&b, &body, &native, input);
    return lumi_construct_native_call(&native, role, a, c, d);
}
