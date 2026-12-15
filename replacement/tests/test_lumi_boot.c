#include "lumi_boot.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#define RCC_CR 0x40023800u
#define RCC_PLLCFGR 0x40023804u
#define RCC_CFGR 0x40023808u
#define RCC_PLLSAICFGR 0x40023888u
#define FLASH_ACR 0x40023C00u
#define PWR_CR 0x40007000u
#define PWR_CSR 0x40007004u
#define AIRCR 0xE000ED0Cu
#define SHPR3 0xE000ED20u
#define SYST_CSR 0xE000E010u
#define SYST_RVR 0xE000E014u
#define PLLON_BB 0x42470060u
#define PLLSAION_BB 0x42470070u
#define ODEN_BB 0x420E0040u
#define ODSWEN_BB 0x420E0044u
#define RCC_AHB1ENR 0x40023830u
#define GPIOA_MODER 0x40020000u
#define GPIOA_IDR 0x40020010u
#define GPIOA_BSRR 0x40020018u
#define GPIOC_MODER 0x40020800u
#define GPIOC_IDR 0x40020810u
#define GPIOC_BSRR 0x40020818u
#define ADC_CR1 0x40012004u
#define ADC_CR2 0x40012008u
#define ADC_SMPR1 0x4001200Cu
#define ADC_SMPR2 0x40012010u
#define ADC_CCR 0x40012304u
#define NVIC_ISER 0xE000E100u
#define NVIC_ICPR 0xE000E280u
#define NVIC_IPR16 0xE000E410u
#define CPACR 0xE000ED88u
#define VTOR 0xE000ED08u
#define RCC_CIR 0x4002380Cu
#define MARK 0xCADEBABAu

/* The register model: memory, bit-band writes set their bit, SWS follows SW
 * and each ready bit its enable, unless dead (no ready bit ever). PC6 reads
 * pc6 (0 low, 1 high, 2 PC7's level, 3 its inverse); PC7 follows BSRR. */
typedef struct {
    char kind;
    uint32_t address, value;
} access;

static access trace[16384];
static unsigned int traced;
static uint32_t addresses[64], values[64];
static unsigned int registers;
static uint32_t ticks;
static int dead, pc6, pc7;
static lumi_sched sched;
static lumi_midi_in midi_in;
static lumi_scan scan;
static lumi_consumer consumer;
static int task_ids[LUMI_SCHED_BOOT_TASKS];
static lumi_boot_task tasks[LUMI_SCHED_BOOT_TASKS];

static uint32_t *reg(uint32_t address)
{
    unsigned int i;

    for (i = 0; i < registers; ++i)
        if (addresses[i] == address)
            return &values[i];
    assert(registers < sizeof addresses / sizeof addresses[0]);
    addresses[registers] = address;
    values[registers] = 0;
    return &values[registers++];
}

static void record(char kind, uint32_t address, uint32_t value)
{
    assert(traced < sizeof trace / sizeof trace[0]);
    trace[traced].kind = kind;
    trace[traced].address = address;
    trace[traced].value = value;
    ++traced;
}

static uint32_t model_read(void *context, uint32_t address)
{
    uint32_t value = *reg(address);

    (void)context;
    if (address == RCC_CR)
        value = (value & ~0x22020000u) | (dead ? 0 : (value & 0x11010000u) << 1);
    else if (address == RCC_CFGR)
        value = (value & ~0xCu) | (value & 3u) << 2;
    else if (address == PWR_CSR)
        value = dead ? 0 : *reg(PWR_CR) & 0x30000u;
    else if (address == GPIOC_IDR)
        value = (pc6 == 1 || (pc6 == 2 && pc7) || (pc6 == 3 && !pc7)) ? 0x40u : 0;
    record('r', address, value);
    return value;
}

static void model_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    record('w', address, value);
    if (address == PLLON_BB)
        *reg(RCC_CR) = (*reg(RCC_CR) & ~0x01000000u) | (value & 1u) << 24;
    else if (address == PLLSAION_BB)
        *reg(RCC_CR) = (*reg(RCC_CR) & ~0x10000000u) | (value & 1u) << 28;
    else if (address == ODEN_BB)
        *reg(PWR_CR) = (*reg(PWR_CR) & ~0x10000u) | (value & 1u) << 16;
    else if (address == ODSWEN_BB)
        *reg(PWR_CR) = (*reg(PWR_CR) & ~0x20000u) | (value & 1u) << 17;
    else if (address == GPIOC_BSRR)
        pc7 = value & 0x80u ? 1 : value & 0x800000u ? 0 : pc7;
    else
        *reg(address) = value;
}

