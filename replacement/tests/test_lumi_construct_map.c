/* lumi_construct_map: the tables' invariants, which its bisection and its one
 * owner per byte rely on, and its refusals. The constructor through the map
 * against stock is scripts/construct_map_differential.py; where the bytes land
 * is scripts/construct_map_routing.py. */
#include "../src/lumi_construct_map.c"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static size_t object_size(unsigned int which)
{
    switch (which) {
    case NORDIC: return sizeof(lumi_nordic);
    case OUT: return sizeof(lumi_midi_out);
    case LEDS: return sizeof(lumi_leds);
    case CONSUMER: return sizeof(lumi_consumer);
    case KEYS: return sizeof(lumi_keys);
    case TOPOLOGY: return sizeof(lumi_topology);
    case CONFIG: return sizeof(lumi_config);
    case LIGHTING: return sizeof(lumi_lighting);
    case IN: return sizeof(lumi_midi_in);
    case VM_OBJECT: return sizeof(lumi_vm);
    case SCAN: return sizeof(lumi_scan);
    case BUTTONS: return sizeof(lumi_buttons);
    case USB: return sizeof(lumi_usb);
    case SERVICE: return sizeof(lumi_service);
    case STORE: return sizeof(lumi_store);
    default: assert(which == BACKING); return sizeof(lumi_construct_backing);
    }
}

/* Bytes of one object that one stock range owns. */
typedef struct {
    unsigned int object;
    size_t begin, end;
    uint32_t stock;
} span;

static span spans[4096];
static unsigned int span_count;

static void add(unsigned int object, size_t begin, size_t size, uint32_t stock)
{
    assert(span_count < sizeof spans / sizeof spans[0]);
    assert(size > 0 && begin + size <= object_size(object));
    spans[span_count++] = (span){object, begin, begin + size, stock};
}

static int by_place(const void *a, const void *b)
{
    const span *x = a, *y = b;

    if (x->object != y->object)
        return x->object < y->object ? -1 : 1;
    return x->begin < y->begin ? -1 : x->begin > y->begin;
}

static void test_tables(void)
{
    /* The typed record each kind's fields lie in, and where the i-th is. */
    static const struct { unsigned int object; size_t base, size, count; } typed[] = {
        {KEYS, offsetof(lumi_keys, key), sizeof(lumi_key_state), LUMI_SENSOR_KEYS},
        {CONFIG, offsetof(lumi_config, table.entries), sizeof(lumi_config_entry), LUMI_CONFIG_ENTRIES},
        {STORE, offsetof(lumi_store, record), sizeof(lumi_store_record), LUMI_STORE_RECORDS},
        {VM_OBJECT, offsetof(lumi_vm, id), sizeof(int16_t), LUMI_VM_NATIVES}};
    size_t i, j, n;

    for (i = 0; i < COUNT(segments); ++i) {
        const segment *s = &segments[i];
        uint32_t length = s->end - s->begin;

        assert(s->begin >= LUMI_CONSTRUCT_RAM && s->begin < s->end && s->end <= LUMI_CONSTRUCT_RAM_END);
        assert(i == 0 || segments[i - 1].end <= s->begin);
        if (s->kind == PLAIN)
            add(s->object, s->offset, length, s->begin);
        else if (s->kind == RING) {
            assert(length == 2 * 12);
            add(NORDIC, offsetof(lumi_nordic, rings), sizeof(((lumi_nordic *)0)->rings), s->begin);
            add(BACKING, offsetof(lumi_construct_backing, ring_pad), sizeof(((lumi_construct_backing *)0)->ring_pad), s->begin);
        } else if (s->kind >= KEY) {
            const record_kind *r = &records[s->kind - KEY];

            assert(length == r->stride * typed[s->kind - KEY].count);
            /* Fields sorted by stock offset, inside the stride, inside the typed record. */
            for (j = 0; j < r->count; ++j) {
                const field *f = &r->fields[j];

                assert(f->size > 0 && f->stock + f->size <= r->stride);
                assert(j == 0 || r->fields[j - 1].stock + r->fields[j - 1].size <= f->stock);
                assert(f->typed + f->size <= typed[s->kind - KEY].size);
                for (n = 0; n < typed[s->kind - KEY].count; ++n)
                    add(typed[s->kind - KEY].object, typed[s->kind - KEY].base + n * typed[s->kind - KEY].size + f->typed,
                        f->size, s->begin + (uint32_t)n * r->stride + f->stock);
            }
            add(BACKING, r->backing, length, s->begin);
        }
    }
    /* One stock byte per typed or backing byte. (A record's backing spans its
     * whole stride; the bytes its fields hold are unused there.) */
    qsort(spans, span_count, sizeof spans[0], by_place);
    for (i = 1; i < span_count; ++i)
        if (spans[i].object == spans[i - 1].object && spans[i].begin < spans[i - 1].end) {
            fprintf(stderr, "stock %08X and %08X share object %u bytes at %zu\n", (unsigned int)spans[i - 1].stock,
                    (unsigned int)spans[i].stock, spans[i].object, spans[i].begin);
            assert(0);
        }
}

