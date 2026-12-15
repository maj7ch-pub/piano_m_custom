/* TEST ONLY: oracle. Stock's start-up constructor through the address map, or
 * one of its callees: not in the image (build_application.py's ORACLE).
 * scripts/construct_direct_differential.py checks lumi_application_construct.c
 * against it. */
#include "lumi_construct.h"
#include "lumi_keys.h"
#include "lumi_f32.h"

#include <stddef.h>

static uint32_t get(const lumi_construct_env *e, uint32_t at, unsigned int size)
{
    return e->read(e->context, at, size);
}

static void put(const lumi_construct_env *e, uint32_t at, unsigned int size, uint32_t value)
{
    e->write(e->context, at, size, value);
}

static uint32_t call(const lumi_construct_env *e, lumi_construct_call role, uint32_t a, uint32_t b, uint32_t c)
{
    return e->call(e->context, role, a, b, c);
}

static uint32_t clear(const lumi_construct_env *e, uint32_t at, uint32_t size)
{
    return call(e, LUMI_CONSTRUCT_FILL, at, 0, size);
}

static void pair(const lumi_construct_env *e, uint32_t handler, uint32_t sounding)
{
    (void)call(e, LUMI_CONSTRUCT_HANDLER, handler, 0, 0);
    (void)call(e, LUMI_CONSTRUCT_SOUNDING, sounding, 0, 0);
}

static void topology(const lumi_construct_env *e)
{
    unsigned int i;
    const uint32_t base = 0x2000678Cu;

    put(e, base + 0xBE8, 1, 1);
    put(e, base, 4, 0);
    put(e, base + 4, 2, 0);
    put(e, base + 6, 1, 0);
    put(e, base + 0xBD8, 2, 0);
    put(e, base + 0xBDC, 4, 0);
    put(e, base + 0xBE0, 4, 0);
    put(e, base + 0xBE4, 4, 0);
    (void)clear(e, base + 0xBEC, 0x100);
    (void)clear(e, base + 0xCEC, 0x40);
    put(e, base + 0xD2C, 4, 1);
    put(e, base + 0xD30, 4, 1);
    put(e, base + 0xD34, 4, 1);
    put(e, base + 0xD44, 4, 1);
    put(e, base + 0xD38, 4, 0);
    put(e, base + 0xD3C, 4, 0);
    put(e, base + 0xD40, 1, 0);
    (void)clear(e, base + 0xD48, 0x100);
    for (i = 0; i < 63; ++i)
        (void)call(e, LUMI_CONSTRUCT_TOPOLOGY_RECORD, base + 0xE48 + 0x98u * i, 0, 0);
    for (i = 0; i < 63; ++i)
        (void)call(e, LUMI_CONSTRUCT_TOPOLOGY_RECORD, base + 0x33B0 + 0x98u * i, 0, 0);
    put(e, 0x2000C0A4u, 1, 0);
}

