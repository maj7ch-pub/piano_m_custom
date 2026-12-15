#include "lumi_lighting.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define RAM 0x20000000u
#define SOURCE 0x90000123u /* deliberately relocated and unaligned */
#define UI 0x20011C68u
#define UI_GUARD 0x200110C4u
#define CONFIG_GUARD 0x20001264u

static uint8_t ram[0x20000], defaults[LUMI_CONFIG_TABLE_BYTES];
static unsigned int reads, writes;
static uint32_t ui_log[40][4];
static unsigned int logged;

static void note(uint32_t kind, uint32_t at, unsigned int size, uint32_t value)
{
    if (at == UI_GUARD || at == 0x200102F8u || (at >= UI && at < UI + 0x40) ||
        (at >= 0x20010458u && at <= 0x20010460u)) {
        assert(logged < 40);
        ui_log[logged][0] = kind;
        ui_log[logged][1] = at;
        ui_log[logged][2] = size;
        ui_log[logged++][3] = value;
    }
}

static uint32_t read_bus(void *context, uint32_t at, unsigned int size)
{
    const uint8_t *bytes;
    uint32_t value = 0;
    unsigned int i;
    assert(context == ram);
    ++reads;
    if (at - RAM < sizeof ram && size <= sizeof ram - (at - RAM))
        bytes = ram + (at - RAM);
    else {
        assert(at - SOURCE < sizeof defaults && size <= sizeof defaults - (at - SOURCE));
        bytes = defaults + (at - SOURCE);
    }
    for (i = 0; i < size; ++i)
        value |= (uint32_t)bytes[i] << (8 * i);
    note(0, at, size, value);
    return value;
}

static void write_bus(void *context, uint32_t at, unsigned int size, uint32_t value)
{
    unsigned int i;
    assert(context == ram);
    assert(at - RAM < sizeof ram && size <= sizeof ram - (at - RAM));
    ++writes;
    note(1, at, size, value);
    for (i = 0; i < size; ++i)
        ram[at - RAM + i] = (uint8_t)(value >> (8 * i));
}

static const lumi_address_bus bus = {ram, read_bus, write_bus};
static const lumi_config_shared_env env = {&bus, SOURCE};

static void setup(void)
{
    memset(ram, 0xA5, sizeof ram);
    lumi_config_defaults_image(defaults);
    logged = 0;
    write_bus(ram, CONFIG_GUARD, 4, 2);
    write_bus(ram, UI_GUARD, 4, 0x80000000u);
    write_bus(ram, 0x200102F8u, 4, 0xFFFFFE00u);
    write_bus(ram, 0x20010458u, 4, 1);
    write_bus(ram, 0x2001045Cu, 4, 0x10000001u);
    write_bus(ram, 0x20010460u, 4, 1);
    logged = reads = writes = 0;
}

static void test_invalid(void)
{
    lumi_address_bus incomplete = bus;
    lumi_config_shared_env missing = {NULL, SOURCE};
    assert(lumi_lighting_ui_shared(NULL) == LUMI_KEYS_INVALID);
    assert(lumi_lighting_ui_shared(&missing) == LUMI_KEYS_INVALID);
    assert(lumi_config_shared_singleton(NULL) == 0);
    assert(lumi_config_shared_singleton(&missing) == 0);
    assert(lumi_config_shared_value(NULL, LUMI_CONFIG_OBJECT, 4) == 0);
    incomplete.write = NULL;
    missing.bus = &incomplete;
    assert(lumi_lighting_ui_shared(&missing) == LUMI_KEYS_INVALID);
    assert(lumi_config_shared_value(&incomplete, LUMI_CONFIG_OBJECT, 4) == 0);
    incomplete.write = write_bus;
    incomplete.read = NULL;
    assert(lumi_lighting_ui_shared(&missing) == LUMI_KEYS_INVALID);
    assert(lumi_config_shared_singleton(&missing) == 0);
    assert(reads == 0 && writes == 0);
    lumi_config_defaults_image(NULL);
}

static void test_first_use_and_typed_view(void)
{
    lumi_lighting typed;
    lumi_lighting_env typed_env = {0};
    lumi_config config;
    unsigned int i;
    setup();
    assert(lumi_lighting_ui_shared(&env) == LUMI_KEYS_OK);
    assert(logged == 27);
    assert(ui_log[0][0] == 0 && ui_log[0][1] == 0x200102F8u);
    assert(ui_log[1][0] == 0 && ui_log[1][1] == UI_GUARD);
    assert(ui_log[18][0] == 1 && ui_log[18][1] == UI + 0x38);
    assert(ui_log[19][0] == 0 && ui_log[19][1] == 0x2001045Cu);
    assert(ui_log[22][0] == 0 && ui_log[22][1] == 0x20010458u);
    for (i = 2; i < 18; ++i)
        assert(ui_log[i][0] == 1 && ui_log[i][2] == 4);
    assert(memcmp(ram + (LUMI_CONFIG_OBJECT - RAM), defaults, sizeof defaults) == 0);
    assert(memcmp(ram + (LUMI_CONFIG_OBJECT - RAM + 0x85C), defaults, sizeof defaults) == 0);
    for (i = 0; i < 32; ++i) {
        const uint8_t *slot = ram + (LUMI_CONFIG_OBJECT - RAM + 0x10B8 + 0x134 * i);
        unsigned int j;
        assert(slot[0] == 0xA5 && slot[0x22] == 0xA5);
        for (j = 1; j < 0x134; ++j)
            if (j != 0x22)
                assert(slot[j] == 0);
    }
    assert(ram[LUMI_CONFIG_OBJECT - RAM + 0x373B] == 0xA5);
    assert(ram[0xFA3E] == 4 && ram[0xFA40] == 4);
    memset(&typed, 0xA5, sizeof typed);
    typed.ui_guard = 0x80000000u;
    lumi_config_init(&config);
    typed_env.config = &config.table;
    typed_env.tick = 0xFFFFFE00u;
    typed_env.usb_mode = 0x10000001u;
    typed_env.usb_state = typed_env.usb_cluster = 1;
    assert(lumi_lighting_ui(&typed, &typed_env) == LUMI_KEYS_OK);
    assert(memcmp(typed.ui, ram + (UI - RAM), sizeof typed.ui) == 0);
    assert(typed.ui_guard == 1);
    assert(config.table.memo_id == 4 && config.table.memo_index == 4);
}