static void model_write_byte(void *context, uint32_t address, uint8_t value)
{
    uint32_t *r = reg(address & ~3u), shift = 8 * (address & 3u);

    (void)context;
    record('b', address, value);
    *r = (*r & ~(0xFFu << shift)) | (uint32_t)value << shift;
}

static uint32_t model_tick(void *context)
{
    (void)context;
    record('t', 0x20010478u, ++ticks);
    return ticks;
}

static void model_delay(void *context, uint32_t n)
{
    (void)context;
    record('d', 0x080211C0u, n);
}

static void model_rows_output(void *context)
{
    (void)context;
    record('o', 0x0802A324u, 0);
}

static void model_heartbeat(void *context)
{
    (void)context;
    record('h', 0x08029130u, 0);
}

static void task_stub(void *context)
{
    (void)context;
}

static void task_record(void *context)
{
    record('c', 0, (uint32_t)*(const int *)context);
}

/* Per wait: bit i marks task i pending, 0x80 sets any; past the script the
 * wait ends the loop. */
static const uint8_t *wait_script;
static unsigned int wait_steps, waited;

static int model_wait(void *context)
{
    unsigned int i;

    (void)context;
    record('i', 0x08021170u, 0);
    if (waited >= wait_steps)
        return 1;
    for (i = 0; i < 7; ++i)
        if (wait_script[waited] >> i & 1u)
            sched.pending[i] = 1;
    if (wait_script[waited] & 0x80u)
        sched.any = 1;
    ++waited;
    return 0;
}

static void model_hang(void *context, uint32_t address)
{
    (void)context;
    record('g', address, 0);
}

/* Four .data words from flash and four .bss words, each table with an empty
 * entry after, as stock's. */
static const lumi_boot_copy small_copy[2] = {{0x08033748u, 0x20000000u, 0x20000010u},
                                             {0x08033764u, 0x20000400u, 0x20000400u}};
static const lumi_boot_zero small_zero[2] = {{0x20000010u, 0x20000020u}, {0x20000400u, 0x20000400u}};
static const lumi_boot_layout small = {small_copy, 2, small_zero, 2, 0x20000000u, 0x2000000Cu,
                                       0x20000010u, 0x2000001Cu};

static const lumi_boot_bus bus = {NULL, model_read, model_write, model_write_byte};
static const lumi_boot_hooks hooks = {NULL, model_tick, model_delay, model_rows_output, model_heartbeat, model_wait,
                                      model_hang};
static const lumi_boot_env env = {&bus, &hooks, &sched, &midi_in, &scan, &consumer, tasks, NULL, 0, NULL, 0, &small};

static void reset(int dead_)
{
    traced = registers = 0;
    ticks = 0;
    dead = dead_;
    pc6 = pc7 = 0;
    *reg(RCC_PLLCFGR) = 0x24003010u;
    *reg(RCC_PLLSAICFGR) = 0x24003010u;
}

/* small_copy's source words: first, 2, 3, last. */
static void load_data(uint32_t first, uint32_t last)
{
    *reg(0x08033748u) = first;
    *reg(0x0803374Cu) = 2;
    *reg(0x08033750u) = 3;
    *reg(0x08033754u) = last;
}

static unsigned int writes(uint32_t address)
{
    unsigned int i, n = 0;

    for (i = 0; i < traced; ++i)
        if ((trace[i].kind == 'w' || trace[i].kind == 'b') && trace[i].address == address)
            ++n;
    return n;
}

static void test_nominal(void)
{
    lumi_boot boot;

    lumi_boot_init(&boot);
    assert(boot.core_clock == 16000000u);
    reset(0);
    assert(lumi_boot_clocks(&boot, &env) == LUMI_KEYS_OK);
    assert(boot.core_clock == 180000000u);
    assert(*reg(RCC_PLLCFGR) == 0x22405A08u);
    assert((*reg(RCC_CFGR) & ~0xCu) == 0x9402u);
    assert(*reg(RCC_PLLSAICFGR) == 0x04033004u);
    assert((*reg(FLASH_ACR) & 0xFFFu) == 0x705u);
    assert(*reg(AIRCR) == 0x05FA0300u);
    assert(*reg(SYST_RVR) == 179999u && *reg(SYST_CSR) == 7u);
    assert((*reg(SHPR3) >> 24) == 0xF0u);
    /* Two SysTick set-ups; the second at 180 MHz. */
    assert(writes(SYST_RVR) == 2 && writes(ODSWEN_BB) == 1 && writes(RCC_PLLCFGR) == 1);
    /* HSE was off: the restart's byte writes, not the in-use path's read. */
    assert(writes(RCC_CR + 2u) == 2);
}