/* An object for every binding, as the fixture binds them. */
static lumi_vm vm;
static lumi_midi_out out;
static lumi_midi_in in;
static lumi_chord chord;
static lumi_config config;
static lumi_keys keys;
static lumi_sensor_pair sides[LUMI_SENSOR_KEYS];
static lumi_topology topology;
static lumi_store store;
static lumi_leds leds;
static lumi_lighting lighting;
static lumi_nordic nordic;
static lumi_scan scan;
static lumi_consumer consumer;
static lumi_buttons buttons;
static lumi_usb usb;
static lumi_service service;
static lumi_construct_backing backing;
static lumi_vm_env vm_env;
static lumi_construct_map map;
static uint32_t outside_reads, outside_writes, outside_last;

static uint32_t outside_read(void *context, uint32_t address, unsigned int size)
{
    (void)context;
    ++outside_reads;
    outside_last = address;
    return size;
}

static void outside_write(void *context, uint32_t address, unsigned int size, uint32_t value)
{
    (void)context;
    (void)size;
    (void)value;
    ++outside_writes;
    outside_last = address;
}

static const lumi_address_bus outside = {NULL, outside_read, outside_write};

static void bind(void)
{
    vm_env = (lumi_vm_env){&out, NULL, &chord, &config, &keys, sides, &topology, &in, NULL, &store, NULL, 0};
    map = (lumi_construct_map){&vm, &vm_env, &leds, &lighting, &nordic, &scan, &consumer, &buttons, &usb,
                               &service, &backing, &outside, 0, 0, 0};
}

static uint32_t refused_read(uint32_t address, unsigned int size)
{
    uint32_t before = map.refusals, value = lumi_construct_map_read(&map, address, size);

    assert(map.refusals == before + 1 && value == 0);
    return value;
}

static void refused_write(uint32_t address, unsigned int size, uint32_t value)
{
    uint32_t before = map.refusals;

    lumi_construct_map_write(&map, address, size, value);
    assert(map.refusals == before + 1);
}

