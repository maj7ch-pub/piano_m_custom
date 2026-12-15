#include "lumi_checks.h"
#include "lumi_periodic.h"

#include <stddef.h>

#include "lumi_f32.h"
#include "lumi_fix.h"

int lumi_periodic_sides(const lumi_periodic_env *env)
{
    static const uint8_t header[7] = {0xF0, 0x00, 0x21, 0x10, 0x71, 0x40, 0x00};
    uint8_t message[LUMI_PERIODIC_SIDES_LENGTH]; /* every byte written below */
    uint32_t value;
    unsigned int i;

    LUMI_REQUIRE(env != NULL && env->state71 != NULL && env->pairs != NULL && env->hooks != NULL, LUMI_KEYS_INVALID);
    if (*env->state71 == 0)
        return LUMI_KEYS_OK;
    for (i = 0; i < sizeof header; ++i)
        message[i] = header[i];
    for (i = 0; i < 2 * LUMI_SENSOR_KEYS; ++i) {
        value = lumi_vcvt_u32(env->pairs[i / 2].side[i % 2]);
        /* Stock 0x08022804: bits 7-14, unmasked. Fixed: bits 7-13, a data byte. */
        message[7 + 2 * i] = (uint8_t)(LUMI_FIX_T29 ? (value >> 7) & 0x7F : value >> 7);
        message[8 + 2 * i] = (uint8_t)(value & 0x7F);
    }
    message[LUMI_PERIODIC_SIDES_LENGTH - 1] = 0xF7;
    return env->hooks->send(env->hooks->context, message, LUMI_PERIODIC_SIDES_LENGTH);
}

int lumi_periodic_poll(const lumi_periodic_env *env)
{
    static const uint8_t poll[8] = {0xF0, 0x00, 0x21, 0x10, 0x78, 0x3C, 0x2D, 0xF7};
    uint8_t state[7] = {0xF0, 0x00, 0x21, 0x10, 0x51, 0x00, 0xF7};
    int status;

    LUMI_REQUIRE(env != NULL && env->nordic != NULL && env->hooks != NULL, LUMI_KEYS_INVALID);
    lumi_queue_push_sysex(env->nordic, poll, sizeof poll);
    status = env->hooks->usb_active(env->hooks->context, &state[5]);
    if (status != LUMI_KEYS_OK)
        return status;
    lumi_queue_push_sysex(env->nordic, state, sizeof state);
    return LUMI_KEYS_OK;
}

int lumi_periodic_heartbeat(const lumi_periodic_env *env)
{
    static const uint8_t heartbeat[6] = {0xF0, 0x00, 0x21, 0x10, 0x50, 0xF7};

    LUMI_REQUIRE(env != NULL && env->nordic != NULL, LUMI_KEYS_INVALID);
    lumi_queue_push_sysex(env->nordic, heartbeat, sizeof heartbeat);
    return LUMI_KEYS_OK;
}