static void test_dead(void)
{
    lumi_boot boot;
    unsigned int i, polls = 0;

    lumi_boot_init(&boot);
    reset(1);
    assert(lumi_boot_clocks(&boot, &env) == LUMI_KEYS_OK);
    /* HSE never ready: no PLL; overdrive never ready: no switch; no PLLRDY:
     * no SW write; PLLSAI configured, its ready wait times out. */
    assert(writes(RCC_PLLCFGR) == 0 && writes(PLLON_BB) == 0);
    assert(writes(ODEN_BB) == 1 && writes(ODSWEN_BB) == 0);
    assert(writes(RCC_CFGR) == 0 && writes(SYST_RVR) == 1);
    assert(writes(RCC_PLLSAICFGR) == 1 && writes(PLLSAION_BB) == 2);
    assert(boot.core_clock == 16000000u);
    /* A wait gives up at the first tick past 100 since its start. */
    for (i = 0; i < traced && !(trace[i].kind == 'b' && trace[i].address == RCC_CR + 2u && trace[i].value == 1); ++i)
        ;
    for (++i; i < traced && trace[i].kind != 'w'; ++i)
        polls += trace[i].kind == 'r' && trace[i].address == RCC_CR;
    assert(polls == 101);
}

static void test_invalid(void)
{
    lumi_boot boot;
    const lumi_boot_hooks no_tick = {NULL, NULL, model_delay, model_rows_output, model_heartbeat, model_wait, model_hang};
    const lumi_boot_hooks no_delay = {NULL, model_tick, NULL, model_rows_output, model_heartbeat, model_wait, model_hang};
    const lumi_boot_hooks no_rows = {NULL, model_tick, model_delay, NULL, model_heartbeat, model_wait, model_hang};
    const lumi_boot_hooks no_heartbeat = {NULL, model_tick, model_delay, model_rows_output, NULL, model_wait,
                                          model_hang};
    const lumi_boot_env no_tick_env = {&bus, &no_tick, &sched, &midi_in, NULL, NULL, NULL, NULL, 0, NULL, 0, NULL};
    const lumi_boot_env board_bad[] = {{&bus, &no_delay, &sched, &midi_in, NULL, NULL, NULL, NULL, 0, NULL, 0, NULL},
                                       {&bus, &no_rows, &sched, &midi_in, NULL, NULL, NULL, NULL, 0, NULL, 0, NULL},
                                       {&bus, &hooks, NULL, &midi_in, NULL, NULL, NULL, NULL, 0, NULL, 0, NULL},
                                       {&bus, &hooks, &sched, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, NULL}};
    const lumi_boot_env late_bad[] = {
        {&bus, &no_rows, &sched, &midi_in, &scan, &consumer, tasks, NULL, 0, NULL, 0, NULL},
        {&bus, &no_heartbeat, &sched, &midi_in, &scan, &consumer, tasks, NULL, 0, NULL, 0, NULL},
        {&bus, &hooks, NULL, &midi_in, &scan, &consumer, tasks, NULL, 0, NULL, 0, NULL},
        {&bus, &hooks, &sched, &midi_in, NULL, &consumer, tasks, NULL, 0, NULL, 0, NULL},
        {&bus, &hooks, &sched, &midi_in, &scan, NULL, tasks, NULL, 0, NULL, 0, NULL},
        {&bus, &hooks, &sched, &midi_in, &scan, &consumer, NULL, NULL, 0, NULL, 0, NULL}};
    const lumi_boot_task good[1] = {{task_record, &task_ids[0]}};
    const lumi_boot_task hollow[2] = {{task_record, &task_ids[0]}, {NULL, &task_ids[1]}};
    const lumi_boot_env constructors_bad[] = {{NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 1, good, 1, NULL},
                                              {NULL, NULL, NULL, NULL, NULL, NULL, NULL, good, 1, NULL, 1, NULL},
                                              {NULL, NULL, NULL, NULL, NULL, NULL, NULL, hollow, 2, good, 1, NULL},
                                              {NULL, NULL, NULL, NULL, NULL, NULL, NULL, good, 1, hollow, 2, NULL}};
    const lumi_boot_hooks no_wait = {NULL, model_tick, model_delay, model_rows_output, model_heartbeat, NULL, model_hang};
    const lumi_boot_env main_bad[] = {{&bus, NULL, &sched, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, NULL},
                                      {&bus, &no_wait, &sched, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, NULL},
                                      {&bus, &hooks, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, NULL}};
    const lumi_boot_bus no_read = {NULL, NULL, model_write, model_write_byte};
    const lumi_boot_bus no_write = {NULL, model_read, NULL, model_write_byte};
    const lumi_boot_env entry_bad[] = {{NULL, &hooks, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, NULL},
                                       {&no_read, &hooks, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, NULL},
                                       {&no_write, &hooks, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, NULL}};
    const lumi_boot_hooks no_hang = {NULL, model_tick, model_delay, model_rows_output, model_heartbeat, model_wait, NULL};
    const lumi_boot_layout copy_hollow = {NULL, 1, small_zero, 2, 0x20000000u, 0x2000000Cu, 0x20000010u, 0x2000001Cu};
    const lumi_boot_layout zero_hollow = {small_copy, 2, NULL, 1, 0x20000000u, 0x2000000Cu, 0x20000010u, 0x2000001Cu};
    const lumi_boot_env memory_bad[] = {{NULL, &hooks, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, &small},
                                        {&no_read, &hooks, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, &small},
                                        {&no_write, &hooks, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, &small},
                                        {&bus, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, &small},
                                        {&bus, &no_hang, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, &small},
                                        {&bus, &hooks, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, NULL},
                                        {&bus, &hooks, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, &copy_hollow},
                                        {&bus, &hooks, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, &zero_hollow}};
    /* Each function needs only what it uses. */
    const lumi_boot_hooks tick_only = {NULL, model_tick, NULL, NULL, NULL, NULL, NULL};
    const lumi_boot_env clocks_only = {&bus, &tick_only, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, NULL};
    const lumi_boot_hooks late_hooks = {NULL, NULL, NULL, model_rows_output, model_heartbeat, NULL, NULL};
    const lumi_boot_env late_only = {&bus, &late_hooks, &sched, NULL, &scan, &consumer, tasks, NULL, 0, NULL, 0, NULL};
    const lumi_boot_env constructors_only = {NULL, NULL, NULL, NULL, NULL, NULL, NULL, hollow, 1, NULL, 0, NULL};
    const lumi_boot_hooks wait_only = {NULL, NULL, NULL, NULL, NULL, model_wait, NULL};
    const lumi_boot_env main_only = {NULL, &wait_only, &sched, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, NULL};
    const lumi_boot_bus words = {NULL, model_read, model_write, NULL};
    const lumi_boot_env entry_only = {&words, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, NULL};
    const lumi_boot_hooks hang_only = {NULL, NULL, NULL, NULL, NULL, NULL, model_hang};
    const lumi_boot_env memory_only = {&words, &hang_only, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, &small};
    unsigned int i;

    lumi_boot_init(NULL);
    assert(lumi_boot_clocks(NULL, &env) == LUMI_KEYS_INVALID);
    assert(lumi_boot_clocks(&boot, NULL) == LUMI_KEYS_INVALID);
    assert(lumi_boot_board(NULL, &env) == LUMI_KEYS_INVALID);
    assert(lumi_boot_board(&boot, NULL) == LUMI_KEYS_INVALID);
    reset(0);
    assert(lumi_boot_clocks(&boot, &no_tick_env) == LUMI_KEYS_INVALID && traced == 0);
    for (i = 0; i < sizeof board_bad / sizeof board_bad[0]; ++i) {
        reset(0);
        assert(lumi_boot_board(&boot, &board_bad[i]) == LUMI_KEYS_INVALID);
        assert(traced == 0);
    }
    lumi_sched_init(&sched);
    assert(lumi_boot_late(NULL) == LUMI_KEYS_INVALID);
    for (i = 0; i < sizeof late_bad / sizeof late_bad[0]; ++i) {
        reset(0);
        assert(lumi_boot_late(&late_bad[i]) == LUMI_KEYS_INVALID && traced == 0 && sched.count == 0);
    }
    for (i = 0; i < LUMI_SCHED_BOOT_TASKS; ++i) {
        tasks[i].task = NULL;
        reset(0);
        assert(lumi_boot_late(&env) == LUMI_KEYS_INVALID && traced == 0 && sched.count == 0);
        tasks[i].task = task_stub;
    }
    /* Nine more would run past the ten slots. */
    sched.count = 2;
    reset(0);
    assert(lumi_boot_late(&env) == LUMI_KEYS_UNSUPPORTED && traced == 0 && sched.count == 2);
    sched.count = 255;
    assert(lumi_boot_late(&env) == LUMI_KEYS_UNSUPPORTED && traced == 0);
    lumi_boot_init(&boot);
    reset(0);
    assert(lumi_boot_clocks(&boot, &clocks_only) == LUMI_KEYS_OK && traced > 0);
    reset(0);
    assert(lumi_boot_board(&boot, &no_tick_env) == LUMI_KEYS_OK && traced > 0);
    lumi_sched_init(&sched);
    reset(0);
    assert(lumi_boot_late(&late_only) == LUMI_KEYS_OK && traced > 0 && sched.count == 9);
    /* A missing table or entry calls nothing, even the entries before it. */
    assert(lumi_boot_constructors(NULL) == LUMI_KEYS_INVALID);
    for (i = 0; i < sizeof constructors_bad / sizeof constructors_bad[0]; ++i) {
        reset(0);
        assert(lumi_boot_constructors(&constructors_bad[i]) == LUMI_KEYS_INVALID && traced == 0);
    }
    reset(0);
    assert(lumi_boot_constructors(&constructors_only) == LUMI_KEYS_OK && traced == 1);
    lumi_sched_init(&sched);
    wait_steps = waited = 0;
    assert(lumi_boot_main_loop(NULL) == LUMI_KEYS_INVALID);
    for (i = 0; i < sizeof main_bad / sizeof main_bad[0]; ++i) {
        reset(0);
        assert(lumi_boot_main_loop(&main_bad[i]) == LUMI_KEYS_INVALID && traced == 0);
    }
    reset(0);
    assert(lumi_boot_main_loop(&main_only) == LUMI_KEYS_OK && traced == 1 && trace[0].kind == 'i');
    /* Past the ten slots stock's passes read past its tables. */
    sched.count = LUMI_SCHED_TASKS + 1;
    sched.any = 1;
    reset(0);
    assert(lumi_boot_main_loop(&main_only) == LUMI_KEYS_UNSUPPORTED && traced == 0 && sched.any == 1);
    assert(lumi_boot_entry(NULL) == LUMI_KEYS_INVALID);
    for (i = 0; i < sizeof entry_bad / sizeof entry_bad[0]; ++i) {
        reset(0);
        assert(lumi_boot_entry(&entry_bad[i]) == LUMI_KEYS_INVALID && traced == 0);
    }
    reset(0);
    assert(lumi_boot_entry(&entry_only) == LUMI_KEYS_OK && traced == 15);
    /* A missing table writes nothing, even the marks. */
    assert(lumi_boot_memory(NULL) == LUMI_KEYS_INVALID);
    for (i = 0; i < sizeof memory_bad / sizeof memory_bad[0]; ++i) {
        reset(0);
        assert(lumi_boot_memory(&memory_bad[i]) == LUMI_KEYS_INVALID && traced == 0);
    }
    reset(0);
    load_data(0x12345678u, 0x98765432u);
    assert(lumi_boot_memory(&memory_only) == LUMI_KEYS_OK && traced == 20);
}