static void application(const lumi_construct_env *e)
{
    unsigned int i;

    put(e, 0x20003694u, 4, 8000);
    put(e, 0x20003690u, 4, 0x20001750u);
    for (i = 0; i < 6; ++i)
        put(e, 0x2000369Cu + 4u * i, 4, 0);
    put(e, 0x200036B4u, 2, 0);
    for (i = 0; i < 8000; ++i)
        put(e, 0x20001750u + i, 1, 0);
    put(e, 0x200036B8u, 4, 0xFFFF00FFu);
    put(e, 0x200036B6u, 1, 0xFF);
    put(e, 0x200036BCu, 4, 0);
    for (i = 0; i < 16; ++i) {
        put(e, 0x200036BEu + 4u * i, 1, 0xFF);
        put(e, 0x200036BFu + 4u * i, 1, 0xFF);
        put(e, 0x200036C1u + 4u * i, 1, 0);
    }
    put(e, 0x20003700u, 4, 0);
    (void)clear(e, 0x20003704u, 0xC0);
    put(e, 0x2000400Cu, 4, 0xFFFF);
    put(e, 0x20004010u, 4, 0x01000000u);
    put(e, 0x200037CCu, 4, 0);
    put(e, 0x200037FCu, 4, 0);
    put(e, 0x20003800u, 2, 0);
    put(e, 0x20004004u, 2, 0);
    put(e, 0x20004008u, 4, 0);
    put(e, 0x20004014u, 2, 0);
    put(e, 0x20004016u, 1, 0);
    put(e, 0x200037C4u, 1, 1);
    (void)clear(e, 0x2000401Au, 0x60);
    (void)clear(e, 0x2000407Au, 0x60);
    (void)clear(e, 0x200040DCu, 0xC0);
    put(e, 0x20004018u, 2, 48);
    put(e, 0x2000419Eu, 1, 15);
    put(e, 0x200041A1u, 1, 15);
    put(e, 0x200041A2u, 1, 15);
    put(e, 0x2000419Du, 1, 0);
    put(e, 0x2000419Fu, 1, 0);
    put(e, 0x2000419Cu, 1, 1);
    put(e, 0x200041A0u, 1, 1);
    (void)clear(e, 0x200041A3u, 16);
    (void)clear(e, 0x200041B3u, 16);
    put(e, 0x200041B3u, 1, 0xFF);
    for (i = 0; i < 72; ++i)
        put(e, 0x20004226u + i, 1, 0xFF);
    put(e, 0x200041C4u, 1, 1);
    for (i = 0; i < 16; ++i)
        (void)call(e, LUMI_CONSTRUCT_FILTER_CHANNEL, 0x200041C4u, i, 0);
    put(e, 0x200042F0u, 4, 0);
    put(e, 0x200042F4u, 4, 0);
    put(e, 0x200042EEu, 1, 0);
    put(e, 0x200042F8u, 4, 0);
    put(e, 0x200042FCu, 4, 0);
    put(e, 0x20004300u, 1, 0);
    for (i = 0; i < 16; ++i) {
        put(e, 0x20004304u + 8u * i, 4, 0);
        put(e, 0x20004308u + 8u * i, 2, 0x2000);
        put(e, 0x2000430Au + 8u * i, 2, 0x2000);
    }
    put(e, 0x20004384u, 1, 32);
    put(e, 0x20004388u, 4, 0x3001);
    for (i = 0; i < 24; ++i) {
        put(e, 0x20004390u + 6u * i, 1, 0xFF);
        put(e, 0x20004391u + 6u * i, 1, 0xFF);
        put(e, 0x20004392u + 6u * i, 2, 0);
        put(e, 0x20004394u + 6u * i, 2, 0);
    }
    (void)clear(e, 0x20004420u, 16);
    put(e, 0x20004420u, 1, 64);
    put(e, 0x2000443Cu, 1, 0);
    put(e, 0x2000438Cu, 4, 0x20001750u);
    put(e, 0x20004430u, 4, 0);
    put(e, 0x20004434u, 4, 0);
    put(e, 0x20004438u, 4, 0);
    put(e, 0x20004440u, 4, e->api);
}

static void store_and_load(const lumi_construct_env *e)
{
    uint32_t store = call(e, LUMI_CONSTRUCT_STORE, 0, 0, 0), sector, i, marker, byte;

    for (sector = 0; sector < 4; ++sector) {
        if (call(e, LUMI_CONSTRUCT_SECTOR_BLANK, sector, 0, 0) != 0)
            continue;
        for (i = 0; i < 4; ++i) {
            marker = get(e, e->store_signature + i, 1);
            if (marker & 0x80u)
                marker |= 0xFFFFFF00u; /* stock's signed marker, unsigned flash */
            byte = get(e, 0x08004000u + sector * 0x4000u + i, 1);
            if (byte != marker) {
                (void)call(e, LUMI_CONSTRUCT_SECTOR_ERASE, store, sector, 0);
                break;
            }
        }
    }
    if (!(get(e, 0x200110C8u, 4) & 1u)) {
        for (i = 0; i < LUMI_CONSTRUCT_NATIVES; ++i)
            (void)call(e, LUMI_CONSTRUCT_REGISTER, e->native_records + 12u * i,
                       e->natives[i].name, e->natives[i].function);
        put(e, 0x200110C8u, 4, 1);
    }
    put(e, 0x20003698u, 4, e->native_records);
    put(e, 0x2000369Cu, 4, LUMI_CONSTRUCT_NATIVES);
    put(e, 0x200036A0u, 4, 0x20001750u);
    (void)call(e, LUMI_CONSTRUCT_PROGRAM_LOAD, 0x20001750u, 0, 0);
    (void)call(e, LUMI_CONSTRUCT_UI, 0, 0, 0);
}