static void test_reuse_and_stale_memo(void)
{
    uint32_t value_at = LUMI_CONFIG_OBJECT + 20u * 107 + 12;
    unsigned int before;
    logged = 0;
    write_bus(ram, UI + 0x20, 4, 0x12345678u);
    write_bus(ram, value_at, 4, 0xFEDCBA98u);
    write_bus(ram, 0x2000FA40u, 4, 107); /* stale memo is deliberately trusted */
    before = writes;
    assert(lumi_config_shared_singleton(&env) == LUMI_CONFIG_OBJECT);
    assert(writes == before);
    assert(lumi_config_shared_value(&bus, LUMI_CONFIG_OBJECT, 4) == 0xFEDCBA98u);
    logged = 0;
    assert(lumi_lighting_ui_shared(&env) == LUMI_KEYS_OK);
    assert(read_bus(ram, UI + 0x38, 4) == 0xFEDCBA98u);
    assert(read_bus(ram, UI + 0x20, 4) == 0x12345678u);
    before = writes;
    assert(lumi_config_shared_value(&bus, LUMI_CONFIG_OBJECT, 0x104) == 0);
    assert(writes == before);
}

static void test_loader_config_operations(void)
{
    const uint32_t object = LUMI_CONFIG_OBJECT;
    uint32_t index = 0x12345678u;
    unsigned int i, before;
    setup();
    assert(lumi_config_shared_singleton(&env) == object);
    assert(lumi_config_shared_find(&bus, object, 29, &index) == 0);
    assert(index == 0x12345678u);
    assert(lumi_config_shared_find(&bus, object, 0, &index) == 1 && index == 0);
    write_bus(ram, object + 12, 4, 0x80000000u);
    lumi_config_shared_range(&bus, object, 0, 9, -3);
    assert(read_bus(ram, object + 4, 4) == 0xFFFFFFFDu);
    assert(read_bus(ram, object + 8, 4) == 9);
    assert(read_bus(ram, object + 12, 4) == 0xFFFFFFFDu);
    write_bus(ram, object + 12, 4, 0x7FFFFFFFu);
    lumi_config_shared_range(&bus, object, 0, -3, 9);
    assert(read_bus(ram, object + 12, 4) == 9);
    for (i = 0; i < LUMI_CONFIG_ENTRIES; ++i) {
        write_bus(ram, object + 20 * i + 16, 4, 0xA55AFFFFu);
    }
    lumi_config_shared_clear_flags(&bus, object);
    for (i = 0; i < LUMI_CONFIG_ENTRIES; ++i)
        assert(read_bus(ram, object + 20 * i + 16, 4) == 0xA55A0000u);
    write_bus(ram, object + 8, 4, 15);
    write_bus(ram, object + 2 * 20 + 8, 4, 1);
    lumi_config_shared_repair(&env);
    assert(lumi_config_shared_max(&bus, object, 0) == 16);
    assert(lumi_config_shared_max(&bus, object, 1) == 16);
    assert(lumi_config_shared_max(&bus, object, 2) == 2);
    write_bus(ram, 0x2000006Cu, 4, 0);
    write_bus(ram, object + 2 * 20 + 12, 4, 1);
    write_bus(ram, object + 10 * 20 + 12, 4, 1); /* id 40: upper MPE zone */
    write_bus(ram, object + 9 * 20 + 12, 4, 5);
    lumi_config_shared_announce(&env);
    assert(read_bus(ram, 0x2000FA48u, 4) == 0x010F0E0Au);
    before = writes;
    lumi_config_shared_range(NULL, object, 0, 0, 1);
    lumi_config_shared_clear_flags(NULL, object);
    lumi_config_shared_repair(NULL);
    lumi_config_shared_announce(NULL);
    assert(lumi_config_shared_find(&bus, object, 0, NULL) == 0);
    assert(writes == before);
}

int main(void)
{
    test_invalid();
    test_first_use_and_typed_view();
    test_reuse_and_stale_memo();
    test_loader_config_operations();
    puts("lumi_shared_ui: first-use, holes, relocated defaults, memo, call-time bus and typed view passed");
    return 0;
}