static unsigned int recorded(char kind, uint32_t value)
{
    unsigned int i, n = 0;

    for (i = 0; i < traced; ++i)
        n += trace[i].kind == kind && trace[i].value == value;
    return n;
}

static void test_board(void)
{
    /* By PC6 (low, high, PC7's level, its inverse) and PA10 (low, high). */
    static const uint8_t expected[4][2] = {{11, 7}, {11, 7}, {11, 11}, {11, 7}};
    lumi_boot boot;
    unsigned int i, j;

    for (i = 0; i < 4; ++i)
        for (j = 0; j < 2; ++j) {
            lumi_boot_init(&boot);
            assert(boot.board_variant == 7 && boot.past_settings == 0);
            boot.core_clock = 180000000u;
            boot.past_settings = 1;
            sched.count = 5;
            midi_in.state71 = 3;
            midi_in.settings[0] = midi_in.settings[15] = 9;
            reset(0);
            pc6 = (int)i;
            *reg(GPIOA_IDR) = j ? 0x400u : 0;
            assert(lumi_boot_board(&boot, &env) == LUMI_KEYS_OK);
            assert(boot.board_variant == expected[i][j]);
            assert(boot.past_settings == 0 && sched.count == 0 && midi_in.state71 == 0);
            assert(midi_in.settings[0] == 0 && midi_in.settings[15] == 0);
            /* 10 kHz from 180 MHz on core/8, priority 0x70. */
            assert(*reg(SYST_RVR) == 2249u && *reg(SYST_CSR) == 3u && (*reg(SHPR3) >> 24) == 0x70u);
            assert(*reg(RCC_AHB1ENR) == 0x2060000Fu && *reg(GPIOA_MODER) == 0x4040A83Fu);
            assert(recorded('d', 100) == 2 && recorded('o', 0) == 1);
        }
}

