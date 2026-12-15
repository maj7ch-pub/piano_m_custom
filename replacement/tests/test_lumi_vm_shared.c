#include "lumi_vm_shared.h"
#include "lumi_queue_shared.h"
#include "lumi_queue.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define RAM 0x20000000u
#define OBJECT 0x20001750u
#define QUEUE 0x20015000u
#define BUFFER 0x20016000u

static uint8_t memory[0x20000];
static uint32_t reads, writes, tick_reads;

static uint32_t read_bus(void *context, uint32_t at, unsigned int size)
{
    unsigned int i;
    uint32_t result = 0;
    assert(context == memory && (size == 1 || size == 2 || size == 4));
    assert(at - RAM < sizeof memory && size <= sizeof memory - (at - RAM));
    ++reads;
    tick_reads += at == 0x200102F8u;
    for (i = 0; i < size; ++i)
        result |= (uint32_t)memory[at - RAM + i] << (8 * i);
    return result;
}

static void write_bus(void *context, uint32_t at, unsigned int size, uint32_t value)
{
    unsigned int i;
    assert(context == memory && (size == 1 || size == 2 || size == 4));
    assert(at - RAM < sizeof memory && size <= sizeof memory - (at - RAM));
    ++writes;
    for (i = 0; i < size; ++i)
        memory[at - RAM + i] = (uint8_t)(value >> (8 * i));
}

static const lumi_address_bus bus = {memory, read_bus, write_bus};

static void queue(uint16_t size, uint16_t read, uint16_t write)
{
    write_bus(memory, 0x2000006Cu, 4, QUEUE);
    write_bus(memory, QUEUE, 4, BUFFER);
    write_bus(memory, QUEUE + 4, 2, size);
    write_bus(memory, QUEUE + 6, 2, read);
    write_bus(memory, QUEUE + 8, 2, write);
}

static void test_invalid(void)
{
    lumi_address_bus incomplete = bus;
    reads = writes = 0;
    assert(lumi_vm_reset_shared(NULL, OBJECT) == LUMI_KEYS_INVALID);
    assert(lumi_vm_commit_shared(NULL) == LUMI_KEYS_INVALID);
    assert(lumi_vm_power_shared(NULL, 1) == LUMI_KEYS_INVALID);
    assert(lumi_queue_sysex_shared(NULL, QUEUE, memory, 9) == 0);
    assert(lumi_queue_sysex_shared(&bus, QUEUE, NULL, 9) == 0);
    incomplete.read = NULL;
    assert(lumi_vm_reset_shared(&incomplete, OBJECT) == LUMI_KEYS_INVALID);
    assert(lumi_vm_commit_shared(&incomplete) == LUMI_KEYS_INVALID);
    assert(lumi_vm_power_shared(&incomplete, 1) == LUMI_KEYS_INVALID);
    incomplete = bus;
    incomplete.write = NULL;
    assert(lumi_vm_reset_shared(&incomplete, OBJECT) == LUMI_KEYS_INVALID);
    assert(lumi_queue_sysex_shared(&incomplete, QUEUE, memory, 9) == 0);
    assert(reads == 0 && writes == 0);
}