static void test_refusals(void)
{
    bind();
    /* Outside RAM goes to the outside bus; an access across RAM's ends, or of no or too many bytes, is refused. */
    assert(lumi_construct_map_read(&map, 0x08004000u, 4) == 4 && outside_reads == 1 && outside_last == 0x08004000u);
    lumi_construct_map_write(&map, 0x40023C10u, 4, 1);
    assert(outside_writes == 1 && map.refusals == 0);
    refused_read(0x1FFFFFFEu, 4);
    refused_read(LUMI_CONSTRUCT_RAM_END - 2, 4);
    refused_read(0x20000068u, 0);
    refused_read(0x20000068u, 5);
    assert(map.refused == 0x1FFFFFFEu);
    map.outside = NULL;
    refused_read(0x08004000u, 4);
    refused_write(0x08004000u, 4, 0);
    map.outside = &outside;
    /* Stock bytes nothing owns: stock .data before the Nordic block. */
    refused_read(0x20000000u, 1);
    refused_write(0x20000064u, 4, 0);
    /* A PLAIN access, and one across owners, byte for byte. */
    map.refusals = 0;
    lumi_construct_map_write(&map, 0x2000FA44u, 4, 0x11223344u);
    assert(lighting.previous == 0x11223344u && lumi_construct_map_read(&map, 0x2000FA45u, 2) == 0x2233u);
    lumi_construct_map_write(&map, 0x2000FA3Cu, 4, 0xA1B2C3D4u); /* tail u16, memo id, tail byte */
    assert(backing.config_tail[0] == 0xD4 && backing.config_tail[1] == 0xC3 && config.table.memo_id == 0xB2 &&
           backing.config_tail[2] == 0xA1);
    assert(lumi_construct_map_read(&map, 0x2000FA3Cu, 4) == 0xA1B2C3D4u && map.refusals == 0);
    /* An unbound object's bytes. */
    map.lighting = NULL;
    refused_read(0x2000FA44u, 4);
    refused_write(0x2000FA44u, 1, 0);
    map.lighting = &lighting;
    /* ZERO takes only zero, of the access's own bytes. */
    map.refusals = 0;
    assert(lumi_construct_map_read(&map, 0x2000D3BCu, 4) == 0);
    lumi_construct_map_write(&map, 0x2000D3BCu, 4, 0);
    lumi_construct_map_write(&map, 0x2000D3BCu, 1, 0x100u);
    assert(map.refusals == 0);
    refused_write(0x2000D3BCu, 2, 0x0100u);
    /* The global flag and each key's flag derive from the handler. */
    map.refusals = 0;
    keys.config.key_handler = LUMI_KEYS_HANDLER_APP_DEFAULT;
    assert(lumi_construct_map_read(&map, 0x20006754u, 1) == 1 && lumi_construct_map_read(&map, 0x20004654u, 1) == 1);
    lumi_construct_map_write(&map, 0x20006754u, 1, 1);
    assert(map.refusals == 0);
    refused_write(0x20006754u, 1, 0);
    keys.config.key_handler = LUMI_KEYS_HANDLER_LITTLEFOOT;
    assert(lumi_construct_map_read(&map, 0x20004654u + 5 * 0x160u, 1) == 0);
    refused_write(0x20004654u, 1, 1);
    keys.config.key_handler = LUMI_KEYS_HANDLER_DEFAULT;
    /* A key field and a key's backing byte. */
    map.refusals = 0;
    lumi_construct_map_write(&map, 0x20004654u + 3 * 0x160u + 0x9C, 4, 0x40000000u);
    assert(keys.key[3].filter.variance == 2.0f);
    lumi_construct_map_write(&map, 0x20004654u + 3 * 0x160u + 1, 1, 3);
    assert(backing.key[3][1] == 3 && map.refusals == 0);
    /* The rings' buffer word: none or the Nordic's own, set whole. */
    lumi_construct_map_write(&map, 0x20000A4Cu, 4, LUMI_NORDIC_BUFFERS);
    assert(nordic.rings[0].buffer == nordic.buffers[0]);
    assert(lumi_construct_map_read(&map, 0x20000A4Cu, 4) == LUMI_NORDIC_BUFFERS);
    lumi_construct_map_write(&map, 0x20000A58u, 4, LUMI_NORDIC_BUFFERS + LUMI_NORDIC_RING);
    assert(nordic.rings[1].buffer == nordic.buffers[1] && map.refusals == 0);
    refused_write(0x20000A4Cu, 4, LUMI_NORDIC_BUFFERS + LUMI_NORDIC_RING);
    assert(nordic.rings[0].buffer == nordic.buffers[0]);
    refused_write(0x20000A4Cu, 1, 0x01);
    lumi_construct_map_write(&map, 0x20000A4Cu, 4, 0);
    assert(nordic.rings[0].buffer == NULL);
    nordic.rings[0].buffer = (uint8_t *)&scan; /* no buffer of the Nordic's */
    refused_read(0x20000A4Cu, 4);
    nordic.rings[0].buffer = NULL;
    /* A store record's address word, while the typed record holds a RAM buffer. */
    map.refusals = 0;
    lumi_construct_map_write(&map, 0x20012198u + 0x30u, 4, 0x08004000u);
    assert(store.record[1].data.address == 0x08004000u && map.refusals == 0);
    store.record[1].data.buffer = vm.image;
    refused_read(0x20012198u + 0x30u, 4);
    store.record[1].data.buffer = NULL;
    /* The VM's ranges, without the VM's env: refused. */
    refused_read(LUMI_VM_OBJECT, 4);
    refused_write(LUMI_VM_OBJECT, 1, 0);
}

int main(void)
{
    test_tables();
    test_refusals();
    puts("construct map tables and refusals ok");
    return 0;
}