static unsigned int find(char kind, uint32_t address, uint32_t value)
{
    unsigned int i;

    for (i = 0; i < traced; ++i)
        if (trace[i].kind == kind && trace[i].address == address && trace[i].value == value)
            return i;
    return traced;
}

static void test_late(void)
{
    unsigned int start, i, phase, at;

    /* From an empty table, and with a task already in slot 0. */
    for (start = 0; start < 2; ++start) {
        lumi_sched_init(&sched);
        if (start)
            (void)lumi_sched_register(&sched, 7, task_stub, NULL);
        for (i = 0; i < LUMI_SENSOR_SAMPLES; ++i) {
            for (phase = 0; phase < LUMI_SENSOR_PHASES; ++phase)
                scan.frame.sample[phase][i] = 0x1234;
            scan.reference[i] = 5;
        }
        scan.row = scan.channel = scan.sample = scan.phase = scan.startup = 3;
        scan.consumer = 2;
        scan.producer = 3;
        consumer.reference[0] = consumer.reference[1] = consumer.reference[2] = 1.5f;
        consumer.ready = 1;
        reset(0);
        *reg(ADC_SMPR1) = 0x07FFFFFFu;
        *reg(ADC_SMPR2) = 0x3FFFFFFFu;
        *reg(ADC_CCR) = 0x30000u;
        *reg(GPIOC_MODER) = 0xFFFFFFFFu;
        assert(lumi_boot_late(&env) == LUMI_KEYS_OK);
        assert(traced == 31);
        for (i = 0; i < LUMI_SENSOR_SAMPLES; ++i) {
            assert(scan.frame.sample[0][i] == 0 && scan.frame.sample[1][i] == 0xFFFF);
            assert(scan.frame.sample[2][i] == 0 && scan.reference[i] == 0);
        }
        assert(scan.row == 0 && scan.channel == 0 && scan.sample == 0 && scan.phase == 0 && scan.startup == 0);
        assert(scan.consumer == 2 && scan.producer == 3);
        assert(consumer.reference[0] == 0 && consumer.reference[1] == 0 && consumer.reference[2] == 0);
        assert(consumer.ready == 0);
        /* Nine registrations after the old ones; only the first direct. */
        assert(sched.count == start + LUMI_SCHED_BOOT_TASKS);
        for (i = 0; i < LUMI_SCHED_BOOT_TASKS; ++i) {
            unsigned int slot = start + i;

            assert(sched.task[slot] == task_stub && sched.context[slot] == &task_ids[i]);
            assert(sched.period[slot] == lumi_sched_boot_period[i]);
            assert(sched.countdown[slot] == lumi_sched_boot_period[i] / 2 + 10);
            assert(sched.direct[slot] == (i == 0) && sched.pending[slot] == 0);
        }
        assert(!start || (sched.period[0] == 7 && sched.direct[0] == 0));
        /* Sample time 5 for channels 10-12 and 0-2, stored over the old times. */
        assert(*reg(ADC_SMPR1) == 0x16Du && *reg(ADC_SMPR2) == 0x16Du);
        assert(*reg(ADC_CCR) == 0x10000u && *reg(ADC_CR1) == 0x20u && *reg(ADC_CR2) == 0x40000001u);
        assert(*reg(NVIC_ICPR) == 0x40000u && *reg(NVIC_ISER) == 0x40000u && (*reg(NVIC_IPR16) >> 16) == 0x40u);
        /* PC1 an output, the rows inputs; PA0 and PA2 outputs. */
        assert(*reg(GPIOC_MODER) == 0xFFF7u && *reg(GPIOA_MODER) == 0x1Du);
        at = find('o', 0x0802A324u, 0);
        assert(at > 0 && at + 1 < traced && trace[at - 1].kind == 'w' && trace[at - 1].address == GPIOA_MODER);
        assert(trace[at + 1].kind == 'w' && trace[at + 1].address == GPIOC_BSRR && trace[at + 1].value == 0xFF000000u);
        at = find('h', 0x08029130u, 0);
        assert(at > 0 && at + 1 < traced && trace[at - 1].kind == 'w' && trace[at - 1].address == ADC_CR2);
        assert(trace[at - 1].value == 1u && trace[at + 1].kind == 'r' && trace[at + 1].address == GPIOC_MODER);
        assert(find('w', GPIOC_BSRR, 2) < find('w', GPIOA_BSRR, 1));
        assert(find('w', GPIOA_BSRR, 1) < find('w', GPIOA_BSRR, 4) && find('w', GPIOA_BSRR, 4) < traced);
        assert(trace[traced - 1].kind == 'w' && trace[traced - 1].address == ADC_CR2);
    }
}

