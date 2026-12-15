#include <assert.h>
#include <stdint.h>
#include <stdio.h>

uint32_t lumi_v4_test(uint32_t kind, uint32_t bits, int black, int *error);

int main(int argc, char **argv)
{
    int error = -1;
    unsigned int count = 0;
    assert(lumi_v4_test(0, 0, 0, &error) == 0 && error == 0);
    assert(lumi_v4_test(0, 0x80000000u, 1, &error) == 0x80000000u && error == 0);
    assert(lumi_v4_test(0, 0x457FF000u, 0, &error) == 0x457FF000u && error == 0);
    assert(lumi_v4_test(1, 0, 0, &error) == 0x3F800000u && error == 0);
    assert(lumi_v4_test(1, 0x7F800001u, 0, &error) == 0x7FC00001u && error == 0);
    assert(lumi_v4_test(1, 0x7F800000u, 0, &error) == 0x7F800000u && error == 0);
    assert(lumi_v4_test(1, 0xFF800000u, 0, &error) == 0 && error == 0);
    if (argc == 2) {
        uint32_t row[5];
        FILE *input = fopen(argv[1], "rb");
        assert(input != NULL);
        while (fread(row, sizeof row, 1, input) == 1) {
            uint32_t actual = lumi_v4_test(row[0], row[1], (int)row[2], &error);
            if (actual != row[3] || (uint32_t)error != row[4]) {
                fprintf(stderr, "V4 mismatch at %u: %08x/%u != %08x/%u\n", count,
                        actual, (unsigned int)error, row[3], row[4]);
                return 1;
            }
            ++count;
        }
        assert(feof(input) && !ferror(input));
        assert(fclose(input) == 0);
    } else {
        assert(argc == 1);
    }
    printf("lumi_stock_transform: unit checks and %u stock-oracle rows pass\n", count);
    return 0;
}
