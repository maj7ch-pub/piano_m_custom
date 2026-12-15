/* TEST ONLY: oracle. Stock's start-up constructor through the address map, or
 * one of its callees: not in the image (build_application.py's ORACLE).
 * scripts/construct_direct_differential.py checks lumi_application_construct.c
 * against it. */
#include "lumi_vm_shared.h"

#include <stddef.h>

#include "lumi_vm_program_core.h"

typedef struct {
    const lumi_address_bus *bus;
    uint32_t header, capacity;
} program_source;

/* Source view 0 is caller-local. The destination view is its real bus address.
 * The loader has already snapshotted the record's two words before validation. */
static uint32_t word(void *context, uint32_t view, unsigned int field)
{
    const program_source *source = context;
    if (view == 0)
        return field == 0 ? source->header : source->capacity;
    return source->bus->read(source->bus->context, view + field, 4);
}

static uint32_t read_bus(void *context, uint32_t view, uint32_t at, unsigned int size)
{
    const program_source *source = context;
    (void)view;
    return source->bus->read(source->bus->context, at, size);
}

static void write_bus(void *context, uint32_t at, unsigned int size, uint32_t value)
{
    const program_source *source = context;
    source->bus->write(source->bus->context, at, size, value);
}

static int running(void *context)
{
    (void)context;
    return 1;
}

static void use_block(const lumi_vm_loader_shared_env *env, uint32_t object,
                       uint32_t config, uint32_t slot)
{
    const lumi_address_bus *bus = env->config->bus;
    uint32_t store = lumi_store_shared_singleton(env->store);
    uint32_t old = bus->read(bus->context, object + 0x1F66, 1);
    lumi_store_shared_save_block(env->store, config, store, old);
    bus->write(bus->context, object + 0x1F66, 1, slot);
    lumi_config_shared_clear_flags(bus, config);
    lumi_store_shared_load_block(env->store, bus->read(bus->context, object + 0x1F66, 1));
    lumi_config_shared_repair(env->config);
    lumi_config_shared_announce(env->config);
}

int lumi_vm_load_program_shared(const lumi_vm_loader_shared_env *env, uint32_t object)
{
    const lumi_address_bus *bus;
    uint32_t store, config, record, slot, key_low, key_high;
    program_source source;
    lumi_vm_program_access access = {&source, word, read_bus, write_bus, running};

    if (env == NULL || env->config == NULL || env->store == NULL ||
        env->config->bus == NULL || env->config->bus != env->store->bus ||
        env->config->bus->read == NULL || env->config->bus->write == NULL ||
        env->store->store_singleton == NULL || env->store->config_singleton == NULL ||
        env->store->ui == NULL || env->store->trap == NULL)
        return LUMI_KEYS_INVALID;
    bus = env->config->bus;
    source.bus = bus;
    (void)lumi_vm_reset_shared(bus, object);
    store = lumi_store_shared_singleton(env->store);
    config = lumi_config_shared_singleton(env->config);
    record = lumi_store_shared_find_name(env->store, store, env->program_name);
    if (record != 0) {
        source.header = bus->read(bus->context, record, 4);
        if (source.header != 0) {
            source.capacity = bus->read(bus->context, record + 4, 4);
            if (lumi_vm_program_valid_core(&access, 0)) {
                lumi_vm_program_copy_core(&access, object, object + 0x1F40, 0);
                slot = bus->read(bus->context, object + 0x1F66, 1);
                if (slot - 1u > 8u)
                    use_block(env, object, config, 1);
                lumi_store_shared_close(bus, record);
                return LUMI_KEYS_OK;
            }
            key_low = bus->read(bus->context, record + 8, 4);
            key_high = bus->read(bus->context, record + 12, 4);
            lumi_store_shared_delete_key(env->store, store, key_low, key_high);
        }
        lumi_store_shared_close(bus, record);
    }
    source.header = env->default_program;
    source.capacity = env->default_capacity;
    lumi_vm_program_copy_core(&access, object, object + 0x1F40, 0);
    if (bus->read(bus->context, object + 0x1F66, 1) != 0)
        use_block(env, object, config, 0);
    return LUMI_KEYS_OK;
}