static void test_constructors(void)
{
    const lumi_boot_task preinit[3] = {{task_record, &task_ids[2]}, {task_record, &task_ids[0]},
                                       {task_record, &task_ids[1]}};
    const lumi_boot_task init[2] = {{task_record, &task_ids[5]}, {task_record, &task_ids[3]}};
    static const uint32_t order[3] = {2, 0, 1};
    lumi_boot_env walk = env;
    unsigned int i, n;
    int32_t count;

    /* Preinit entries in order, then init's; a count at or below 0 is none. */
    walk.preinit = preinit;
    walk.init = init;
    walk.init_count = 1;
    for (count = -2; count <= 3; ++count) {
        n = count > 0 ? (unsigned int)count : 0;
        walk.preinit_count = count;
        reset(0);
        assert(lumi_boot_constructors(&walk) == LUMI_KEYS_OK && traced == n + 1);
        for (i = 0; i < n; ++i)
            assert(trace[i].kind == 'c' && trace[i].value == order[i]);
        assert(trace[n].kind == 'c' && trace[n].value == 5);
    }
    walk.preinit_count = 0;
    walk.init_count = 2;
    reset(0);
    assert(lumi_boot_constructors(&walk) == LUMI_KEYS_OK && traced == 2);
    assert(trace[0].value == 5 && trace[1].value == 3);
    walk.init_count = INT32_MIN;
    reset(0);
    assert(lumi_boot_constructors(&walk) == LUMI_KEYS_OK && traced == 0);
}

