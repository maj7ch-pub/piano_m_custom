/* Private to lumi_vm_natives.c and lumi_lighting.c: stock's two colour
 * helpers, which LittleFoot's natives and the LED task share. Colours are
 * 0xAARRGGBB; ARM's 32-bit wrapping products.
 */
#ifndef LUMI_ARGB_H
#define LUMI_ARGB_H

#include <stdint.h>

/* ASR #8. */
static inline uint32_t lumi_argb_asr8(uint32_t value)
{
    return value >> 8 | (value & 0x80000000u ? 0xFF000000u : 0);
}

/* Stock 0x080234A0: overlay over base. */
static inline uint32_t lumi_argb_blend(uint32_t base, uint32_t overlay)
{
    uint32_t a = base >> 24, b = overlay >> 24, d, k, rb, g;

    if (a == 0)
        return overlay;
    d = 255 - lumi_argb_asr8((255 - a) * (255 - b));
    k = a * (255 - b) / d;
    rb = (base & 0xFF00FFu) - (overlay & 0xFF00FFu);
    g = (base & 0xFF00u) - (overlay & 0xFF00u);
    return (((overlay & 0xFF00FFu) + lumi_argb_asr8(rb * k)) & 0xFF00FFu) |
           (((overlay & 0xFF00u) + lumi_argb_asr8(g * k)) & 0xFF00u) | d << 24;
}

/* Stock 0x080236B0: c0 towards c1 by t / 256, two channels at a time. */
static inline uint32_t lumi_argb_lerp(uint32_t c0, uint32_t c1, uint32_t t)
{
    uint32_t rb0 = c0 & 0xFF00FFu, ag0 = c0 >> 8 & 0xFF00FFu, rb1 = c1 & 0xFF00FFu, ag1 = c1 >> 8 & 0xFF00FFu;
    uint32_t rb = rb0 + ((rb1 - rb0) * t >> 8), ag = ag0 + ((ag1 - ag0) * t >> 8);

    return (ag << 8 & 0xFF00FF00u) | (rb & 0xFF00FFu);
}

#endif
