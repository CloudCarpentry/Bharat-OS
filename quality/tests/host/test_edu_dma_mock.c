#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "drivers/dma/edu_dma.h"
#include "device/pci.h"
#include "hal/hal_discovery.h"
#include "mm/dma.h"
#include "capability.h"
#include "kernel/status.h"

static _Alignas(8) uint8_t g_mock_bar0[0x100000]; /* 1MB simulated MMIO BAR0 */
static bool g_engine_hung = false;
static uint32_t g_dma_start_count = 0;
static uint32_t g_buffer_ends = 0; /* unmaps, unpins and frees */

static uint64_t mock_reg64(uint32_t offset) {
    uint64_t val;
    memcpy(&val, g_mock_bar0 + offset, sizeof(val));
    return val;
}

/* Device model: invert register, and a DMA engine that runs when START is written */
void bh_edu_host_test_write32(volatile uint8_t *mmio, uint32_t offset, uint32_t val) {
    assert(mmio == g_mock_bar0);
    assert(offset <= sizeof(g_mock_bar0) - sizeof(val));

    if (offset == BH_EDU_REG_LIVENESS) {
        val = ~val;
    }
    memcpy(g_mock_bar0 + offset, &val, sizeof(val));

    if (offset != BH_EDU_REG_DMA_CMD || (val & BH_EDU_CMD_START) == 0U) {
        return;
    }
    g_dma_start_count++;
    if (g_engine_hung) {
        return; /* START stays set, so the device reads as busy */
    }

    uint64_t src = mock_reg64(BH_EDU_REG_DMA_SRC);
    uint64_t dst = mock_reg64(BH_EDU_REG_DMA_DST);
    uint64_t count = mock_reg64(BH_EDU_REG_DMA_CNT);
    assert(count <= BH_EDU_MAX_DMA_CHUNK);

    if ((val & BH_EDU_CMD_DIR_TO_RAM) == 0U) {
        assert(dst == BH_EDU_BUFFER_OFFSET);
        memcpy(g_mock_bar0 + dst, (const void *)(uintptr_t)src, (size_t)count);
    } else {
        assert(src == BH_EDU_BUFFER_OFFSET);
        memcpy((void *)(uintptr_t)dst, g_mock_bar0 + src, (size_t)count);
    }
    val &= ~(uint32_t)BH_EDU_CMD_START;
    memcpy(g_mock_bar0 + offset, &val, sizeof(val));
}

/* No capability table on the host: the self test skips its grant step */
capability_table_t *sched_current_cap_table(void) {
    return NULL;
}
int cap_table_grant(capability_table_t *table, cap_type_t type, uint64_t object_ref,
                    uint64_t rights, uint32_t *out_cap_id) {
    (void)table; (void)type; (void)object_ref; (void)rights; (void)out_cap_id;
    assert(!"no capability table exists in this test");
    return -1;
}
int cap_table_revoke(capability_table_t *table, uint32_t cap_id) {
    (void)table; (void)cap_id;
    assert(!"no capability table exists in this test");
    return -1;
}

/* Stubs required by driver */
void hal_serial_write(const char *s) {
    (void)s;
}
void hal_serial_write_hex(uint64_t val) {
    (void)val;
}
int pci_enable_device(pci_device_t *pci) {
    (void)pci;
    return 0;
}
uint32_t pci_config_read32(pci_device_t *pci, uint16_t offset) {
    (void)pci;
    (void)offset;
    return 0;
}
void pci_config_write32(pci_device_t *pci, uint16_t offset, uint32_t val) {
    (void)pci;
    (void)offset;
    (void)val;
}

int bh_device_mmio_map(uint64_t phys, size_t size, uint32_t attributes, void **out_virt) {
    (void)phys;
    (void)size;
    (void)attributes;
    *out_virt = g_mock_bar0;
    return 0;
}

system_discovery_t *hal_get_system_discovery(void) {
    return NULL;
}

int pci_enumerate(void) {
    return 0;
}

pci_device_t *pci_get_device_list(void) {
    return NULL;
}

int dma_buffer_alloc(size_t size, uint32_t flags, dma_buffer_t **out) {
    (void)flags;
    dma_buffer_t *b = calloc(1, sizeof(dma_buffer_t));
    void *mem = calloc(1, size);
    b->cpu_addr = mem;
    b->phys_addr = (uint64_t)(uintptr_t)mem;
    b->size = size;
    *out = b;
    return 0;
}

int dma_buffer_free(dma_buffer_t *b) {
    if (!b) return -1;
    g_buffer_ends++;
    free(b->cpu_addr);
    free(b);
    return 0;
}

int dma_buffer_pin(dma_buffer_t *b, uint64_t as_id) {
    (void)b;
    (void)as_id;
    return 0;
}

int dma_buffer_unpin(dma_buffer_t *b) {
    (void)b;
    g_buffer_ends++;
    return 0;
}

int dma_buffer_map_device(uint64_t dev_id, dma_buffer_t *b, dma_direction_t dir) {
    (void)dev_id;
    (void)b;
    (void)dir;
    return 0;
}

