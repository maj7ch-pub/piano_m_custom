/* TEST ONLY: oracle. Stock's start-up constructor through the address map, or
 * one of its callees: not in the image (build_application.py's ORACLE).
 * scripts/construct_direct_differential.py checks lumi_application_construct.c
 * against it. */
#include "lumi_vm_shared.h"

#include <stddef.h>

#include "lumi_vm_program_core.h"

static int readable(const lumi_address_bus *bus)
{
    return bus != NULL && bus->read != NULL;
}

static uint32_t word(void *context, uint32_t view, unsigned int field)
{
    const lumi_address_bus *bus = context;

    return bus->read(bus->context, view + field, 4);
}

static uint32_t read_program(void *context, uint32_t view, uint32_t at, unsigned int size)
{
    const lumi_address_bus *bus = context;
    (void)view;
    return bus->read(bus->context, at, size);
}

static void write_program(void *context, uint32_t at, unsigned int size, uint32_t value)
{
    const lumi_address_bus *bus = context;

    bus->write(bus->context, at, size, value);
}

static int running(void *context)
{
    (void)context;
    return 1;
}

uint32_t lumi_vm_program_size_shared(const lumi_address_bus *bus, uint32_t view)
{
    const lumi_vm_program_access access = {(void *)bus, word, read_program, write_program, running};

    return readable(bus) ? lumi_vm_program_size_core(&access, view) : 0;
}

int lumi_vm_program_valid_shared(const lumi_address_bus *bus, uint32_t view)
{
    const lumi_vm_program_access access = {(void *)bus, word, read_program, write_program, running};

    return readable(bus) ? lumi_vm_program_valid_core(&access, view) : 0;
}

int lumi_vm_program_copy_shared(const lumi_address_bus *bus, uint32_t object, uint32_t view)
{
    const lumi_vm_program_access access = {(void *)bus, word, read_program, write_program, running};

    if (!readable(bus) || bus->write == NULL)
        return LUMI_KEYS_INVALID;
    lumi_vm_program_copy_core(&access, object, object + 0x1F40, view);
    return LUMI_KEYS_OK;
}