static void test_main_loop(void)
{
    /* Wait 1 marks task 0 without any: no pass runs it. Wait 2 marks tasks 2
     * and 5 with any: the pass runs 0 and 2 in slot order; slot 5 is past
     * the count and stays pending. */
    static const uint8_t script[2] = {0x01u, 0xA4u};
    static const struct {
        char kind;
        uint32_t value;
    } expected[6] = {{'c', 1}, {'i', 0}, {'i', 0}, {'c', 0}, {'c', 2}, {'i', 0}};
    unsigned int i;

    lumi_sched_init(&sched);
    for (i = 0; i < 3; ++i)
        (void)lumi_sched_register(&sched, 7, task_record, &task_ids[i]);
    sched.any = 1;
    sched.pending[1] = 1;
    wait_script = script;
    wait_steps = 2;
    waited = 0;
    reset(0);
    assert(lumi_boot_main_loop(&env) == LUMI_KEYS_OK && traced == 6 && waited == 2);
    for (i = 0; i < 6; ++i)
        assert(trace[i].kind == expected[i].kind && trace[i].value == expected[i].value);
    assert(sched.any == 0 && sched.pending[0] == 0 && sched.pending[1] == 0 && sched.pending[2] == 0);
    assert(sched.pending[5] == 1 && sched.count == 3);
}

static void test_entry(void)
{
    static const struct {
        char kind;
        uint32_t address;
    } order[] = {{'r', CPACR}, {'w', CPACR}, {'r', RCC_CR}, {'w', RCC_CR}, {'w', RCC_CFGR},
                 {'r', RCC_CR}, {'w', RCC_CR}, {'w', RCC_PLLCFGR}, {'r', RCC_CR}, {'w', RCC_CR},
                 {'w', RCC_CIR}, {'w', VTOR}, {'w', VTOR}, {'r', CPACR}, {'w', CPACR}};
    unsigned int i;

    reset(0);
    *reg(CPACR) = 0x0F000005u;
    *reg(RCC_CR) = 0xFFFFFFFEu;
    *reg(RCC_CFGR) = 0x940Au;
    assert(lumi_boot_entry(&env) == LUMI_KEYS_OK);
    assert(traced == sizeof order / sizeof order[0]);
    for (i = 0; i < traced; ++i)
        assert(trace[i].kind == order[i].kind && trace[i].address == order[i].address);
    assert(trace[1].value == 0x0FF00005u && trace[3].value == (trace[2].value | 1u));
    assert(trace[4].value == 0 && (trace[5].value & 0x01090000u) != 0);
    assert(trace[6].value == (trace[5].value & ~0x01090000u));
    assert(trace[7].value == 0x24003010u && (trace[8].value & 0x40000u) != 0);
    assert(trace[9].value == (trace[8].value & ~0x40000u));
    assert(trace[10].value == 0 && trace[11].value == 0x08000000u && trace[12].value == 0x08020000u);
    assert(trace[13].value == 0x0FF00005u && trace[14].value == 0x0FF00005u);
}

