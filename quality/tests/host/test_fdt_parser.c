#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "hal/fdt_parser.h"

// FDT specific constants
#define FDT_MAGIC 0xd00dfeed
#define FDT_BEGIN_NODE 0x00000001
#define FDT_END_NODE 0x00000002
#define FDT_PROP 0x00000003
#define FDT_NOP 0x00000004
#define FDT_END 0x00000009

static inline uint32_t cpu_to_fdt32(uint32_t val) {
  return ((val >> 24) & 0xff) | ((val >> 8) & 0xff00) | ((val & 0xff00) << 8) |
         ((val & 0xff) << 24);
}

void hal_serial_write(const char *s) {
}

void hal_serial_write_hex(uintptr_t x) {
}

/* A tree with a host whose devices have pins, and after it the controller of these */
typedef struct {
    uint8_t bytes[2048];
    uint32_t used; /* cells after the header */
} tree_t;
static const char tree_names[] = "compatible\0reg\0interrupt-map\0phandle\0#interrupt-cells\0#address-cells\0riscv,isa";

static void add(tree_t *t, uint32_t value) {
    ((uint32_t *)(void *)(t->bytes + sizeof(struct fdt_header)))[t->used++] = cpu_to_fdt32(value);
}
static void add_text(tree_t *t, const char *text) {
    memcpy(t->bytes + sizeof(struct fdt_header) + 4U * t->used, text, strlen(text));
    t->used += (uint32_t)strlen(text) / 4U + 1U;
}
static void add_cells(tree_t *t, const char *name, const uint32_t *cells, uint32_t count) {
    uint32_t at = 0;
    while (strcmp(tree_names + at, name) != 0) at += (uint32_t)strlen(tree_names + at) + 1U;
    add(t, FDT_PROP);
    add(t, 4U * count);
    add(t, at);
    for (uint32_t i = 0; i < count; i++) add(t, cells[i]);
}
static void add_compatible(tree_t *t, const char *text) {
    add(t, FDT_PROP);
    add(t, (uint32_t)strlen(text) + 1U);
    add(t, 0U);
    add_text(t, text);
}

static const uint32_t *pins_of(const uint32_t *map, uint32_t cells, bool gic, uint32_t address_cells) {
    static tree_t t;
    static system_discovery_t found;
    const uint32_t reg[4] = {0U, 0x30000000U, 0U, 0x10000000U}, phandle = 7U, irq_cells = gic ? 3U : 1U;
    memset(&t, 0, sizeof(t));
    memset(&found, 0, sizeof(found));
    add(&t, FDT_BEGIN_NODE);
    add_text(&t, "pcie@0");
    add_compatible(&t, "pci-host-ecam-generic");
    add_cells(&t, "reg", reg, 4U);
    add_cells(&t, "interrupt-map", map, cells);
    add(&t, FDT_END_NODE);
    add(&t, FDT_BEGIN_NODE);
    add_text(&t, "irq@1");
    add_compatible(&t, gic ? "arm,gic-v3" : "riscv,plic0");
    add_cells(&t, "phandle", &phandle, 1U);
    add_cells(&t, "#interrupt-cells", &irq_cells, 1U);
    add_cells(&t, "#address-cells", &address_cells, 1U);
    add(&t, FDT_END_NODE);
    add(&t, FDT_END);
    struct fdt_header *header = (struct fdt_header *)(void *)t.bytes;
    header->magic = cpu_to_fdt32(FDT_MAGIC);
    header->totalsize = cpu_to_fdt32(sizeof(t.bytes));
    header->off_dt_struct = cpu_to_fdt32(sizeof(*header));
    header->size_dt_struct = cpu_to_fdt32(4U * t.used);
    header->off_dt_strings = cpu_to_fdt32(1900U);
    header->size_dt_strings = cpu_to_fdt32(sizeof(tree_names));
    memcpy(t.bytes + 1900U, tree_names, sizeof(tree_names));
    if (fdt_parse_discovery(t.bytes, &found) != 0 || found.pci_host_count != 1U) return NULL;
    return found.pci_hosts[0].pin_irq;
}

