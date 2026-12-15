/* Offline test operations: role 2=size, 5=valid, 9=copy; not constructor roles. */
#include "lumi_construct_native.h"
#include "lumi_vm_shared.h"

uint32_t vm_program_call_fixture(const lumi_construct_native_env *input, lumi_construct_call operation,
                                 uint32_t a, uint32_t b, uint32_t c)
{
    const lumi_address_bus bus = {input->body->context, input->body->read, input->body->write};
    (void)c;
    if (operation == 2)
        return lumi_vm_program_size_shared(&bus, a);
    if (operation == 5)
        return (uint32_t)lumi_vm_program_valid_shared(&bus, a);
    return (uint32_t)lumi_vm_program_copy_shared(&bus, a, b);
}
