/* Offline test dispatch only. No proprietary defaults are linked into C. */
#include "lumi_construct_native.h"
#include "lumi_config_shared.h"

static uint32_t read_bus(void *context, uint32_t at, unsigned int size)
{
    const lumi_construct_native_env *env = context;
    return env->body->read(env->body->context, at, size);
}

static void write_bus(void *context, uint32_t at, unsigned int size, uint32_t value)
{
    const lumi_construct_native_env *env = context;
    env->body->write(env->body->context, at, size, value);
}

uint32_t config_shared_call_fixture(void *context, lumi_construct_call role,
                                    uint32_t a, uint32_t b, uint32_t c)
{
    const lumi_address_bus bus = {context, read_bus, write_bus};
    const lumi_config_shared_env env = {&bus, 0x080300ACu};
    (void)b;
    (void)c;
    if (role == 9)
        lumi_config_shared_repair(&env);
    else if (role == 10)
        lumi_config_shared_announce(&env);
    else
        lumi_config_shared_clear_flags(&bus, a);
    return 0;
}