static bool pins_are(const uint32_t *pins, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    return pins && pins[0] == a && pins[1] == b && pins[2] == c && pins[3] == d;
}

static bool test_pins(void) {
    /* RISC-V: slot 0 and 1 with their pins 1 and 2. The lines go around. */
    uint32_t plic[] = {0U, 0U, 0U, 1U, 7U, 32U, 0U, 0U, 0U, 2U, 7U, 33U,
                       0x800U, 0U, 0U, 1U, 7U, 33U, 0x800U, 0U, 0U, 2U, 7U, 34U};
    if (!pins_are(pins_of(plic, 24U, false, 0U), 96U, 97U, 98U, 0U)) return false;
    if (!pins_are(pins_of(plic, 23U, false, 0U), 0U, 0U, 0U, 0U)) return false; /* cut off */
    plic[17] = 35U; /* the same line with two numbers */
    if (!pins_are(pins_of(plic, 24U, false, 0U), 0U, 0U, 0U, 0U)) return false;
    plic[17] = 33U;
    plic[10] = 8U; /* another controller */
    if (!pins_are(pins_of(plic, 24U, false, 0U), 0U, 0U, 0U, 0U)) return false;
    plic[10] = 7U;
    plic[9] = 5U; /* no such pin */
    if (!pins_are(pins_of(plic, 24U, false, 0U), 0U, 0U, 0U, 0U)) return false;

    /* ARM, whose controller has addresses of two cells */
    uint32_t gic[] = {0U, 0U, 0U, 4U, 7U, 0U, 0U, 0U, 6U, 4U};
    if (!pins_are(pins_of(gic, 10U, true, 2U), 0U, 0U, 0U, 38U)) return false;
    gic[7] = 1U; /* one that belongs to a CPU */
    return pins_are(pins_of(gic, 10U, true, 2U), 0U, 0U, 0U, 0U);
}

/* The comparator of supervisor mode counts only if every CPU has it */
static bool test_sstc(void) {
    static const struct { const char *isa[2]; uint32_t expected; } cases[] = {
        {{NULL, NULL}, RISCV_SSTC_UNKNOWN},
        {{"rv64imac_zba_sstc_svadu", "rv64imac_sstc"}, RISCV_SSTC_ALL},
        {{"rv64imac_sstc", "rv64imac"}, RISCV_SSTC_NOT_ALL},
        {{"rv64imac", "rv64imac_sstc"}, RISCV_SSTC_NOT_ALL},
        {{"rv64imac_sstcx", NULL}, RISCV_SSTC_NOT_ALL},
        {{"rv64imac_xsstc", NULL}, RISCV_SSTC_NOT_ALL},
        {{"rv64imac_sst", NULL}, RISCV_SSTC_NOT_ALL},
    };
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        tree_t t;
        system_discovery_t found;
        memset(&t, 0, sizeof(t));
        memset(&found, 0, sizeof(found));
        for (uint32_t cpu = 0; cpu < 2U && cases[i].isa[cpu]; ++cpu) {
            const char *isa = cases[i].isa[cpu];
            add(&t, FDT_BEGIN_NODE);
            add_text(&t, "cpu@0");
            add(&t, FDT_PROP);
            add(&t, (uint32_t)strlen(isa) + 1U);
            add(&t, (uint32_t)sizeof(tree_names) - (uint32_t)sizeof("riscv,isa"));
            add_text(&t, isa);
            add(&t, FDT_END_NODE);
        }
        add(&t, FDT_END);
        struct fdt_header *header = (struct fdt_header *)(void *)t.bytes;
        header->magic = cpu_to_fdt32(FDT_MAGIC);
        header->totalsize = cpu_to_fdt32(sizeof(t.bytes));
        header->off_dt_struct = cpu_to_fdt32(sizeof(*header));
        header->size_dt_struct = cpu_to_fdt32(4U * t.used);
        header->off_dt_strings = cpu_to_fdt32(1900U);
        header->size_dt_strings = cpu_to_fdt32(sizeof(tree_names));
        memcpy(t.bytes + 1900U, tree_names, sizeof(tree_names));
        if (fdt_parse_discovery(t.bytes, &found) != 0 || found.riscv_sstc != cases[i].expected) {
            printf("sstc case %u: %u\n", i, found.riscv_sstc);
            return false;
        }
    }
    return true;
}

