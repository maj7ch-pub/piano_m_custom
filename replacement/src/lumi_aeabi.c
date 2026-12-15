/* The ARM run-time ABI's memory helpers that the compiler calls for structure
 * copies and clears (RTABI 4.3.4). ARM only; the application links no C
 * library. -ffreestanding keeps these loops from becoming calls to themselves.
 */
#include <stddef.h>
#include <stdint.h>

#if !defined(__arm__) || !defined(__thumb__)
#error "lumi_aeabi.c requires ARM Thumb"
#endif

void __aeabi_memcpy(void *to, const void *from, size_t n);
void __aeabi_memcpy4(void *to, const void *from, size_t n);
void __aeabi_memclr4(void *to, size_t n);

void __aeabi_memcpy(void *to, const void *from, size_t n)
{
    uint8_t *d = to;
    const uint8_t *s = from;

    if ((((uintptr_t)d | (uintptr_t)s) & 3u) == 0) {
        uint32_t *dw = (uint32_t *)d;
        const uint32_t *sw = (const uint32_t *)s;

        for (; n >= 4; n -= 4)
            *dw++ = *sw++;
        d = (uint8_t *)dw;
        s = (const uint8_t *)sw;
    }
    while (n-- != 0)
        *d++ = *s++;
}

/* to and from are 4-aligned. */
void __aeabi_memcpy4(void *to, const void *from, size_t n)
{
    uint32_t *d = to;
    const uint32_t *s = from;

    for (; n >= 4; n -= 4)
        *d++ = *s++;
    __aeabi_memcpy(d, s, n);
}

/* to is 4-aligned. */
void __aeabi_memclr4(void *to, size_t n)
{
    uint32_t *d = to;
    uint8_t *b;

    for (; n >= 4; n -= 4)
        *d++ = 0;
    for (b = (uint8_t *)d; n != 0; --n)
        *b++ = 0;
}
