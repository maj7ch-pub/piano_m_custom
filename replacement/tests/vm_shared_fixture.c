/* Offline test adapter only. No initializer or scripted VM callee. */
#include "lumi_construct_native.h"
#include "lumi_vm_shared.h"

uint32_t vm_shared_call_fixture(const lumi_construct_native_env *input, lumi_construct_call role,
                                uint32_t a, uint32_t b, uint32_t c)
{
    const lumi_address_bus bus = {input->body->context, input->body->read, input->body->write};
    (void)b;
    (void)c;
    if (role == LUMI_CONSTRUCT_PROGRAM_LOAD) /* test operation 9: RESET, not load */
        return (uint32_t)lumi_vm_reset_shared(&bus, a);
    if (role == LUMI_CONSTRUCT_UI) /* test operation 10: COMMIT, not UI */
        return (uint32_t)lumi_vm_commit_shared(&bus);
    return (uint32_t)lumi_vm_power_shared(&bus, a); /* test operation 11 */
}