int main() {
    if (!test_sstc()) return 1;
    printf("Starting FDT Parser advanced bounds tests\n");

    uint8_t buffer[512];
    system_discovery_t disco;
    struct fdt_header *fdt;
    uint32_t *p;
    char *str_table;

    // Helper macro to init fdt block
    #define INIT_FDT() \
        memset(buffer, 0, sizeof(buffer)); \
        memset(&disco, 0, sizeof(disco)); \
        fdt = (struct fdt_header *)buffer; \
        fdt->magic = cpu_to_fdt32(FDT_MAGIC); \
        fdt->totalsize = cpu_to_fdt32(sizeof(buffer)); \
        fdt->off_dt_struct = cpu_to_fdt32(sizeof(struct fdt_header)); \
        fdt->off_dt_strings = cpu_to_fdt32(256); \
        p = (uint32_t *)(buffer + sizeof(struct fdt_header)); \
        str_table = (char *)(buffer + 256);

    // Case 1: Valid structure
    INIT_FDT();
    *p++ = cpu_to_fdt32(FDT_BEGIN_NODE);
    strcpy((char *)p, "node1"); // 6 bytes -> 8 aligned
    p += 2;
    *p++ = cpu_to_fdt32(FDT_END_NODE);
    *p++ = cpu_to_fdt32(FDT_END);
    fdt->size_dt_struct = cpu_to_fdt32((uint8_t*)p - (buffer + sizeof(struct fdt_header)));

    int res = fdt_parse_discovery(buffer, &disco);
    if (res != 0) {
        printf("Test 1 Failed: Valid FDT should parse correctly.\n");
        return 1;
    }

    // Case 2: Zero-length node name
    INIT_FDT();
    *p++ = cpu_to_fdt32(FDT_BEGIN_NODE);
    strcpy((char *)p, ""); // 1 byte -> 4 aligned
    p += 1;
    *p++ = cpu_to_fdt32(FDT_END_NODE);
    *p++ = cpu_to_fdt32(FDT_END);
    fdt->size_dt_struct = cpu_to_fdt32((uint8_t*)p - (buffer + sizeof(struct fdt_header)));

    res = fdt_parse_discovery(buffer, &disco);
    if (res != 0) {
        printf("Test 2 Failed: Zero-length node name.\n");
        return 1;
    }

    // Case 3: Node name terminator exactly at the last valid byte boundary
    INIT_FDT();
    *p++ = cpu_to_fdt32(FDT_BEGIN_NODE);
    strcpy((char *)p, "123"); // 4 bytes exactly -> 4 aligned
    p += 1;
    *p++ = cpu_to_fdt32(FDT_END_NODE);
    *p++ = cpu_to_fdt32(FDT_END);
    fdt->size_dt_struct = cpu_to_fdt32((uint8_t*)p - (buffer + sizeof(struct fdt_header)));

    res = fdt_parse_discovery(buffer, &disco);
    if (res != 0) {
        printf("Test 3 Failed: Node terminator at exact boundary.\n");
        return 1;
    }

    // Case 4: Multiple NUL-separated compatible strings
    INIT_FDT();
    strcpy(str_table, "compatible");
    fdt->size_dt_strings = cpu_to_fdt32(64);

    *p++ = cpu_to_fdt32(FDT_BEGIN_NODE);
    strcpy((char *)p, "gic@0");
    p += 2; // 6 bytes -> 8 aligned

    *p++ = cpu_to_fdt32(FDT_PROP);
    char comp_data[] = "arm,cortex-a15-gic\0arm,gic-400\0";
    uint32_t comp_len = 32; // Needs to be 4-byte aligned
    *p++ = cpu_to_fdt32(sizeof(comp_data) - 1); // len should be real unaligned size for compatible
    *p++ = cpu_to_fdt32(0); // nameoff (points to "compatible")
    memset((char*)p, 0, comp_len);
    memcpy((char*)p, comp_data, sizeof(comp_data) - 1); // exclude implicit extra NUL if we want
    p += comp_len / 4;

    // Need reg for the node to be registered as an IRQ controller
    *p++ = cpu_to_fdt32(FDT_PROP);
    *p++ = cpu_to_fdt32(16); // len
    *p++ = cpu_to_fdt32(11); // nameoff (points to "reg", "compatible" is 11 bytes)
    *p++ = cpu_to_fdt32(0x00001000); // base (2 cells)
    *p++ = cpu_to_fdt32(0x00000000);
    *p++ = cpu_to_fdt32(0x00001000); // size (2 cells)
    *p++ = cpu_to_fdt32(0x00000000);
    strcpy(str_table + 11, "reg");

    *p++ = cpu_to_fdt32(FDT_END_NODE);
    *p++ = cpu_to_fdt32(FDT_END);
    fdt->size_dt_struct = cpu_to_fdt32((uint8_t*)p - (buffer + sizeof(struct fdt_header)));

    res = fdt_parse_discovery(buffer, &disco);
    if (res != 0 || disco.irq_ctrl_count == 0) {
        printf("Test 4 Failed: Multiple NUL-separated strings compatible property failed res=%d gic=%d.\n", res, disco.irq_ctrl_count);
        return 1;
    }

    // Case 5: Truncated Property header
    INIT_FDT();
    *p++ = cpu_to_fdt32(FDT_BEGIN_NODE);
    strcpy((char *)p, "node1"); // 6 bytes -> 8 aligned
    p += 2;
    *p++ = cpu_to_fdt32(FDT_PROP);
    // Not writing len and nameoff
    fdt->size_dt_struct = cpu_to_fdt32((uint8_t*)p - (buffer + sizeof(struct fdt_header)));

    res = fdt_parse_discovery(buffer, &disco);
    if (res == 0) {
        printf("Test 5 Failed: Truncated FDT_PROP header parsed.\n");
        return 1;
    }

    // Case 6: Invalid fdt_get_string offset
    INIT_FDT();
    fdt->size_dt_strings = cpu_to_fdt32(10);
    *p++ = cpu_to_fdt32(FDT_BEGIN_NODE);
    strcpy((char *)p, "node1");
    p += 2;
    *p++ = cpu_to_fdt32(FDT_PROP);
    *p++ = cpu_to_fdt32(4); // len
    *p++ = cpu_to_fdt32(100); // Invalid offset
    *p++ = cpu_to_fdt32(0); // data
    fdt->size_dt_struct = cpu_to_fdt32((uint8_t*)p - (buffer + sizeof(struct fdt_header)));

    res = fdt_parse_discovery(buffer, &disco);
    if (res == 0) {
        printf("Test 6 Failed: Invalid string offset parsed.\n");
        return 1;
    }

    // Case 7: FDT Idempotence
    INIT_FDT();
    *p++ = cpu_to_fdt32(FDT_BEGIN_NODE);
    strcpy((char *)p, "node1"); // 6 bytes -> 8 aligned
    p += 2;
    *p++ = cpu_to_fdt32(FDT_END_NODE);
    *p++ = cpu_to_fdt32(FDT_END);
    fdt->size_dt_struct = cpu_to_fdt32((uint8_t*)p - (buffer + sizeof(struct fdt_header)));

    res = fdt_parse_discovery(buffer, &disco);
    if (res != 0) {
        printf("Test 7 (Idempotence part 1) Failed\n");
        return 1;
    }
    // Now parse again. It should be idempotent (return 0 and not duplicate/alter counts)
    res = fdt_parse_discovery(buffer, &disco);
    if (res != 0) {
        printf("Test 7 (Idempotence part 2) Failed\n");
        return 1;
    }

    // Case 8: PCI Ranges Property Extraction
    INIT_FDT();
    strcpy(str_table, "compatible");
    strcpy(str_table + 11, "reg");
    strcpy(str_table + 15, "ranges");
    fdt->size_dt_strings = cpu_to_fdt32(128);

    *p++ = cpu_to_fdt32(FDT_BEGIN_NODE);
    strcpy((char *)p, "pcie@0");
    p += 2;

    // compatible = "pci-host-ecam-generic"
    *p++ = cpu_to_fdt32(FDT_PROP);
    char pci_comp[] = "pci-host-ecam-generic";
    *p++ = cpu_to_fdt32(sizeof(pci_comp));
    *p++ = cpu_to_fdt32(0); // "compatible" offset
    uint32_t comp_pad_len = (sizeof(pci_comp) + 3) & ~3U;
    memset((char*)p, 0, comp_pad_len);
    memcpy((char*)p, pci_comp, sizeof(pci_comp));
    p += comp_pad_len / 4;

    // reg (ECAM)
    *p++ = cpu_to_fdt32(FDT_PROP);
    *p++ = cpu_to_fdt32(16); // 16 bytes
    *p++ = cpu_to_fdt32(11); // "reg" offset
    *p++ = cpu_to_fdt32(0); // ecam base
    *p++ = cpu_to_fdt32(0x30000000);
    *p++ = cpu_to_fdt32(0); // ecam size
    *p++ = cpu_to_fdt32(0x10000000);

    // ranges
    *p++ = cpu_to_fdt32(FDT_PROP);
    *p++ = cpu_to_fdt32(28); // 1 entry of 7 cells = 28 bytes
    *p++ = cpu_to_fdt32(15); // "ranges" offset
    // 1 entry: space_type=0x2 (32-bit MMIO), parent_base=0x40000000, size=0x20000000
    *p++ = cpu_to_fdt32(0x02000000); // flags
    *p++ = cpu_to_fdt32(0); // child base
    *p++ = cpu_to_fdt32(0x40000000);
    *p++ = cpu_to_fdt32(0); // parent base
    *p++ = cpu_to_fdt32(0x40000000);
    *p++ = cpu_to_fdt32(0); // size
    *p++ = cpu_to_fdt32(0x20000000);

    *p++ = cpu_to_fdt32(FDT_END_NODE);
    *p++ = cpu_to_fdt32(FDT_END);
    fdt->size_dt_struct = cpu_to_fdt32((uint8_t*)p - (buffer + sizeof(struct fdt_header)));

    res = fdt_parse_discovery(buffer, &disco);
    if (res != 0 || disco.pci_host_count == 0) {
        printf("Test 8 Failed: PCIe ranges parsing. res=%d count=%d\n", res, disco.pci_host_count);
        return 1;
    }
    if (disco.pci_hosts[0].mmio32_base != 0x40000000 || disco.pci_hosts[0].mmio32_size != 0x20000000) {
        printf("Test 8 Failed: base=0x%lx size=0x%lx\n", disco.pci_hosts[0].mmio32_base, disco.pci_hosts[0].mmio32_size);
        return 1;
    }

    if (!test_pins()) {
        printf("Test 9 Failed: interrupts of PCI devices\n");
        return 1;
    }

    printf("All advanced boundary tests passed!\n");
    return 0;
}