static void keys_and_scan(const lumi_construct_env *e)
{
    uint32_t i, a, b, scan;

    pair(e, 0x2000C0AAu, 0x20004508u);
    for (i = 0; i < 16; i += 8) {
        a = get(e, e->key_header_source + i, 4);
        b = get(e, e->key_header_source + i + 4u, 4);
        put(e, 0x20004614u + i, 4, a);
        put(e, 0x20004618u + i, 4, b);
    }
    (void)clear(e, 0x20004624u, 24);
    (void)clear(e, 0x2000463Cu, 24);
    for (i = 0; i < 24; ++i)
        (void)call(e, LUMI_CONSTRUCT_KEY, 0x20004654u + 0x160u * i, i, 0);
    put(e, 0x20006754u, 1, 0);
    scan = clear(e, 0x2000FC08u, 0x120);
    put(e, scan + 0x134, 4, 0);
    put(e, scan + 0x138, 4, 1);
    put(e, scan + 0x628, 1, 0);
    pair(e, 0x20011A24u, 0x200118D0u);
}

static void lighting(const lumi_construct_env *e)
{
    unsigned int i;
    float x, v;

    put(e, 0x2000FB00u, 1, 0);
    (void)clear(e, 0x2000FB01u, 24);
    put(e, 0x2000FB01u, 1, 0xFF);
    (void)clear(e, 0x2000FB19u, 24);
    put(e, 0x2000FB31u, 1, 1);
    (void)clear(e, 0x2000FB34u, 0x60);
    for (i = 0; i < 5; ++i)
        put(e, 0x2000FB94u + 4u * i, 4, 0);
    (void)clear(e, 0x2000FBACu, 0x5C);
    put(e, 0x2000FBA8u, 4, 0xFF000000u);
    for (i = 0; i < 24; ++i)
        put(e, 0x2000FBA8u + 4u * i, 4, 0xFFFFFFFFu);
    for (i = 0; i < 24; ++i)
        put(e, 0x2000FB01u + i, 1, 0xFF);
    put(e, 0x20011A04u, 4, 0);
    put(e, 0x20011A08u, 4, 2000);
    put(e, 0x20011A0Cu, 4, 0);
    put(e, 0x20011A1Cu, 4, 1000);
    put(e, 0x20011A20u, 4, 0);
    put(e, 0x200119FCu, 4, 0);
    put(e, 0x20011A00u, 4, 0);
    put(e, 0x20011A10u, 4, 0);
    put(e, 0x20011A14u, 4, 0);
    put(e, 0x20011A18u, 4, 0);
    for (i = 0; i < 1023; ++i) {
        x = lumi_vfp_div((float)(int32_t)i, 1023.0f);
        v = lumi_fma(lumi_vfp_mul(x, x), 65535.0f, 0.5f);
        put(e, 0x200110D0u + 2u * i, 2, v <= 65535.0f ? (uint16_t)lumi_vcvt_u32(v) : 0xFFFFu);
    }
}

