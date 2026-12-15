/* Shared program-view algorithms for the typed VM and address-bus entries.
 * A view holds {header pointer, capacity}. Access callbacks keep each view's
 * current representation; neither its header nor the destination size is
 * cached across the byte-copy loop. */
#ifndef LUMI_VM_PROGRAM_CORE_H
#define LUMI_VM_PROGRAM_CORE_H

#include <stdint.h>

typedef struct {
    void *context;
    uint32_t (*word)(void *context, uint32_t view, unsigned int field);
    uint32_t (*read)(void *context, uint32_t view, uint32_t at, unsigned int size);
    void (*write)(void *context, uint32_t at, unsigned int size, uint32_t value);
    int (*running)(void *context);
} lumi_vm_program_access;

/* Stock 0x08025E18: a header size below 10 returns 10 WITHOUT a capacity
 * read. Otherwise capacity can reduce the result below 10, even to zero. */
static inline uint32_t lumi_vm_program_size_core(const lumi_vm_program_access *access, uint32_t view)
{
    uint32_t header = access->word(access->context, view, 0);
    uint32_t size = access->read(access->context, view, header + 2, 2), capacity;

    if (size <= 9)
        return 10;
    capacity = access->word(access->context, view, 4);
    return capacity < size ? capacity : size;
}

/* Stock 0x08025E2E: the checksum reads the header pointer again after size,
 * and reads the stored halfword only after every included byte. */
static inline int lumi_vm_program_valid_core(const lumi_vm_program_access *access, uint32_t view)
{
    uint32_t size = lumi_vm_program_size_core(access, view);
    uint32_t header = access->word(access->context, view, 0), sum = size & 0xFFFFu, i;

    for (i = 2; i < size && access->running(access->context); ++i)
        sum = (access->read(access->context, view, header + i, 1) + 3 * sum) & 0xFFFFu;
    return access->read(access->context, view, header, 2) == sum;
}

/* Stock 0x08028A60: n is fixed at entry; bytes beyond 7200 are skipped, not
 * read. Destination size is reevaluated after each source-byte read, so the
 * partly copied size bytes affect which comparisons invalidate the heap. */
static inline void lumi_vm_program_copy_core(const lumi_vm_program_access *access,
                                             uint32_t object, uint32_t destination, uint32_t source)
{
    uint32_t n = lumi_vm_program_size_core(access, source), i, header, byte;

    for (i = 0; i != n && access->running(access->context); ++i) {
        if (i >= 0x1C20)
            continue;
        header = access->word(access->context, source, 0);
        byte = access->read(access->context, source, header + i, 1);
        if (i < lumi_vm_program_size_core(access, destination) &&
            access->read(access->context, destination, object + i, 1) != byte)
            access->write(access->context, object + 0x1F54, 4, 0);
        access->write(access->context, object + i, 1, byte);
    }
    access->write(access->context, object + 0x28C2, 1, 1);
}

#endif
