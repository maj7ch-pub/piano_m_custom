/* Checks of the arguments a caller hands in. On the device (LUMI_DEVICE) every binding is the
 * one static state wired at boot, as stock's calls are, so they are not made there; every other
 * build (host tests, the differential harness, the construct fixtures) makes them and returns
 * the status. */
#ifndef LUMI_CHECKS_H
#define LUMI_CHECKS_H

#include <stdint.h>

#ifdef LUMI_DEVICE
#define LUMI_REQUIRE(condition, status) ((void)0)
#else
#define LUMI_REQUIRE(condition, status) \
    do {                                \
        if (!(condition))               \
            return (status);            \
    } while (0)
#endif

/* A register access through a bus. On the device every bus is the registers themselves, so
 * the access is made in place, as stock makes it; elsewhere it goes through the bus, and so it
 * does in a measurement build with LUMI_THROUGH_BUS, whose harness logs the bus. */
#if defined(LUMI_DEVICE) && !defined(LUMI_THROUGH_BUS)
#define LUMI_REG_READ(bus, address) ((void)(bus), *(volatile uint32_t *)(uintptr_t)(address))
#define LUMI_REG_WRITE(bus, address, value) ((void)(bus), *(volatile uint32_t *)(uintptr_t)(address) = (value))
#else
#define LUMI_REG_READ(bus, address) (bus)->read((bus)->context, address)
#define LUMI_REG_WRITE(bus, address, value) (bus)->write((bus)->context, address, value)
#endif

#endif
