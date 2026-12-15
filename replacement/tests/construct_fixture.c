/* Test-only callback stops for the synthetic-address M4F constructor build.
 * Python supplies their effects. These are not production adapters.
 */
#include "lumi_construct.h"

__attribute__((noinline)) uint32_t construct_read(void *context, uint32_t at, unsigned int size)
{
    (void)context;
    (void)at;
    (void)size;
    return 0;
}

__attribute__((noinline)) void construct_write(void *context, uint32_t at, unsigned int size, uint32_t value)
{
    (void)context;
    (void)at;
    (void)size;
    (void)value;
}

__attribute__((noinline)) uint32_t construct_call(void *context, lumi_construct_call role,
                                               uint32_t a, uint32_t b, uint32_t c)
{
    (void)context;
    (void)role;
    (void)a;
    (void)b;
    (void)c;
    return 0;
}