static void drivers(const lumi_construct_env *e)
{
    const uint32_t base = 0x200013ECu;
    static const uint16_t offsets[10] = {4, 0x2C, 0x54, 0x7C, 0xE4, 0x14C, 0x1B4, 0x228, 0x29C, 0x2EC};
    unsigned int i, j;
    uint32_t at, first, tail;

    put(e, base, 1, 5);
    put(e, 0x200118CEu, 2, 0xFFFF);
    put(e, base + offsets[0], 4, e->driver_vtables[0]);
    (void)clear(e, base + 8, 25);
    put(e, base + 0x21, 4, 0);
    put(e, base + offsets[1], 4, e->driver_vtables[1]);
    put(e, base + 0x25, 4, 0);
    put(e, base + 0x29, 1, 0);
    put(e, base + 0x21, 1, 0xFF);
    (void)clear(e, base + 0x30, 25);
    put(e, base + 0x49, 4, 0);
    put(e, base + 0x49, 1, 0xFF);
    put(e, base + offsets[2], 4, e->driver_vtables[2]);
    put(e, base + 0x4D, 4, 0);
    put(e, base + 0x51, 1, 0);
    (void)clear(e, base + 0x58, 25);
    put(e, base + offsets[3], 4, e->driver_vtables[3]);
    put(e, base + 0x71, 4, 0);
    put(e, base + 0x75, 4, 0);
    put(e, base + 0x79, 1, 0);
    put(e, base + 0x71, 1, 0xFF);
    for (i = 3; i < 10; ++i) {
        at = base + offsets[i] + 4u;
        first = i < 6 ? 0x42u : i < 8 ? 0x4Au : 0x1Au;
        tail = i < 6 ? 0x21u : 0x25u;
        (void)clear(e, at, first);
        put(e, at, 2, i < 8 ? 0xFFFFu : 1023u);
        (void)clear(e, at + first, tail);
        if (i != 9)
            put(e, base + offsets[i + 1], 4, e->driver_vtables[i + 1]);
        else
            put(e, base + 0x354, 4, 0x44610000u);
        if (i >= 8)
            for (j = 0; j < 3; ++j)
                put(e, at + first + tail + 4u * j, 4, 0);
        put(e, at + first + (i >= 8 ? tail : 0u), 1, 0xFF);
    }
    put(e, base + 0x358, 4, 0xFFFF);
    put(e, base + 0x348, 4, 0);
    put(e, base + 0x34C, 4, 0);
    put(e, base + 0x350, 4, 0);
    put(e, base + 0x35C, 1, 0);
}

int lumi_construct(const lumi_construct_env *e)
{
    unsigned int i;
    uint32_t bsrr;

    if (e == NULL || e->read == NULL || e->write == NULL || e->call == NULL || e->natives == NULL ||
        e->driver_vtables == NULL)
        return LUMI_KEYS_INVALID;
    pair(e, 0x20011BD4u, 0x200119ABu);
    put(e, 0x200119F8u, 4, e->clock);
    (void)clear(e, 0x200012ACu, 0x41);
    put(e, 0x200012ACu, 1, 0xF1);
    (void)clear(e, 0x200012EDu, 0x60);
    for (i = 0; i < 96; ++i)
        put(e, 0x200012EDu + i, 1, 0);
    for (i = 0; i < 32; ++i) {
        put(e, 0x2000134Du + 3u * i, 1, 0);
        put(e, 0x2000134Eu + 3u * i, 1, 0xFF);
        put(e, 0x2000134Fu + 3u * i, 1, 0);
    }
    put(e, 0x200013B0u, 4, e->usb_callback);
    bsrr = get(e, 0x40020418u, 4);
    put(e, 0x20000094u, 4, bsrr);
    pair(e, 0x20011B44u, 0x20011962u);
    for (i = 0; i < 8; ++i)
        put(e, 0x2001044Cu + 4u * i, 4, 0);
    put(e, 0x200119F4u, 4, e->clock);
    pair(e, 0x20011AB4u, 0x20011919u);
    topology(e);
    application(e);
    store_and_load(e);
    keys_and_scan(e);
    lighting(e);
    drivers(e);
    put(e, 0x20010474u, 4, 0x40040000u);
    return LUMI_KEYS_OK;
}
