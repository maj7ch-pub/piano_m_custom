#include "lumi_application.h"
#include "lumi_startup.h"
#include "lumi_diag.h"

#include <stddef.h>

typedef struct {
    int (*construct)(void);
    int status;
} constructor_call;

static void construct(void *context)
{
    constructor_call *call = context;

    call->status = call->construct();
}

static int valid(const lumi_application_binding *b)
{
    return b != NULL && b->start != NULL && b->boot != NULL && b->boot_env != NULL && b->construct != NULL &&
           b->leds != NULL && b->leds_env != NULL && b->nordic != NULL && b->nordic_env != NULL &&
           b->usb != NULL && b->usb_env != NULL && b->boot_env->sched != NULL &&
           b->boot_env->scan != NULL && b->boot_env->consumer != NULL &&
           b->boot_env->midi_in != NULL && b->boot_env->bus != NULL && b->boot_env->hooks != NULL &&
           b->boot_env->tasks != NULL;
}

#if defined(LUMI_DEVICE) && (defined(LUMI_DIAG_USB_CONNECT) || defined(LUMI_DIAG_USB_EARLY) || defined(LUMI_DIAG_USB_AFTER_LEDS))
#include "lumi_application_state.h"

void lumi_application_usb_wait(void *context, uint32_t ticks);

/* DIAGNOSTIC BUILD ONLY, not stock behaviour (docs/C93C_BRINGUP.md): USB is
 * connected once it has been started, without waiting for the Nordic's
 * 78 3D 32 01; the same writes as that command makes. A device that shows on
 * USB with this build has an application that runs this far. */
static void diag_usb_connect(void *sched)
{
    volatile uint32_t *dctl = (volatile uint32_t *)0x40040804u, *gahbcfg = (volatile uint32_t *)0x40040008u;

    *dctl = *dctl & ~0x2u;
    lumi_application_usb_wait(sched, 3);
    *gahbcfg = *gahbcfg | 0x1u;
    lumi_state_in.usb_connected = 1;
    lumi_state_in.usb_word = 0;
}
#endif

int lumi_application_run(const lumi_application_binding *b)
{
    constructor_call call;
    lumi_boot_task init;
    lumi_boot_env env;
    int status;

    if (!valid(b))
        return LUMI_KEYS_INVALID;
    env = *b->boot_env;
    call.construct = b->construct;
    call.status = LUMI_KEYS_INVALID;
    init.task = construct;
    init.context = &call;
    env.preinit = NULL;
    env.preinit_count = 0;
    env.init = &init;
    env.init_count = 1;

    b->start();
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_LOG)
    /* The cycle counter, from here. */
    LUMI_DIAG_REG(0xE000EDFCu) |= 0x01000000u;
    LUMI_DIAG_REG(0xE0001004u) = 0;
    LUMI_DIAG_REG(0xE0001000u) |= 1u;
#endif
    if ((status = lumi_boot_clocks(b->boot, &env)) != LUMI_KEYS_OK)
        return status;
    LUMI_DIAG_MARK(0x46);
    LUMI_DIAG_WORD(LUMI_DIAG_REG(0xE0001004u));
    if ((status = lumi_boot_constructors(&env)) != LUMI_KEYS_OK)
        return status;
    if (call.status != LUMI_KEYS_OK)
        return call.status;
    if ((status = lumi_boot_board(b->boot, &env)) != LUMI_KEYS_OK)
        return status;
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_USB_EARLY)
    /* DIAGNOSTIC BUILD ONLY: USB started and connected before the LED chip
     * and the Nordic link are, so a start that stops in either still shows
     * on USB. */
    if ((status = lumi_usb_start(b->usb, b->usb_env)) != LUMI_KEYS_OK)
        return status;
    diag_usb_connect(env.sched);
#endif
    LUMI_DIAG_MARK(0x7A);
    status = lumi_leds_start(b->leds, b->leds_env);
    LUMI_DIAG_MARK(0x7B);
    LUMI_DIAG_MARK(status);
    if (status != LUMI_KEYS_OK)
        return status;
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_USB_AFTER_LEDS)
    /* DIAGNOSTIC BUILD ONLY: the same between the LED chip's start and the
     * Nordic link's. */
    if ((status = lumi_usb_start(b->usb, b->usb_env)) != LUMI_KEYS_OK)
        return status;
    diag_usb_connect(env.sched);
#endif
    status = lumi_nordic_start(b->nordic, b->nordic_env);
    LUMI_DIAG_MARK(0x7C);
    LUMI_DIAG_MARK(status);
    if (status != LUMI_KEYS_OK)
        return status;
#if !(defined(LUMI_DEVICE) && (defined(LUMI_DIAG_USB_EARLY) || defined(LUMI_DIAG_USB_AFTER_LEDS)))
    if ((status = lumi_usb_start(b->usb, b->usb_env)) != LUMI_KEYS_OK)
        return status;
#endif
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_USB_CONNECT) && !defined(LUMI_DIAG_USB_EARLY)
    diag_usb_connect(env.sched);
#endif
    status = lumi_boot_late(&env);
    LUMI_DIAG_MARK(0x7D);
    LUMI_DIAG_MARK(status);
    if (status != LUMI_KEYS_OK)
        return status;
    return lumi_boot_main_loop(&env);
}

void lumi_application_usb_wait(void *context, uint32_t ticks)
{
    lumi_sched *sched = context;

    sched->delay = ticks;
    while (sched->delay != 0)
        ;
}

__attribute__((noreturn, noinline)) void lumi_application_stop(int status)
{
    if (lumi_application.refusal != NULL)
        lumi_application.refusal(status);
    for (;;)
        ;
}

#ifndef LUMI_DEVICE
static void refusal(int status)
{
    if (status != LUMI_KEYS_OK)
        lumi_application_stop(status);
}
#endif

/* The active state is the same binding used by boot, before any IRQ is enabled.
 * No lazy initialization or nullable/default handlers in these paths. */
void lumi_systick_interrupt(void)
{
    lumi_sched_tick(lumi_application.boot_env->sched);
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_LOG)
    lumi_diag_tick();
#endif
}

#ifndef LUMI_DEVICE
/* The device's is in lumi_scan.c: the conversion's code itself. */
void lumi_adc_interrupt(void)
{
    const lumi_boot_env *env = lumi_application.boot_env;
    const lumi_boot_bus *bus = env->bus;
    const lumi_scan_bus scan_bus = {bus->context, bus->read, bus->write};

    lumi_scan_eoc(env->scan, &scan_bus);
}
#endif

#ifndef LUMI_DEVICE
/* The device's is in lumi_nordic.c: the edge's code itself. */
void lumi_link_select_interrupt(void)
{
    refusal(lumi_nordic_select(lumi_application.nordic, lumi_application.nordic_env));
}
#endif

#ifndef LUMI_DEVICE
/* The device's is in lumi_leds.c: the handler itself. */
void lumi_led_dma_interrupt(void)
{
    refusal(lumi_leds_irq(lumi_application.leds, lumi_application.leds_env));
}
#endif

void lumi_nordic_rearm_interrupt(void)
{
#ifdef LUMI_DEVICE
    (void)lumi_nordic_dma(lumi_application.nordic, lumi_application.nordic_env);
#else
    refusal(lumi_nordic_dma(lumi_application.nordic, lumi_application.nordic_env));
#endif
}

#ifndef LUMI_DEVICE
/* The device's is in lumi_usb.c: the handler itself. */
void lumi_usb_interrupt(void)
{
    refusal(lumi_usb_irq(lumi_application.usb, lumi_application.usb_env));
}
#endif
