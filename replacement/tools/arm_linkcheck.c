/* Original minimal memory routines for the freestanding ENGINE LINK CHECK.
 * No vector table or board startup. This file is not linked into M1.
 */
#include <stddef.h>

void *memcpy(void *destination, const void *source, size_t length)
{
    unsigned char *out = destination;
    const unsigned char *in = source;
    size_t i;
    for (i = 0; i < length; ++i)
        out[i] = in[i];
    return destination;
}

void *memset(void *destination, int byte, size_t length)
{
    unsigned char *out = destination;
    size_t i;
    for (i = 0; i < length; ++i)
        out[i] = (unsigned char)byte;
    return destination;
}

void __aeabi_memcpy4(void *destination, const void *source, size_t length)
{
    (void)memcpy(destination, source, length);
}

void __aeabi_memclr4(void *destination, size_t length)
{
    (void)memset(destination, 0, length);
}
