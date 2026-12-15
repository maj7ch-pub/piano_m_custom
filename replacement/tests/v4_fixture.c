#include "lumi_stock_transform.h"
#include <stdint.h>

/* Integer arguments/results preserve signalling NaNs at the host ABI boundary. */
uint32_t lumi_v4_test(uint32_t kind, uint32_t bits, int black, int *error)
{
    union { uint32_t u; float f; } value = {bits};
    *error = 0;
    value.f = kind ? lumi_stock_expf(value.f, error) : lumi_stock_transform(value.f, black, error);
    return value.u;
}

void lumi_v4_batch(const uint32_t *input, uint32_t *output, unsigned int count)
{
    unsigned int i;
    for (i = 0; i < count; ++i) {
        int error;
        output[2 * i] = lumi_v4_test(input[3 * i], input[3 * i + 1], (int)input[3 * i + 2], &error);
        output[2 * i + 1] = (uint32_t)error;
    }
}
