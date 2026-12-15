/* One reset algorithm for the existing typed VM and the shared bus entry.
 * Callee effects stay at their exact positions, not deferred to copy-back. */
#ifndef LUMI_VM_RESET_CORE_H
#define LUMI_VM_RESET_CORE_H

#include "lumi_address_bus.h"

typedef struct {
    const lumi_address_bus *bus;
    void *context;
    void (*commit)(void *context);
    void (*power)(void *context, uint32_t on);
    /* The program memory's clear in one call, as the bus's byte writes would
     * leave it; NULL for those writes. */
    void (*clear)(void *context, uint32_t at, uint32_t size);
} lumi_vm_reset_access;

static inline void lumi_vm_reset_core(const lumi_vm_reset_access *access, uint32_t object)
{
    const lumi_address_bus *bus = access->bus;
    uint32_t i, low, high, changed;

#define READ(at, size) bus->read(bus->context, (at), (size))
#define WRITE(at, size, value) bus->write(bus->context, (at), (size), (value))
    changed = READ(0x200102F8u, 4) + 2000;
    WRITE(object + 0x28B8, 4, changed);
    WRITE(object + 0x207C, 4, 0);
    WRITE(object + 0x28C2, 1, 0);
    if (access->clear != NULL)
        access->clear(access->context, object, 8000);
    else
        for (i = 0; i < 8000; ++i)
            WRITE(object + i, 1, 0);
    for (i = 0; i < 48; ++i)
        WRITE(object + 0x1FB4 + 4 * i, 4, 0xFF000000u);
    access->commit(access->context);
    access->power(access->context, 1);
    WRITE(object + 0x1FB0, 4, 0);
    if (READ(object + 0x28BC, 2) != 0xFFFF) {
        WRITE(object + 0x28BC, 2, 0xFFFF);
        if (READ(object + 0x28BE, 2) > 10)
            WRITE(object + 0x28BE, 2, 10);
        WRITE(object + 0x28C0, 2, 300);
    }
    WRITE(object + 0x28C3, 1, 1);
    WRITE(object + 0x20B1, 1, 0);
    WRITE(object + 0x28C4, 1, 0);
    changed = READ(object + 0x28B8, 4);
    low = READ(object + 0x2BA0, 4);
    high = READ(object + 0x2BA4, 4);
    WRITE(object + 0x2BA0, 4, low + changed);
    WRITE(object + 0x2BA4, 4, high + (low + changed < low));
#undef READ
#undef WRITE
}

#endif
