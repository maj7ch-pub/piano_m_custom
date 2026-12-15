#include "lumi_checks.h"
#include "lumi_service.h"
#include "lumi_diag.h"

#include <stddef.h>

#if defined(LUMI_DEVICE) && !defined(LUMI_THROUGH_BUS)
#include "lumi_live.h"
/* On the device the hooks are the live ones: called direct. */
#define QUEUE_USED lumi_queue_used_inline
#define HOOK_USB(h) lumi_live_usb((h)->context)
#define HOOK_NORDIC(h, tick) lumi_live_nordic((h)->context, tick)
#define HOOK_VM(h, tick) lumi_live_vm((h)->context, tick)
#else
#define QUEUE_USED lumi_queue_used
#define HOOK_USB(h) (h)->usb((h)->context)
#define HOOK_NORDIC(h, tick) (h)->nordic((h)->context, tick)
#define HOOK_VM(h, tick) (h)->vm((h)->context, tick)
#endif

void lumi_service_init(lumi_service *service)
{
    service->tick = 0;
    service->phase = 0;
    service->timer_set = 0;
#if LUMI_FIX_T27_STATE
    service->lost_half = 0;
    service->lost_seen = 0;
#endif
}

/* TIM4 and the NVIC set-up, the first time only. */
static __attribute__((noinline)) void timer_setup(lumi_service *service, const lumi_service_bus *bus)
{
    service->timer_set = 1;
    bus->write(bus->context, LUMI_SERVICE_TIM4_PSC, 0x1C2);
    bus->write(bus->context, LUMI_SERVICE_TIM4_CR1, bus->read(bus->context, LUMI_SERVICE_TIM4_CR1) | 0x81);
    bus->write(bus->context, LUMI_SERVICE_TIM4_DIER, bus->read(bus->context, LUMI_SERVICE_TIM4_DIER) | 1);
    bus->write(bus->context, LUMI_SERVICE_NVIC_ICPR0, 1u << 30);
    bus->write_byte(bus->context, LUMI_SERVICE_NVIC_IPR30, 0x50);
}

/* Stock 0x0802D4FC: a free-running count the VM part reads for its time budget. */
static void timer(lumi_service *service, const lumi_service_bus *bus)
{
    LUMI_REG_WRITE(bus, LUMI_SERVICE_TIM4_CNT, 0);
    if (service->timer_set != 0)
        return;
    timer_setup(service, bus);
}

int lumi_service_task(lumi_service *service, const lumi_service_env *env)
{
    const lumi_service_hooks *hooks;
    int status;

    LUMI_REQUIRE(service != NULL && env != NULL && env->clock != NULL && env->events != NULL &&
                     env->nordic != NULL && env->nordic_enabled != NULL && env->bus != NULL && env->hooks != NULL,
                 LUMI_KEYS_INVALID);
#if LUMI_FIX_T27_STATE
    LUMI_REQUIRE(!LUMI_FIX_T27 || env->lost != NULL, LUMI_KEYS_INVALID);
#endif
    hooks = env->hooks;
    if (service->phase == 0) {
        /* Stock 0x0802D600. */
        service->tick = service->tick + 1;
#if LUMI_FIX_T27_STATE
        if (LUMI_FIX_T27) {
            /* LUMI_FIX_T27: two lost calls are a ms the calls did not count. */
            uint32_t lost = *env->lost, n = lost - service->lost_seen + service->lost_half;

            service->lost_seen = lost;
            service->lost_half = (uint8_t)(n & 1);
            service->tick = service->tick + (n >> 1);
        }
#endif
        LUMI_DIAG_SCHED_COUNT(phase_a);
        lumi_clock_ms(env->clock, env->events);
    } else {
        status = HOOK_USB(hooks);
        if (status != LUMI_KEYS_OK)
            return status;
    }
    /* Stock 0x0802D4E8. */
    if (*env->nordic_enabled != 0 && QUEUE_USED(env->nordic) > 3) {
        status = HOOK_NORDIC(hooks, service->tick);
        if (status != LUMI_KEYS_OK)
            return status;
    }
    timer(service, env->bus);
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_SCHED)
    {
        uint32_t start = lumi_diag_sched_now();

        status = HOOK_VM(hooks, service->tick);
        lumi_diag_sched_vm(start);
    }
#else
    status = HOOK_VM(hooks, service->tick);
#endif
    if (status != LUMI_KEYS_OK)
        return status;
    /* Stock 0x0802D72C, also after the glide flush. */
    service->phase = (uint8_t)(service->phase ^ 1);
    return LUMI_KEYS_OK;
}
