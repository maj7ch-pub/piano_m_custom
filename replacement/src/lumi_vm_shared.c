/* TEST ONLY: oracle. Stock's start-up constructor through the address map, or
 * one of its callees: not in the image (build_application.py's ORACLE).
 * scripts/construct_direct_differential.py checks lumi_application_construct.c
 * against it. */
#include "lumi_vm_shared.h"

#include <stddef.h>

#include "lumi_queue_shared.h"
#include "lumi_vm_reset_core.h"

static int ready(const lumi_address_bus *bus)
{
    return bus != NULL && bus->read != NULL && bus->write != NULL;
}

int lumi_vm_commit_shared(const lumi_address_bus *bus)
{
    uint32_t i, value;

    if (!ready(bus))
        return LUMI_KEYS_INVALID;
    if (bus->read(bus->context, 0x2000FA5Au, 1) != 5)
        for (i = 0; i < 48; ++i) {
            value = bus->read(bus->context, 0x20003704u + 4 * i, 4);
            bus->write(bus->context, 0x2001036Cu + 4 * i, 4, value);
        }
    return LUMI_KEYS_OK;
}

int lumi_vm_power_shared(const lumi_address_bus *bus, uint32_t on)
{
    uint8_t message[9] = {0xF0, 0x00, 0x21, 0x10, 0x78, 0x3D, 0x34, 0, 0xF7};
    uint32_t queue;

    if (!ready(bus))
        return LUMI_KEYS_INVALID;
    message[7] = (uint8_t)(on ^ 1u);
    bus->write(bus->context, 0x2000FA88u, 1, message[7]);
    queue = bus->read(bus->context, 0x2000006Cu, 4);
    (void)lumi_queue_sysex_shared(bus, queue, message, sizeof message);
    return LUMI_KEYS_OK;
}

static void commit(void *context)
{
    (void)lumi_vm_commit_shared(context);
}

static void power(void *context, uint32_t on)
{
    (void)lumi_vm_power_shared(context, on);
}

int lumi_vm_reset_shared(const lumi_address_bus *bus, uint32_t object)
{
    lumi_vm_reset_access access;

    if (!ready(bus))
        return LUMI_KEYS_INVALID;
    access.bus = bus;
    access.context = (void *)bus;
    access.commit = commit;
    access.power = power;
    access.clear = NULL;
    lumi_vm_reset_core(&access, object);
    return LUMI_KEYS_OK;
}
