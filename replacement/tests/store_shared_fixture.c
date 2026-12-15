/* Offline adapter: singleton, config lookup and UI execute native code. The
 * image addresses below bind TEST INPUT data only, never production fallback. */
#include "lumi_store_shared.h"
#include "lumi_construct_native.h"
#include "lumi_config_shared.h"
#include "lumi_lighting.h"

typedef struct {
    const lumi_construct_native_env *input;
    lumi_address_bus bus;
} bridge;

static uint32_t store(void *context)
{
    bridge *b = context;
    return lumi_construct_native_call((void *)b->input, LUMI_CONSTRUCT_STORE, 0, 0, 0);
}

static uint32_t config(void *context)
{
    bridge *b = context;
    const lumi_config_shared_env e = {&b->bus, 0x080300ACu};
    return lumi_config_shared_singleton(&e);
}

static void ui(void *context)
{
    bridge *b = context;
    const lumi_config_shared_env e = {&b->bus, 0x080300ACu};
    (void)lumi_lighting_ui_shared(&e);
}

static void trap(void *context)
{
    bridge *b = context;
    (void)b->input->body->call(b->input->body->context, LUMI_CONSTRUCT_KEY, 0, 0, 0);
}

uint32_t store_shared_call_fixture(const lumi_construct_native_env *input, lumi_construct_call op,
                                  uint32_t a, uint32_t b, uint32_t c)
{
    bridge bridge;
    lumi_store_shared_env e;
    bridge.input = input;
    bridge.bus.context = input->body->context;
    bridge.bus.read = input->body->read;
    bridge.bus.write = input->body->write;
    e.bus = &bridge.bus;
    e.context = &bridge;
    e.store_singleton = store;
    e.config_singleton = config;
    e.ui = ui;
    e.trap = trap;
    e.null_tag = input->store_tag;
    e.empty_name = input->store_empty_name;
    e.block_name = 0x08030F5Du;
    e.bfs_name = input->body->store_signature;
    e.program_method = 0x08022889u;
    switch ((unsigned int)op) {
    case 2: return lumi_store_shared_find_name(&e, a, b);
    case 5: return lumi_store_shared_open(&e, a, b, c);
    case 6: lumi_store_shared_close(&bridge.bus, a); break;
    case 7: lumi_store_shared_delete_key(&e, a, b, c); break;
    case 9: lumi_store_shared_write(&e, a, b); break;
    case 10: lumi_store_shared_load_block(&e, a); break;
    case 11: lumi_store_shared_save_block(&e, a, b, c); break;
    default: break;
    }
    return 0;
}