static void test_reset_and_reuse(void)
{
    static const uint8_t power[12] = {4, 0xF0, 0, 0x21, 4, 0x10, 0x78, 0x3D, 7, 0x34, 0, 0xF7};
    unsigned int i;
    memset(memory, 0xA5, sizeof memory);
    queue(64, 0, 0);
    write_bus(memory, 0x200102F8u, 4, 0xFFFFFFFFu);
    write_bus(memory, OBJECT + 0x2BA0, 4, 0xFFFFFFFFu);
    write_bus(memory, OBJECT + 0x2BA4, 4, 0xFFFFFFFFu);
    write_bus(memory, OBJECT + 0x28BC, 2, 0);
    write_bus(memory, OBJECT + 0x28BE, 2, 11);
    reads = writes = tick_reads = 0;
    assert(lumi_vm_reset_shared(&bus, OBJECT) == LUMI_KEYS_OK);
    assert(tick_reads == 1);
    for (i = 0; i < 8000; ++i)
        assert(memory[OBJECT - RAM + i] == 0);
    assert(memory[OBJECT - RAM - 1] == 0xA5);
    assert(memory[OBJECT - RAM + 8000] == 0xA5); /* header pointer kept */
    assert(read_bus(memory, OBJECT + 0x28B8, 4) == 1999);
    assert(read_bus(memory, OBJECT + 0x28BC, 2) == 0xFFFF);
    assert(read_bus(memory, OBJECT + 0x28BE, 2) == 10);
    assert(read_bus(memory, OBJECT + 0x28C0, 2) == 300);
    assert(read_bus(memory, OBJECT + 0x2BA0, 4) == 1998);
    assert(read_bus(memory, OBJECT + 0x2BA4, 4) == 0);
    assert(memory[0x3800] == 0xA5 && memory[0x3801] == 0); /* head kept, count reset */
    assert(memory[0x4012] == 0 && memory[0x4013] == 1 && memory[0x4014] == 0);
    for (i = 0; i < 48; ++i) {
        assert(read_bus(memory, OBJECT + 0x1FB4 + 4 * i, 4) == 0xFF000000u);
        assert(read_bus(memory, 0x2001036Cu + 4 * i, 4) == 0xFF000000u);
    }
    assert(memcmp(memory + (BUFFER - RAM), power, sizeof power) == 0);
    assert(read_bus(memory, QUEUE + 8, 2) == 12);
    write_bus(memory, OBJECT + 0x28BE, 2, 0x1234);
    write_bus(memory, OBJECT + 0x28C0, 2, 0x5678);
    assert(lumi_vm_reset_shared(&bus, OBJECT) == LUMI_KEYS_OK);
    assert(read_bus(memory, OBJECT + 0x28BE, 2) == 0x1234); /* ACK already FFFF */
    assert(read_bus(memory, OBJECT + 0x28C0, 2) == 0x5678);
    assert(read_bus(memory, QUEUE + 8, 2) == 24);
}

static void test_commit_gate_and_power_byte(void)
{
    uint32_t before;
    write_bus(memory, 0x2000FA5Au, 1, 5);
    before = writes;
    assert(lumi_vm_commit_shared(&bus) == LUMI_KEYS_OK && writes == before);
    queue(12, 0, 0);
    assert(lumi_vm_power_shared(&bus, 0xFFFFFFFFu) == LUMI_KEYS_OK);
    assert(memory[0xFA88] == 0xFE && read_bus(memory, QUEUE + 8, 2) == 0);
}

static void test_queue_typed_domain(void)
{
    uint8_t message[40], bytes[64];
    const uint16_t lengths[] = {0, 1, 2, 3, 4, 5, 6, 9, 39, 0x8000, 0xFFFF};
    lumi_queue typed;
    unsigned int i, j, wrap;
    for (i = 0; i < sizeof message; ++i)
        message[i] = (uint8_t)(0x80 + i);
    for (i = 0; i < sizeof lengths / sizeof lengths[0]; ++i)
        for (wrap = 0; wrap < 2; ++wrap) {
            memset(bytes, 0xA5, sizeof bytes);
            memset(memory + (BUFFER - RAM), 0xA5, sizeof bytes);
            lumi_queue_init(&typed, bytes, sizeof bytes);
            typed.read = (uint16_t)(wrap ? 40 : 0);
            typed.write = (uint16_t)(wrap ? 60 : 0);
            queue(sizeof bytes, typed.read, typed.write);
            assert(lumi_queue_sysex_shared(&bus, QUEUE, message, lengths[i]) ==
                   lumi_queue_push_sysex(&typed, message, lengths[i]));
            assert(read_bus(memory, QUEUE + 8, 2) == typed.write);
            for (j = 0; j < sizeof bytes; ++j)
                assert(memory[BUFFER - RAM + j] == bytes[j]);
        }
}

#define VIEW 0x2001B000u
#define SOURCE 0x20008000u

static void program_view(uint16_t size, uint32_t capacity)
{
    write_bus(memory, VIEW, 4, SOURCE);
    write_bus(memory, VIEW + 4, 4, capacity);
    write_bus(memory, SOURCE + 2, 2, size);
}

