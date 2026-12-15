#include "lumi_expression.h"

#include <stddef.h>

static uint32_t rate(uint16_t setting, float base, float factor, float zero,
                     float maximum_duration, uint32_t full_scale_q8)
{
    float duration = base, quotient;
    uint16_t i;

    if (setting == 1)
        duration = zero;
    else
        for (i = 1; i < setting; ++i)
            duration *= factor;
    if (duration > maximum_duration)
        duration = maximum_duration;
    quotient = (float)full_scale_q8 / duration;
    if (quotient >= (float)full_scale_q8)
        return full_scale_q8;
    return quotient < 1.0f ? 1u : (uint32_t)quotient;
}

int lumi_expression_init(lumi_expression *mapping, const lumi_expression_config *config)
{
    lumi_expression result;

    if (mapping == NULL || config == NULL ||
        config->velocity_max > 127 || config->velocity_min >= config->velocity_max ||
        config->pressure_max > 127 || config->pressure_min >= config->pressure_max ||
        config->bend_max > 8192 || config->bend_min >= config->bend_max ||
        config->pressure_throttle < 1 || config->pressure_throttle > 24 ||
        config->bend_throttle < 1 || config->bend_throttle > 24 ||
        config->pitch_range < 1 || config->pitch_range > 96)
        return 0;
    result.config = *config;
    result.pressure_reciprocal_q20 = (1u << 20) / (config->pressure_max - config->pressure_min);
    result.bend_reciprocal_q17 = (1u << 17) / (config->bend_max - config->bend_min);
    result.pressure_rate_q8 = rate(config->pressure_throttle, 8.111f, 1.233f, 0.001f,
                                  1000.0f, 127u << 8);
    result.bend_rate_q8 = rate(config->bend_throttle, 16.30f, 1.322f, 0.0001f,
                              10000.0f, 8192u << 8);
    *mapping = result;
    return 1;
}

uint8_t lumi_expression_velocity(const lumi_expression *mapping, uint8_t input)
{
    int64_t v = input > 127 ? 127 : input;
    int64_t polynomial = ((7 * v - 1575) * v + 133750) * v - 132182;
    int64_t result = mapping->config.velocity_min +
                     (mapping->config.velocity_max - mapping->config.velocity_min) *
                     polynomial / 5789574;

    return (uint8_t)(result < 1 ? 1 : result > 127 ? 127 : result);
}

uint8_t lumi_expression_pressure(const lumi_expression *mapping, uint8_t input)
{
    int64_t delta = (int64_t)input - mapping->config.pressure_min;
    int64_t result;

    if (delta <= 0)
        return 0;
    result = delta * 127 * mapping->pressure_reciprocal_q20 / (1u << 20);
    return (uint8_t)(result > 127 ? 127 : result);
}

uint16_t lumi_expression_bend(const lumi_expression *mapping, uint16_t input)
{
    int32_t delta = ((int32_t)(input > 16383 ? 16383 : input) - 8192) *
                    mapping->config.pitch_range;
    int64_t magnitude, result;

    magnitude = delta < 0 ? -(int64_t)delta : delta;
    if (magnitude > 8192)
        magnitude = 8192;
    if (magnitude < mapping->config.bend_min)
        magnitude = 0;
    else
        magnitude = (magnitude - mapping->config.bend_min) * 8192 *
                    mapping->bend_reciprocal_q17 / (1u << 17);
    if (magnitude > 8192)
        magnitude = 8192;
    result = 8192 + (delta < 0 ? -magnitude : magnitude);
    return (uint16_t)(result > 16383 ? 16383 : result);
}

uint32_t lumi_expression_slew_q8(uint32_t current_q8, uint16_t goal,
                                uint32_t rate_q8, uint32_t elapsed_ms)
{
    uint32_t target = (uint32_t)(goal > 16383 ? 16383 : goal) << 8;
    uint32_t distance;
    uint64_t allowance = (uint64_t)rate_q8 * elapsed_ms;

    if (current_q8 > (16383u << 8))
        current_q8 = 16383u << 8;
    distance = target > current_q8 ? target - current_q8 : current_q8 - target;
    if (allowance >= distance)
        return target;
    return target > current_q8 ? current_q8 + (uint32_t)allowance :
                                current_q8 - (uint32_t)allowance;
}
