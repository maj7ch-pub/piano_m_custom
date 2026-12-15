/* ARM-only continuation. Keep pre-memory work separate from application_run's
 * stack locals, float-capable module calls and initialized globals. The final
 * linker/binding must put lumi_application and its boot env/bus/layout in flash.
 * Tests must inspect the compiled prefix for FP accesses before boot_entry.
 */
#include "lumi_application.h"
#include "lumi_startup.h"

#if !defined(__arm__) || !defined(__thumb__)
#error "lumi_application_entry.c requires ARM Thumb"
#endif

static __attribute__((noreturn, noinline)) void after_memory(void)
{
    /* Stock's main loop never returns. An OK return can only come from a
     * test wait; it too is terminal at the device entry. */
    lumi_application_stop(lumi_application_run(&lumi_application));
}

__attribute__((noreturn)) void lumi_application_start(void)
{
    int status;

    status = lumi_boot_entry(lumi_application.boot_env);
    if (status != LUMI_KEYS_OK)
        lumi_application_stop(status);
    status = lumi_boot_memory_direct(lumi_application.boot_env);
    if (status != LUMI_KEYS_OK)
        lumi_application_stop(status);
    after_memory();
}