static int seen(unsigned int i, char kind, uint32_t address, uint32_t value)
{
    return i < traced && trace[i].kind == kind && trace[i].address == address && trace[i].value == value;
}

static void test_memory(void)
{
    const lumi_boot_zero short_last[1] = {{0x20000010u, 0x2000001Cu}};
    const lumi_boot_zero late_first[1] = {{0x20000014u, 0x20000020u}};
    lumi_boot_layout layout = small;
    lumi_boot_env walk = env;
    unsigned int i;

    reset(0);
    load_data(0x12345678u, 0x98765432u);
    *reg(0x20000014u) = 0xFFu;
    assert(lumi_boot_memory(&env) == LUMI_KEYS_OK && traced == 20);
    assert(seen(0, 'w', 0x20000000u, MARK) && seen(1, 'w', 0x2000000Cu, MARK));
    for (i = 0; i < 4; ++i) {
        assert(seen(2 + 2 * i, 'r', 0x08033748u + 4 * i, *reg(0x08033748u + 4 * i)));
        assert(seen(3 + 2 * i, 'w', 0x20000000u + 4 * i, *reg(0x08033748u + 4 * i)));
    }
    assert(seen(10, 'r', 0x20000000u, 0x12345678u) && seen(11, 'r', 0x2000000Cu, 0x98765432u));
    assert(seen(12, 'w', 0x20000010u, MARK) && seen(13, 'w', 0x2000001Cu, MARK));
    for (i = 0; i < 4; ++i)
        assert(seen(14 + i, 'w', 0x20000010u + 4 * i, 0));
    assert(seen(18, 'r', 0x20000010u, 0) && seen(19, 'r', 0x2000001Cu, 0));
    /* A wrong first .data word hangs before the last is read; a wrong last
     * after it. */
    reset(0);
    load_data(0x12345679u, 0x98765432u);
    assert(lumi_boot_memory(&env) == LUMI_KEYS_OK && traced == 12 && seen(11, 'g', 0x0802028Cu, 0));
    reset(0);
    load_data(0x12345678u, 0);
    assert(lumi_boot_memory(&env) == LUMI_KEYS_OK && traced == 13 && seen(11, 'r', 0x2000000Cu, 0));
    assert(seen(12, 'g', 0x0802028Cu, 0));
    /* No copy: the first mark stays. */
    layout.copy_count = 0;
    walk.layout = &layout;
    reset(0);
    assert(lumi_boot_memory(&walk) == LUMI_KEYS_OK && traced == 4 && seen(2, 'r', 0x20000000u, MARK));
    assert(seen(3, 'g', 0x0802028Cu, 0));
    /* A zero range a word short leaves the last .bss mark, one starting a
     * word late the first. */
    layout = small;
    layout.zero = short_last;
    layout.zero_count = 1;
    reset(0);
    load_data(0x12345678u, 0x98765432u);
    assert(lumi_boot_memory(&walk) == LUMI_KEYS_OK && traced == 20 && seen(17, 'r', 0x20000010u, 0));
    assert(seen(18, 'r', 0x2000001Cu, MARK) && seen(19, 'g', 0x080202C0u, 0));
    layout.zero = late_first;
    reset(0);
    load_data(0x12345678u, 0x98765432u);
    assert(lumi_boot_memory(&walk) == LUMI_KEYS_OK && traced == 19 && seen(17, 'r', 0x20000010u, MARK));
    assert(seen(18, 'g', 0x080202C0u, 0));
}

static void test_delay(void)
{
    lumi_boot_delay(NULL, 0);
    lumi_boot_delay(NULL, 100);
}

static void test_tables(void)
{
    assert(lumi_boot_ahb_shifts[7] == 0 && lumi_boot_ahb_shifts[8] == 1 && lumi_boot_ahb_shifts[15] == 9);
    assert(lumi_boot_systick_shifts[4] == 1 && lumi_boot_systick_shifts[8] == 1);
}

int main(void)
{
    unsigned int i;

    for (i = 0; i < LUMI_SCHED_BOOT_TASKS; ++i) {
        task_ids[i] = (int)i;
        tasks[i].task = task_stub;
        tasks[i].context = &task_ids[i];
    }
    test_nominal();
    test_dead();
    test_invalid();
    test_board();
    test_late();
    test_constructors();
    test_main_loop();
    test_entry();
    test_memory();
    test_delay();
    test_tables();
    puts("lumi_boot: ok");
    return 0;
}