int dma_buffer_unmap_device(uint64_t dev_id, dma_buffer_t *b, dma_direction_t dir) {
    g_buffer_ends++;
    (void)dev_id;
    (void)b;
    (void)dir;
    return 0;
}

void dma_sync_for_device(dma_buffer_t *b, dma_direction_t dir) {
    (void)b;
    (void)dir;
}

void dma_sync_for_cpu(dma_buffer_t *b, dma_direction_t dir) {
    (void)b;
    (void)dir;
}

static void test_edu_driver_probe_and_liveness(void) {
    memset(g_mock_bar0, 0, sizeof(g_mock_bar0));
    /* Set up identification register: 0xed000001 */
    *(uint32_t *)(g_mock_bar0 + BH_EDU_REG_ID) = BH_EDU_MAGIC_ID_VAL;

    pci_device_t fake_pci = {
        .vendor_id = BH_EDU_PCI_VENDOR_ID,
        .device_id = BH_EDU_PCI_DEVICE_ID,
        .bar = { 0x40000000, 0, 0, 0, 0, 0 },
        .bar_size = { 0x100000, 0, 0, 0, 0, 0 }
    };

    bh_edu_dma_device_t dev = {0};
    kstatus_t status = bh_edu_dma_probe(&fake_pci, &dev);
    assert(status == K_OK);
    assert(dev.initialized == true);

    /* Test liveness register invert */
    bh_edu_host_test_write32(g_mock_bar0, BH_EDU_REG_LIVENESS, 0x12345678U);
    assert(*(uint32_t *)(g_mock_bar0 + BH_EDU_REG_LIVENESS) == ~0x12345678U);
    assert(bh_edu_dma_verify_liveness(&dev) == K_OK);

    printf("  [TEST] test_edu_driver_probe_and_liveness PASSED\n");
}

static void test_edu_driver_dma_transfer(void) {
    memset(g_mock_bar0, 0, sizeof(g_mock_bar0));
    *(uint32_t *)(g_mock_bar0 + BH_EDU_REG_ID) = BH_EDU_MAGIC_ID_VAL;

    pci_device_t fake_pci = {
        .vendor_id = BH_EDU_PCI_VENDOR_ID,
        .device_id = BH_EDU_PCI_DEVICE_ID,
        .bar = { 0x40000000, 0, 0, 0, 0, 0 },
        .bar_size = { 0x100000, 0, 0, 0, 0, 0 }
    };

    bh_edu_dma_device_t dev = {0};
    assert(bh_edu_dma_probe(&fake_pci, &dev) == K_OK);

    /* Larger than the 4096-byte device buffer, so the driver must split it */
    static uint8_t src[BH_EDU_MAX_DMA_CHUNK + 1000U];
    static uint8_t dst[sizeof(src) + 1U];
    for (size_t i = 0; i < sizeof(src); ++i) {
        src[i] = (uint8_t)((i * 7U) ^ 0xAAU);
    }
    memset(dst, 0x11, sizeof(dst));

    g_dma_start_count = 0;
    assert(bh_edu_dma_transfer(&dev, (uint64_t)(uintptr_t)src,
                               (uint64_t)(uintptr_t)dst, sizeof(src)) == K_OK);
    assert(memcmp(src, dst, sizeof(src)) == 0);
    assert(dst[sizeof(src)] == 0x11);  /* nothing written past the end */
    assert(g_dma_start_count == 4U);   /* two chunks, two hops each */

    assert(bh_edu_dma_transfer(&dev, 0U, (uint64_t)(uintptr_t)dst, 16U) == K_ERR_INVALID_ARG);
    assert(bh_edu_dma_transfer(&dev, (uint64_t)(uintptr_t)src,
                               (uint64_t)(uintptr_t)dst, 0U) == K_ERR_INVALID_ARG);

    /* A device that never completes must time out and leave the target alone */
    memset(dst, 0x22, sizeof(dst));
    g_engine_hung = true;
    assert(bh_edu_dma_transfer(&dev, (uint64_t)(uintptr_t)src,
                               (uint64_t)(uintptr_t)dst, 16U) == K_ERR_TIMEOUT);
    g_engine_hung = false;
    assert(dst[0] == 0x22);

    printf("  [TEST] test_edu_driver_dma_transfer PASSED\n");
}

static void test_edu_self_test(void) {
    assert(bh_edu_dma_get_primary() != NULL);
    assert(bh_edu_dma_self_test() == K_OK);

    /* A device that hangs may still write, so its buffers are kept and it is not used again */
    g_buffer_ends = 0;
    g_engine_hung = true;
    assert(bh_edu_dma_self_test() == K_ERR_TIMEOUT);
    g_engine_hung = false;
    assert(g_buffer_ends == 0);
    assert(bh_edu_dma_get_primary() == NULL);
    printf("  [TEST] test_edu_self_test PASSED\n");
}

int main(void) {
    printf("=== Running EDU DMA Mock Host Tests ===\n");
    test_edu_driver_probe_and_liveness();
    test_edu_driver_dma_transfer();
    test_edu_self_test();
    printf("All test_edu_dma_mock tests passed.\n");
    return 0;
}