static void test_program_queries(void)
{
    lumi_address_bus read_only = bus;
    uint32_t sum, i;

    read_only.write = NULL;
    reads = writes = 0;
    assert(lumi_vm_program_size_shared(NULL, VIEW) == 0);
    assert(lumi_vm_program_valid_shared(NULL, VIEW) == 0);
    assert(lumi_vm_program_copy_shared(NULL, OBJECT, VIEW) == LUMI_KEYS_INVALID);
    assert(lumi_vm_program_copy_shared(&read_only, OBJECT, VIEW) == LUMI_KEYS_INVALID);
    assert(reads == 0 && writes == 0);
    program_view(9, 0);
    reads = 0;
    assert(lumi_vm_program_size_shared(&read_only, VIEW) == 10 && reads == 2);
    program_view(10, 0);
    reads = 0;
    assert(lumi_vm_program_size_shared(&read_only, VIEW) == 0 && reads == 3);
    write_bus(memory, SOURCE, 2, 0);
    assert(lumi_vm_program_valid_shared(&read_only, VIEW));
    program_view(32, 2);
    write_bus(memory, SOURCE, 2, 2);
    assert(lumi_vm_program_size_shared(&read_only, VIEW) == 2);
    assert(lumi_vm_program_valid_shared(&read_only, VIEW));
    program_view(32, 8000);
    for (i = 4; i < 32; ++i)
        memory[SOURCE - RAM + i] = (uint8_t)(i * 9);
    sum = 32;
    for (i = 2; i < 32; ++i)
        sum = (sum * 3 + memory[SOURCE - RAM + i]) & 0xFFFFu;
    write_bus(memory, SOURCE, 2, sum);
    assert(lumi_vm_program_valid_shared(&read_only, VIEW));
    memory[SOURCE - RAM + 31] ^= 1;
    assert(!lumi_vm_program_valid_shared(&read_only, VIEW));
}

static void test_program_copy(void)
{
    unsigned int i;

    memset(memory, 0xA5, sizeof memory);
    program_view(7201, 8000);
    write_bus(memory, OBJECT + 0x1F40, 4, OBJECT);
    write_bus(memory, OBJECT + 0x1F44, 4, 8000);
    assert(lumi_vm_program_copy_shared(&bus, OBJECT, VIEW) == LUMI_KEYS_OK);
    assert(memcmp(memory + (OBJECT - RAM), memory + (SOURCE - RAM), 7200) == 0);
    assert(memory[OBJECT - RAM + 7200] == 0xA5);
    assert(read_bus(memory, OBJECT + 0x1F54, 4) == 0);
    assert(memory[OBJECT - RAM + 0x28C2] == 1 && memory[OBJECT - RAM + 0x28C3] == 0xA5);
    program_view(32, 8000);
    memcpy(memory + (OBJECT - RAM), memory + (SOURCE - RAM), 32);
    write_bus(memory, OBJECT + 0x1F54, 4, 0x12345678);
    assert(lumi_vm_program_copy_shared(&bus, OBJECT, VIEW) == LUMI_KEYS_OK);
    assert(read_bus(memory, OBJECT + 0x1F54, 4) == 0x12345678);
    memory[OBJECT - RAM + 31] ^= 1;
    assert(lumi_vm_program_copy_shared(&bus, OBJECT, VIEW) == LUMI_KEYS_OK);
    assert(read_bus(memory, OBJECT + 0x1F54, 4) == 0);
    write_bus(memory, OBJECT + 0x1F44, 4, 0);
    write_bus(memory, OBJECT + 0x1F54, 4, 0x12345678);
    memory[OBJECT - RAM + 31] ^= 1;
    assert(lumi_vm_program_copy_shared(&bus, OBJECT, VIEW) == LUMI_KEYS_OK);
    assert(read_bus(memory, OBJECT + 0x1F54, 4) == 0x12345678); /* size clamps to 0 */
    program_view(32, 0);
    memory[OBJECT - RAM + 0x28C2] = 0;
    reads = writes = 0;
    assert(lumi_vm_program_copy_shared(&bus, OBJECT, VIEW) == LUMI_KEYS_OK);
    assert(reads == 3 && writes == 1 && memory[OBJECT - RAM + 0x28C2] == 1);
    for (i = 32; i < 64; ++i)
        assert(memory[OBJECT - RAM + i] == 0xA5);
}

int main(void)
{
    test_invalid();
    test_reset_and_reuse();
    test_commit_gate_and_power_byte();
    test_queue_typed_domain();
    test_program_queries();
    test_program_copy();
    puts("lumi_vm_shared: reset, holes, ACK reuse, seed carry, commit, power, queue wrap and API validation passed");
    puts("lumi_vm_program_shared: small-header/capacity branches, checksum, copy limit, heap and enable passed");
    return 0;
}
