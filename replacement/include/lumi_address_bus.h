/* Sized accesses to shared application state, using stock's 32-bit layout.
 * Supplying a bus does not authorize access to a physical device. */
#ifndef LUMI_ADDRESS_BUS_H
#define LUMI_ADDRESS_BUS_H

#include <stdint.h>

typedef struct {
    void *context;
    uint32_t (*read)(void *context, uint32_t address, unsigned int size);
    void (*write)(void *context, uint32_t address, unsigned int size, uint32_t value);
} lumi_address_bus;

#endif
