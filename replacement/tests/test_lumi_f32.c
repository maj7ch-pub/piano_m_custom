#include "../src/lumi_f32.h"

#include <assert.h>
#include <stdio.h>

/* The host model must give the Cortex-M4 FPU's results with the FPSCR at its
 * reset value (the M4F build uses the instructions themselves).
 */

#define SNAN 0x7F800001u
#define SNAN_NEG 0xFF812345u
#define QNAN 0x7FC0ABCDu
#define QNAN_NEG 0xFFC0BEEFu
#define INF 0x7F800000u
#define NEG_INF 0xFF800000u
#define ONE 0x3F800000u
#define NEG_ONE 0xBF800000u
#define NEG_ZERO 0x80000000u

typedef float (*operation)(float, float);

static uint32_t run(operation op, uint32_t a, uint32_t b)
{
    return lumi_vfp_bits(op(lumi_vfp_float(a), lumi_vfp_float(b)));
}

static uint32_t root(uint32_t a)
{
    return lumi_vfp_bits(lumi_vfp_sqrt(lumi_vfp_float(a)));
}

static void test_nan_operands(void)
{
    static const operation ops[] = {lumi_vfp_add, lumi_vfp_sub, lumi_vfp_mul, lumi_vfp_div};
    size_t i;

    for (i = 0; i < sizeof ops / sizeof ops[0]; ++i) {
        assert(run(ops[i], SNAN, QNAN) == (SNAN | LUMI_VFP_QUIET)); /* the first signalling one */
        assert(run(ops[i], QNAN, SNAN_NEG) == (SNAN_NEG | LUMI_VFP_QUIET)); /* over an earlier quiet one */
        assert(run(ops[i], QNAN_NEG, QNAN) == QNAN_NEG); /* else the first quiet one */
        assert(run(ops[i], ONE, QNAN) == QNAN);
        assert(run(ops[i], INF, QNAN_NEG) == QNAN_NEG);
        assert(run(ops[i], SNAN_NEG, 0) == (SNAN_NEG | LUMI_VFP_QUIET));
    }
    assert(root(SNAN_NEG) == (SNAN_NEG | LUMI_VFP_QUIET));
    assert(root(QNAN_NEG) == QNAN_NEG);
}

static void test_made_values(void)
{
    assert(run(lumi_vfp_add, INF, NEG_INF) == LUMI_VFP_DEFAULT_NAN);
    assert(run(lumi_vfp_sub, NEG_INF, NEG_INF) == LUMI_VFP_DEFAULT_NAN);
    assert(run(lumi_vfp_mul, NEG_ZERO, INF) == LUMI_VFP_DEFAULT_NAN);
    assert(run(lumi_vfp_div, 0, NEG_ZERO) == LUMI_VFP_DEFAULT_NAN);
    assert(run(lumi_vfp_div, INF, NEG_INF) == LUMI_VFP_DEFAULT_NAN);
    assert(root(NEG_ONE) == LUMI_VFP_DEFAULT_NAN && root(NEG_INF) == LUMI_VFP_DEFAULT_NAN);
    assert(root(NEG_ZERO) == NEG_ZERO && root(0x40800000u) == 0x40000000u && root(INF) == INF);

    assert(run(lumi_vfp_div, ONE, NEG_ZERO) == NEG_INF && run(lumi_vfp_div, NEG_ONE, 0) == NEG_INF);
    assert(run(lumi_vfp_add, NEG_ZERO, NEG_ZERO) == NEG_ZERO && run(lumi_vfp_add, 0, NEG_ZERO) == 0);
    assert(run(lumi_vfp_sub, NEG_ZERO, NEG_ZERO) == 0 && run(lumi_vfp_sub, ONE, ONE) == 0);
    assert(run(lumi_vfp_mul, NEG_ONE, 0) == NEG_ZERO);
    assert(run(lumi_vfp_mul, 0x7F7FFFFFu, 0x40000000u) == INF); /* FLT_MAX * 2 */

    /* Subnormals are kept, not flushed. */
    assert(run(lumi_vfp_mul, 0x00800000u, 0x3F000000u) == 0x00400000u);
    assert(run(lumi_vfp_add, 1, 1) == 2 && run(lumi_vfp_sub, 1, 1) == 0);
    assert(run(lumi_vfp_div, 0x00000002u, 0x40000000u) == 1);

    /* Round to nearest, ties to even. */
    assert(run(lumi_vfp_add, ONE, 0x33800000u) == ONE);
    assert(run(lumi_vfp_add, 0x3F800001u, 0x33800000u) == 0x3F800002u);
    assert(run(lumi_vfp_div, ONE, 0x40400000u) == 0x3EAAAAABu); /* 1 / 3 */
}

static void test_conversions(void)
{
    assert(lumi_vfp_i32(lumi_vfp_float(LUMI_VFP_DEFAULT_NAN)) == 0 && lumi_vfp_i32(lumi_vfp_float(SNAN_NEG)) == 0);
    assert(lumi_vfp_i32(lumi_vfp_float(0x4F000000u)) == INT32_MAX); /* 2^31 */
    assert(lumi_vfp_i32(lumi_vfp_float(0x4EFFFFFFu)) == 2147483520);
    assert(lumi_vfp_i32(lumi_vfp_float(INF)) == INT32_MAX && lumi_vfp_i32(lumi_vfp_float(NEG_INF)) == INT32_MIN);
    assert(lumi_vfp_i32(lumi_vfp_float(0xCF000000u)) == INT32_MIN); /* -2^31 */
    assert(lumi_vfp_i32(lumi_vfp_float(0xCF000001u)) == INT32_MIN);
    assert(lumi_vfp_i32(1.9f) == 1 && lumi_vfp_i32(-1.9f) == -1 && lumi_vfp_i32(-0.5f) == 0);

    assert(lumi_vcvt_u32(lumi_vfp_float(LUMI_VFP_DEFAULT_NAN)) == 0);
    assert(lumi_vcvt_u32(-1.0f) == 0 && lumi_vcvt_u32(lumi_vfp_float(NEG_ZERO)) == 0);
    assert(lumi_vcvt_u32(0.99f) == 0 && lumi_vcvt_u32(3.7f) == 3);
    assert(lumi_vcvt_u32(lumi_vfp_float(0x4F7FFFFFu)) == 4294967040u);
    assert(lumi_vcvt_u32(lumi_vfp_float(0x4F800000u)) == UINT32_MAX && lumi_vcvt_u32(lumi_vfp_float(INF)) == UINT32_MAX);

    assert(lumi_wrap_i16(32768) == -32768 && lumi_wrap_i16(65535) == -1 && lumi_wrap_i16(-1) == -1);
    assert(lumi_wrap_i16(70000) == 4464 && lumi_wrap_i16(-32769) == 32767);
}

static void test_fused(void)
{
    /* (1 + 2^-12)^2 - (1 + 2^-11) = 2^-24 rounded once; a separate multiply
     * would round the product's 2^-24 away and give 0.
     */
    float a = lumi_vfp_float(0x3F800800u);

    assert(lumi_vfp_bits(lumi_fma(a, a, lumi_vfp_float(0xBF801000u))) == 0x33800000u);
    assert(lumi_vfp_bits(lumi_vfp_add(lumi_vfp_mul(a, a), lumi_vfp_float(0xBF801000u))) == 0);
}

int main(void)
{
    test_nan_operands();
    test_made_values();
    test_conversions();
    test_fused();
    puts("lumi_f32: VFP NaN operands, made values, conversions and fused multiply-add passed");
    return 0;
}
