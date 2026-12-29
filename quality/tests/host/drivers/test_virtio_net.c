#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "drivers/net/net_driver.h"
#include "virtio_net.h"
#include "virtio_pci.h"
#include "virtqueue.h"
#include "driver_virtio_adapter.h"
#include "arp.h"
#include "checksum.h"
#include "ethernet.h"
#include "ipv4.h"
#include "socket_table.h"
#include "udp.h"

#define TEST_F_CSUM (1ULL << 0)
#define TEST_F_GUEST_CSUM (1ULL << 1)
#define TEST_F_MAC (1ULL << 5)
#define TEST_F_VERSION_1 (1ULL << 32)

#define FAKE_DMA_BASE 0x20000000ULL
#define FAKE_DMA_POOL_SIZE (512U * 1024U)
#define FAKE_MAX_ALLOCS 32U
#define FAKE_MAX_FRAMES 32U

typedef struct {
    uint32_t device_feature_select;
    uint32_t device_feature;
    uint32_t driver_feature_select;
    uint32_t driver_feature;
    uint16_t config_msix_vector;
    uint16_t num_queues;
    uint8_t device_status;
    uint8_t config_generation;
    uint16_t queue_select;
    uint16_t queue_size;
    uint16_t queue_msix_vector;
    uint16_t queue_enable;
    uint16_t queue_notify_off;
    uint64_t queue_desc;
    uint64_t queue_avail;
    uint64_t queue_used;
} fake_common_cfg_t;

_Static_assert(sizeof(fake_common_cfg_t) == 56U, "virtio common cfg layout");

typedef struct {
    bool valid;
    uint16_t size;
    uint64_t desc;
    uint64_t avail;
    uint64_t used;
    uint16_t last_avail;
    uint16_t used_idx;
} fake_queue_t;

typedef struct {
    bool used;
    size_t offset;
    size_t size;
} fake_alloc_t;

typedef struct {
    uint8_t data[2048];
    size_t len;
} fake_frame_t;

static _Alignas(4096) uint8_t g_dma_pool[FAKE_DMA_POOL_SIZE];
static size_t g_dma_bump;
static fake_alloc_t g_allocs[FAKE_MAX_ALLOCS];
static int g_active_allocs;
static size_t g_active_bytes;
static bool g_dma_fail;
static uint32_t g_dma_sync_calls;

static uint8_t g_pci_cfg[256];
static pci_device_t g_pci;
static int g_pci_enable_rc;
static bool g_mmio_fail;
const uint64_t g_kernel_virt_offset = 0U;

static fake_common_cfg_t g_common;
static uint8_t g_dev_cfg[64];
static uint8_t g_isr;
static uint16_t g_notify[16];
static fake_queue_t g_queues[2];

static uint64_t g_offered_features;
static bool g_accept_features;
static bool g_accept_driver_ok;
static int g_reject_queue_idx;
static uint64_t g_last_negotiated;

static fake_frame_t g_tx_frames[FAKE_MAX_FRAMES];
static size_t g_tx_frame_count;
static uint16_t g_last_tx_head;
static bool g_have_last_tx_head;

static void (*g_rx_cb)(packet_buf_t *pkt);
static int g_rx_cb_count;
static uint8_t g_rx_cb_last[2048];
static size_t g_rx_cb_last_len;
static uint32_t g_rx_cb_last_flags;

static int fake_dma_alloc(void *ctx, size_t size, size_t align, bool zero,
                          void **out_cpu, uint64_t *out_dma, void **out_handle) {
    (void)ctx;
    if (g_dma_fail || align == 0U || (align & (align - 1U)) != 0U || size == 0U) {
        return -1;
    }
    size_t aligned = (g_dma_bump + align - 1U) & ~(align - 1U);
    if (aligned > FAKE_DMA_POOL_SIZE || size > FAKE_DMA_POOL_SIZE - aligned) {
        return -1;
    }
    uint32_t slot = FAKE_MAX_ALLOCS;
    for (uint32_t i = 0U; i < FAKE_MAX_ALLOCS; i++) {
        if (!g_allocs[i].used) {
            slot = i;
            break;
        }
    }
    if (slot == FAKE_MAX_ALLOCS) {
        return -1;
    }

    uint8_t *cpu = &g_dma_pool[aligned];
    if (zero) {
        memset(cpu, 0, size);
    }
    g_allocs[slot] = (fake_alloc_t){.used = true, .offset = aligned, .size = size};
    g_dma_bump = aligned + size;
    g_active_allocs++;
    g_active_bytes += size;
    *out_cpu = cpu;
    *out_dma = FAKE_DMA_BASE + (uint64_t)aligned;
    *out_handle = &g_allocs[slot];
    return 0;
}

static void fake_dma_free(void *ctx, void *handle, size_t size) {
    (void)ctx;
    fake_alloc_t *alloc = (fake_alloc_t *)handle;
    assert(alloc >= &g_allocs[0] && alloc < &g_allocs[FAKE_MAX_ALLOCS]);
    assert(alloc->used);
    assert(alloc->size == size);
    memset(&g_dma_pool[alloc->offset], 0xCC, alloc->size);
    alloc->used = false;
    g_active_allocs--;
    assert(g_active_bytes >= alloc->size);
    g_active_bytes -= alloc->size;
}

static int fake_dma_sync(void *ctx, void *cpu_addr, size_t size, bool to_device) {
    (void)ctx;
    (void)to_device;
    uint8_t *p = (uint8_t *)cpu_addr;
    assert(p >= &g_dma_pool[0] && p + size <= &g_dma_pool[FAKE_DMA_POOL_SIZE]);
    g_dma_sync_calls++;
    return 0;
}

static const bh_virtio_net_dma_ops_t g_active_dma_ops = {
    .ctx = NULL,
    .alloc = fake_dma_alloc,
    .free = fake_dma_free,
    .sync = fake_dma_sync,
};

static void *fake_dma_ptr(uint64_t dma_addr, size_t need) {
    assert(dma_addr >= FAKE_DMA_BASE);
    uint64_t off = dma_addr - FAKE_DMA_BASE;
    assert(off <= FAKE_DMA_POOL_SIZE && need <= FAKE_DMA_POOL_SIZE - off);
    return &g_dma_pool[off];
}

static void put_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static int build_pci_config(void) {
    memset(g_pci_cfg, 0, sizeof(g_pci_cfg));
    g_pci_cfg[0x34] = 0x40;
    const uint8_t caps[4][3] = {
        {0x40, 0x54, 1}, /* common */
        {0x54, 0x68, 2}, /* notify */
        {0x68, 0x7C, 3}, /* isr */
        {0x7C, 0x00, 4}, /* device */
    };
    const uint32_t offsets[4] = {0x0000, 0x1000, 0x2000, 0x3000};
    const uint32_t lengths[4] = {0x1000, 0x1000, 0x1000, 0x100};
    for (int i = 0; i < 4; i++) {
        uint8_t at = caps[i][0];
        g_pci_cfg[at] = 0x09; /* vendor specific */
        g_pci_cfg[at + 1] = caps[i][1];
        g_pci_cfg[at + 3] = caps[i][2];
        g_pci_cfg[at + 4] = 0; /* bar 0 */
        put_u32(&g_pci_cfg[at + 8], offsets[i]);
        put_u32(&g_pci_cfg[at + 12], lengths[i]);
        put_u32(&g_pci_cfg[at + 16], 0); /* notify multiplier */
    }
    return 0;
}

uint32_t pci_config_read32(pci_device_t *dev, uint16_t offset) {
    (void)dev;
    assert((size_t)offset + 4U <= sizeof(g_pci_cfg));
    return (uint32_t)g_pci_cfg[offset] |
           ((uint32_t)g_pci_cfg[offset + 1U] << 8) |
           ((uint32_t)g_pci_cfg[offset + 2U] << 16) |
           ((uint32_t)g_pci_cfg[offset + 3U] << 24);
}

uint16_t pci_config_read16(pci_device_t *dev, uint16_t offset) {
    (void)dev;
    assert((size_t)offset + 2U <= sizeof(g_pci_cfg));
    return (uint16_t)((uint16_t)g_pci_cfg[offset] |
                      ((uint16_t)g_pci_cfg[offset + 1U] << 8));
}

uint8_t pci_config_read8(pci_device_t *dev, uint16_t offset) {
    (void)dev;
    assert(offset < sizeof(g_pci_cfg));
    return g_pci_cfg[offset];
}

int pci_enable_device(pci_device_t *dev) {
    (void)dev;
    return g_pci_enable_rc;
}

bool pci_bar_address(const pci_device_t *dev, uint32_t bar, uint64_t *out_phys) {
    (void)dev;
    if (bar != 0U || out_phys == NULL) {
        return false;
    }
    *out_phys = 0x11000000ULL;
    return true;
}

int bh_device_mmio_map(uint64_t phys, size_t size, uint32_t attributes, void **out_virt) {
    (void)size;
    (void)attributes;
    if (g_mmio_fail || out_virt == NULL) {
        return -1;
    }
    switch (phys) {
        case 0x11000000ULL:
            *out_virt = &g_common;
            return 0;
        case 0x11001000ULL:
            *out_virt = &g_notify[0];
            return 0;
        case 0x11002000ULL:
            *out_virt = &g_isr;
            return 0;
        case 0x11003000ULL:
            *out_virt = &g_dev_cfg[0];
            return 0;
        default:
            return -1;
    }
}

/* Strong host-device hooks for virtio_pci.c (BHARAT_HOST_TEST). */
uint64_t bh_test_virtio_pci_offered_features(void *common_cfg) {
    (void)common_cfg;
    return g_offered_features;
}

bool bh_test_virtio_pci_accept_features(void *common_cfg) {
    fake_common_cfg_t *cfg = (fake_common_cfg_t *)common_cfg;
    if (!g_accept_features) {
        return false;
    }
    /* Capture the last written driver feature word (upper word). */
    g_last_negotiated = cfg->driver_feature_select == 1U ?
        ((uint64_t)cfg->driver_feature << 32) : 0U;
    return true;
}

bool bh_test_virtio_pci_accept_queue(void *common_cfg, uint16_t queue_idx) {
    (void)common_cfg;
    return (int)queue_idx != g_reject_queue_idx;
}

bool bh_test_virtio_pci_accept_driver_ok(void *common_cfg) {
    (void)common_cfg;
    return g_accept_driver_ok;
}

void bh_test_virtio_pci_queue_ready(void *common_cfg, uint16_t queue_idx) {
    fake_common_cfg_t *cfg = (fake_common_cfg_t *)common_cfg;
    assert(queue_idx < 2U);
    g_queues[queue_idx] = (fake_queue_t){
        .valid = true,
        .size = cfg->queue_size,
        .desc = cfg->queue_desc,
        .avail = cfg->queue_avail,
        .used = cfg->queue_used,
        .last_avail = 0,
        .used_idx = 0,
    };
}

void bh_test_virtio_pci_notify(void *common_cfg, uint16_t queue_idx) {
    (void)common_cfg;
    if (queue_idx < 16U) {
        g_notify[queue_idx]++;
    }
}

static void fake_device_reset(void) {
    memset(&g_common, 0, sizeof(g_common));
    memset(g_dev_cfg, 0, sizeof(g_dev_cfg));
    memset(g_queues, 0, sizeof(g_queues));
    memset(g_notify, 0, sizeof(g_notify));
    memset(g_tx_frames, 0, sizeof(g_tx_frames));
    g_isr = 0U;
    g_common.num_queues = 2U;
    g_common.queue_size = BH_VIRTIO_NET_QUEUE_LEN;
    g_common.queue_notify_off = 0U;
    g_offered_features = TEST_F_VERSION_1 | TEST_F_MAC;
    g_accept_features = true;
    g_accept_driver_ok = true;
    g_reject_queue_idx = -1;
    g_last_negotiated = 0U;
    g_tx_frame_count = 0U;
    g_have_last_tx_head = false;
    g_pci_enable_rc = 0;
    g_mmio_fail = false;
    g_dma_fail = false;
    g_dma_sync_calls = 0U;
    g_rx_cb = NULL;
    g_rx_cb_count = 0;
    g_rx_cb_last_len = 0U;
    g_rx_cb_last_flags = 0U;
    memset(g_rx_cb_last, 0, sizeof(g_rx_cb_last));

    const uint8_t mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
    memcpy(g_dev_cfg, mac, 6U);
    memset(&g_pci, 0, sizeof(g_pci));
    g_pci.vendor_id = 0x1AF4U;
    g_pci.device_id = 0x1041U;
    g_pci.bar[0] = 0x11000000U;
    g_pci.bar_size[0] = 0x4000U;
    build_pci_config();

    assert(g_active_allocs == 0);
    g_dma_bump = 0U;
    memset(g_allocs, 0, sizeof(g_allocs));
    g_active_bytes = 0U;
}

static void test_rx_callback(packet_buf_t *pkt) {
    g_rx_cb_count++;
    g_rx_cb_last_len = pkt->data_len;
    g_rx_cb_last_flags = pkt->flags;
    assert(pkt->data_len <= sizeof(g_rx_cb_last));
    memcpy(g_rx_cb_last, pkt->data, pkt->data_len);
    packet_unref(pkt);
}

static int fake_process_tx(uint32_t budget) {
    fake_queue_t *q = &g_queues[1];
    if (!q->valid) {
        return 0;
    }
    bh_virtq_desc_t *desc = (bh_virtq_desc_t *)fake_dma_ptr(q->desc,
        sizeof(bh_virtq_desc_t) * q->size);
    bh_virtq_avail_t *avail = (bh_virtq_avail_t *)fake_dma_ptr(q->avail,
        sizeof(bh_virtq_avail_t));
    bh_virtq_used_t *used = (bh_virtq_used_t *)fake_dma_ptr(q->used,
        sizeof(bh_virtq_used_t));
    uint32_t processed = 0U;
    uint16_t avail_idx = __atomic_load_n(&avail->idx, __ATOMIC_ACQUIRE);
    while (processed < budget && q->last_avail != avail_idx) {
        uint16_t head = avail->ring[q->last_avail % q->size];
        q->last_avail++;
        assert(head < q->size);
        bh_virtq_desc_t *d = &desc[head];
        assert((d->flags & VIRTQ_DESC_F_WRITE) == 0U);
        assert(d->len >= 12U && d->len <= BH_VIRTIO_NET_TX_BUF_SIZE);
        uint8_t *buf = (uint8_t *)fake_dma_ptr(d->addr, d->len);
        size_t payload_len = (size_t)d->len - 12U;
        assert(payload_len <= sizeof(g_tx_frames[0].data));
        /* The driver must prepend a zeroed modern (12-byte) header. */
        for (uint32_t i = 0U; i < 12U; i++) {
            assert(buf[i] == 0U);
        }
        assert(d->addr >= FAKE_DMA_BASE); /* genuine device DMA address */
        if (g_tx_frame_count < FAKE_MAX_FRAMES) {
            memcpy(g_tx_frames[g_tx_frame_count].data, buf + 12U, payload_len);
            g_tx_frames[g_tx_frame_count].len = payload_len;
            g_tx_frame_count++;
        }
        g_last_tx_head = head;
        g_have_last_tx_head = true;

        uint16_t slot = q->used_idx % q->size;
        used->ring[slot].id = head;
        used->ring[slot].len = 0U;
        q->used_idx++;
        __atomic_store_n(&used->idx, q->used_idx, __ATOMIC_RELEASE);
        processed++;
    }
    return (int)processed;
}

static bool fake_inject_rx_ex(const uint8_t *data, size_t data_len, uint32_t used_len) {
    fake_queue_t *q = &g_queues[0];
    if (!q->valid) {
        return false;
    }
    bh_virtq_desc_t *desc = (bh_virtq_desc_t *)fake_dma_ptr(q->desc,
        sizeof(bh_virtq_desc_t) * q->size);
    bh_virtq_avail_t *avail = (bh_virtq_avail_t *)fake_dma_ptr(q->avail,
        sizeof(bh_virtq_avail_t));
    bh_virtq_used_t *used = (bh_virtq_used_t *)fake_dma_ptr(q->used,
        sizeof(bh_virtq_used_t));
    uint16_t avail_idx = __atomic_load_n(&avail->idx, __ATOMIC_ACQUIRE);
    if (q->last_avail == avail_idx) {
        return false;
    }
    uint16_t head = avail->ring[q->last_avail % q->size];
    q->last_avail++;
    assert(head < q->size);
    bh_virtq_desc_t *d = &desc[head];
    assert((d->flags & VIRTQ_DESC_F_WRITE) != 0U);
    assert(data_len <= d->len);
    uint8_t *buf = (uint8_t *)fake_dma_ptr(d->addr, d->len);
    memset(buf, 0, d->len);
    if (data != NULL && data_len > 0U) {
        memcpy(buf, data, data_len);
    }
    uint16_t slot = q->used_idx % q->size;
    used->ring[slot].id = head;
    used->ring[slot].len = used_len;
    q->used_idx++;
    __atomic_store_n(&used->idx, q->used_idx, __ATOMIC_RELEASE);
    return true;
}

static bool fake_inject_rx(const uint8_t *frame, size_t frame_len) {
    uint8_t raw[BH_VIRTIO_NET_RX_BUF_SIZE];
    assert(frame_len + 12U <= sizeof(raw));
    memset(raw, 0, 12U);
    raw[10] = 1U; /* num_buffers for VERSION_1 format without MRG_RXBUF */
    raw[11] = 0U;
    memcpy(raw + 12U, frame, frame_len);
    return fake_inject_rx_ex(raw, 12U + frame_len, (uint32_t)(12U + frame_len));
}

static void fake_write_used_raw(uint32_t queue_idx, uint32_t id, uint32_t len) {
    fake_queue_t *q = &g_queues[queue_idx];
    assert(q->valid);
    bh_virtq_used_t *used = (bh_virtq_used_t *)fake_dma_ptr(q->used,
        sizeof(bh_virtq_used_t));
    uint16_t slot = q->used_idx % q->size;
    used->ring[slot].id = id;
    used->ring[slot].len = len;
    q->used_idx++;
    __atomic_store_n(&used->idx, q->used_idx, __ATOMIC_RELEASE);
}

static void fake_duplicate_last_tx(void) {
    assert(g_have_last_tx_head);
    fake_write_used_raw(1U, g_last_tx_head, 0U);
}

static void driver_configure(void) {
    assert(virtio_net_driver_configure(&g_active_dma_ops) == 0);
}

static void driver_ready(void) {
    driver_configure();
    assert(virtio_net_probe(&g_pci) == 0);
    assert(virtio_net_bind(NULL) == 0);
    assert(virtio_net_start(NULL, test_rx_callback) == 0);
}

static void driver_stop_and_check(void) {
    assert(virtio_net_stop(NULL) == 0);
    assert(g_active_allocs == 0);
    assert(g_active_bytes == 0U);
}

static void test_unbound_and_mock_isolation(void) {
    printf("test_unbound_and_mock_isolation...\n");
    virtio_adapter_unbind();
    assert(virtio_adapter_loopback_available());
    assert(!virtio_adapter_device_discovered());
    assert(!virtio_adapter_driver_initialized());
    assert(!virtio_adapter_link_available());
    assert(!virtio_adapter_is_ready(NULL));
    assert(virtio_adapter_init() != 0);

    netbuf_t nb;
    netbuf_init(&nb);
    assert(netbuf_put(&nb, 4U) != NULL);
    assert(virtio_adapter_tx(&nb) != 0);

    assert(virtio_net_init() == 0);
    packet_buf_t *pkt = packet_alloc();
    assert(pkt != NULL);
    pkt->data_len = 8U;
    assert(virtio_net_tx(NULL, pkt) != 0);
    assert(pkt->refcount == 1U); /* error keeps caller ownership */
    packet_unref(pkt);

    /* Mock RX is ignored until the explicit mock backend is initialized. */
    uint8_t frame[20];
    memset(frame, 0x55, sizeof(frame));
    virtio_net_mock_rx(frame, sizeof(frame));

    assert(virtio_net_mock_init() == 0);
    assert(virtio_net_start(NULL, test_rx_callback) == 0);
    assert(virtio_net_poll(NULL) == 0);
    assert(g_rx_cb_count == 0);

    virtio_net_mock_rx(frame, sizeof(frame));
    assert(virtio_net_poll(NULL) == 1);
    assert(g_rx_cb_count == 1);
    assert(g_rx_cb_last_len == sizeof(frame));
    assert(memcmp(g_rx_cb_last, frame, sizeof(frame)) == 0);

    packet_buf_t *mock_tx = packet_alloc();
    assert(mock_tx != NULL);
    memcpy(mock_tx->data, frame, sizeof(frame));
    mock_tx->data_len = sizeof(frame);
    assert(virtio_net_tx(NULL, mock_tx) == 0);
    assert(virtio_net_mock_tx_count() == 1U);
    uint8_t out[64];
    size_t out_len = 0U;
    assert(virtio_net_mock_tx_read(0U, out, sizeof(out), &out_len) == 0);
    assert(out_len == sizeof(frame));
    assert(memcmp(out, frame, sizeof(frame)) == 0);
    assert(virtio_net_stop(NULL) == 0);
    assert(virtio_net_mock_tx_count() == 0U);
}

static void test_pci_and_initialization_failures(void) {
    printf("test_pci_and_initialization_failures...\n");

    /* Missing hardware is an explicit error, never a mock success. */
    fake_device_reset();
    driver_configure();
    assert(virtio_net_probe(NULL) == BH_VIRTIO_NET_ERR_NO_DEVICE);
    assert(virtio_net_start(NULL, test_rx_callback) != 0);
    driver_stop_and_check();

    /* Failed PCI enable must fail probe. */
    fake_device_reset();
    driver_configure();
    g_pci_enable_rc = -1;
    assert(virtio_net_probe(&g_pci) == BH_VIRTIO_NET_ERR_PROBE);
    bh_virtio_net_status_t st;
    assert(virtio_net_get_status(&st) == 0);
    assert(!st.started && !st.present);
    driver_stop_and_check();

    /* Failed MMIO cap mapping must fail probe. */
    fake_device_reset();
    driver_configure();
    g_mmio_fail = true;
    assert(virtio_net_probe(&g_pci) != 0);
    g_mmio_fail = false;
    driver_stop_and_check();

    /* Missing VERSION_1 feature must fail negotiation/bind. */
    fake_device_reset();
    driver_configure();
    g_offered_features = TEST_F_MAC;
    assert(virtio_net_probe(&g_pci) == 0);
    assert(virtio_net_bind(NULL) != 0);
    assert(virtio_net_get_status(&st) == 0);
    assert(st.failed && !st.started);
    driver_stop_and_check();

    /* Device clears FEATURES_OK: bind must fail closed. */
    fake_device_reset();
    driver_configure();
    g_accept_features = false;
    assert(virtio_net_probe(&g_pci) == 0);
    assert(virtio_net_bind(NULL) != 0);
    assert(virtio_net_start(NULL, test_rx_callback) != 0);
    driver_stop_and_check();

    /* Queue setup failure must prevent readiness and roll back DMA. */
    fake_device_reset();
    driver_configure();
    assert(virtio_net_probe(&g_pci) == 0);
    assert(virtio_net_bind(NULL) == 0);
    g_reject_queue_idx = 1;
    assert(virtio_net_start(NULL, test_rx_callback) == BH_VIRTIO_NET_ERR_QUEUE);
    assert(virtio_net_get_status(&st) == 0);
    assert(!st.started);
    assert(g_active_allocs == 0); /* rollback released DMA regions */
    driver_stop_and_check();

    /* Device refuses DRIVER_OK: start must fail and roll back. */
    fake_device_reset();
    driver_configure();
    assert(virtio_net_probe(&g_pci) == 0);
    assert(virtio_net_bind(NULL) == 0);
    g_accept_driver_ok = false;
    assert(virtio_net_start(NULL, test_rx_callback) != 0);
    assert(g_active_allocs == 0);
    driver_stop_and_check();

    /* Device reports queue size zero. */
    fake_device_reset();
    driver_configure();
    assert(virtio_net_probe(&g_pci) == 0);
    assert(virtio_net_bind(NULL) == 0);
    g_common.queue_size = 0U;
    assert(virtio_net_start(NULL, test_rx_callback) != 0);
    assert(g_active_allocs == 0);
    driver_stop_and_check();

    /* Unsupported checksum features are neither negotiated nor advertised. */
    fake_device_reset();
    driver_configure();
    g_offered_features = TEST_F_VERSION_1 | TEST_F_MAC | TEST_F_CSUM | TEST_F_GUEST_CSUM;
    assert(virtio_net_probe(&g_pci) == 0);
    assert(virtio_net_bind(NULL) == 0);
    assert(virtio_net_start(NULL, test_rx_callback) == 0);
    assert(virtio_net_get_status(&st) == 0);
    assert((st.negotiated_features & (TEST_F_CSUM | TEST_F_GUEST_CSUM)) == 0U);
    assert((st.negotiated_features & TEST_F_VERSION_1) != 0U);
    assert(st.header_len == 12U);
    assert(st.queue_size == BH_VIRTIO_NET_QUEUE_LEN);
    assert(st.dma_bytes_allocated == 106496ULL);
    packet_buf_t *pkt = packet_alloc();
    assert(pkt != NULL);
    pkt->data_len = 32U;
    pkt->flags = PACKET_FLAG_TX_CSUM_REQ;
    int rc = virtio_net_tx(NULL, pkt);
    assert(rc != 0);
    assert(pkt->refcount == 1U);
    packet_unref(pkt);
    driver_stop_and_check();
}

static void test_packet_lifecycle_and_malformed(void) {
    printf("test_packet_lifecycle_and_malformed...\n");
    fake_device_reset();
    driver_ready();

    bh_virtio_net_status_t before;
    bh_virtio_net_status_t after;
    assert(virtio_net_get_status(&before) == 0);
    uint8_t mac[6];
    assert(virtio_net_get_mac(mac) == 0);
    assert(memcmp(mac, g_dev_cfg, 6U) == 0);

    /* TX ownership transfers to the driver on success and is released on completion. */
    packet_buf_t *pkt = packet_alloc();
    assert(pkt != NULL);
    for (uint32_t i = 0U; i < 60U; i++) {
        pkt->data[i] = (uint8_t)(i * 3U + 1U);
    }
    pkt->data_len = 60U;
    assert(virtio_net_tx(NULL, pkt) == 0);
    assert(fake_process_tx(1U) == 1);
    assert(g_tx_frame_count == 1U);
    assert(g_tx_frames[0].len == 60U);
    assert(memcmp(g_tx_frames[0].data, pkt->data, 60U) == 0);
    assert(virtio_net_poll(NULL) >= 0);
    assert(virtio_net_get_status(&after) == 0);
    assert(after.tx_completed == before.tx_completed + 1U);
    assert(pkt->refcount == 0U);

    /* Valid RX delivers a packet with no trusted checksum metadata and reposts. */
    uint8_t frame[64];
    for (uint32_t i = 0U; i < sizeof(frame); i++) {
        frame[i] = (uint8_t)(i ^ 0xA5U);
    }
    assert(fake_inject_rx(frame, sizeof(frame)));
    assert(virtio_net_poll(NULL) >= 0);
    assert(g_rx_cb_count == 1);
    assert(g_rx_cb_last_len == sizeof(frame));
    assert(memcmp(g_rx_cb_last, frame, sizeof(frame)) == 0);
    assert(g_rx_cb_last_flags == 0U);
    assert(g_queues[0].last_avail == 1U);
    assert(virtio_net_get_status(&after) == 0);
    assert(after.rx_completed == 1U);

    /* Truncated header drops and replenishes. */
    uint8_t short_raw[5] = {0};
    assert(fake_inject_rx_ex(short_raw, sizeof(short_raw), 5U));
    assert(virtio_net_poll(NULL) >= 0);
    assert(g_rx_cb_count == 1);
    assert(virtio_net_get_status(&after) == 0);
    assert(after.rx_truncated == 1U);

    /* Oversized packet drops and replenishes. */
    uint8_t big_raw[128];
    memset(big_raw, 0, 12U);
    big_raw[10] = 1U;
    memset(big_raw + 12U, 0x7E, sizeof(big_raw) - 12U);
    assert(fake_inject_rx_ex(big_raw, sizeof(big_raw), 2000U));
    assert(virtio_net_poll(NULL) >= 0);
    assert(g_rx_cb_count == 1);
    assert(virtio_net_get_status(&after) == 0);
    assert(after.rx_oversized == 1U);

    /* Malformed VirtIO network header (unsupported flags) drops. */
    uint8_t bad_hdr[12 + 60];
    memset(bad_hdr, 0, sizeof(bad_hdr));
    bad_hdr[0] = 1U; /* VIRTIO_NET_HDR_F_NEEDS_CSUM without negotiated support */
    assert(fake_inject_rx_ex(bad_hdr, sizeof(bad_hdr), sizeof(bad_hdr)));
    assert(virtio_net_poll(NULL) >= 0);
    assert(g_rx_cb_count == 1);
    assert(virtio_net_get_status(&after) == 0);
    assert(after.rx_malformed == 1U);

    /* RX replenishment failure fails closed and does not deliver the packet. */
    uint8_t raw_ok[12 + 64];
    memset(raw_ok, 0, sizeof(raw_ok));
    raw_ok[10] = 1U;
    memcpy(raw_ok + 12U, frame, sizeof(frame));
    assert(fake_inject_rx_ex(raw_ok, sizeof(raw_ok), sizeof(raw_ok)));
    virtio_net_test_fail_next_rx_replenish();
    bh_virtio_net_status_t st;
    assert(virtio_net_get_status(&before) == 0);
    assert(virtio_net_poll(NULL) < 0);
    assert(virtio_net_get_status(&st) == 0);
    assert(st.rx_replenish_failures == before.rx_replenish_failures + 1U);
    assert(!st.started);
    assert(g_rx_cb_count == 1);
    driver_stop_and_check();

    /* Stop frees queued TX packets and restart reinitializes queue state. */
    fake_device_reset();
    driver_ready();
    packet_buf_t *pending = packet_alloc();
    assert(pending != NULL);
    pending->data_len = 40U;
    memset(pending->data, 0x11, 40U);
    assert(virtio_net_tx(NULL, pending) == 0);
    assert(g_active_allocs == 4);
    driver_stop_and_check();
    assert(pending->refcount == 0U);
    fake_device_reset();
    driver_ready();
    packet_buf_t *again = packet_alloc();
    assert(again != NULL);
    again->data_len = 32U;
    memset(again->data, 0x22, 32U);
    assert(virtio_net_tx(NULL, again) == 0);
    assert(fake_process_tx(1U) == 1);
    assert(virtio_net_poll(NULL) >= 0);
    assert(again->refcount == 0U);
    driver_stop_and_check();
}

static void test_queue_exhaustion_wrap_and_bounds(void) {
    printf("test_queue_exhaustion_wrap_and_bounds...\n");
    fake_device_reset();
    driver_ready();

    bh_virtio_net_status_t before;
    bh_virtio_net_status_t after;
    assert(virtio_net_get_status(&before) == 0);

    packet_buf_t *queued[BH_VIRTIO_NET_QUEUE_LEN];
    for (uint32_t i = 0U; i < BH_VIRTIO_NET_QUEUE_LEN; i++) {
        queued[i] = packet_alloc();
        assert(queued[i] != NULL);
        queued[i]->data_len = 64U;
        memset(queued[i]->data, (int)(i + 1U), 64U);
        assert(virtio_net_tx(NULL, queued[i]) == 0);
    }
    packet_buf_t *extra = packet_alloc();
    assert(extra != NULL);
    extra->data_len = 64U;
    memset(extra->data, 0xEE, 64U);
    int rc = virtio_net_tx(NULL, extra);
    assert(rc != 0);
    assert(extra->refcount == 1U); /* backpressure keeps caller ownership */
    assert(virtio_net_get_status(&after) == 0);
    assert(after.tx_backpressure == before.tx_backpressure + 1U);

    /* One completion frees a slot and TX recovers. */
    assert(fake_process_tx(1U) == 1);
    assert(virtio_net_poll(NULL) >= 0);
    assert(queued[0]->refcount == 0U);
    assert(virtio_net_tx(NULL, extra) == 0);
    assert(extra->refcount == 1U);

    /* Complete the rest. */
    assert(fake_process_tx(BH_VIRTIO_NET_QUEUE_LEN + 4U) == BH_VIRTIO_NET_QUEUE_LEN);
    assert(virtio_net_poll(NULL) >= 0);
    assert(virtio_net_poll(NULL) >= 0); /* second bounded TX reap budget */
    for (uint32_t i = 0U; i < BH_VIRTIO_NET_QUEUE_LEN; i++) {
        assert(queued[i]->refcount == 0U);
    }
    assert(extra->refcount == 0U);

    /* Ring wraparound: send and receive more than the ring depth. */
    assert(virtio_net_get_status(&before) == 0);
    for (uint32_t i = 0U; i < BH_VIRTIO_NET_QUEUE_LEN * 2U + 7U; i++) {
        packet_buf_t *p = packet_alloc();
        assert(p != NULL);
        p->data_len = 70U;
        for (uint32_t j = 0U; j < 70U; j++) {
            p->data[j] = (uint8_t)(i + j);
        }
        assert(virtio_net_tx(NULL, p) == 0);
        assert(fake_process_tx(1U) == 1);
        assert(virtio_net_poll(NULL) >= 0);
        assert(p->refcount == 0U);

        uint8_t in[70];
        for (uint32_t j = 0U; j < 70U; j++) {
            in[j] = (uint8_t)(i * 7U + j);
        }
        assert(fake_inject_rx(in, sizeof(in)));
        g_rx_cb_count = 0;
        assert(virtio_net_poll(NULL) >= 0);
        assert(g_rx_cb_count == 1);
        assert(g_rx_cb_last_len == sizeof(in));
        assert(memcmp(g_rx_cb_last, in, sizeof(in)) == 0);
    }
    assert(virtio_net_get_status(&after) == 0);
    assert(after.tx_completed == before.tx_completed + BH_VIRTIO_NET_QUEUE_LEN * 2U + 7U);
    assert(after.rx_completed > before.rx_completed);

    /* Bounded RX polling: 32 posted completions require two budgeted calls. */
    assert(virtio_net_get_status(&before) == 0);
    uint8_t burst[40];
    memset(burst, 0x3C, sizeof(burst));
    for (uint32_t i = 0U; i < BH_VIRTIO_NET_QUEUE_LEN; i++) {
        assert(fake_inject_rx(burst, sizeof(burst)));
    }
    g_rx_cb_count = 0;
    int work1 = virtio_net_poll(NULL);
    assert(work1 == (int)BH_VIRTIO_NET_POLL_BUDGET);
    assert(g_rx_cb_count == (int)BH_VIRTIO_NET_POLL_BUDGET);
    int work2 = virtio_net_poll(NULL);
    assert(work2 == (int)BH_VIRTIO_NET_POLL_BUDGET);
    assert(g_rx_cb_count == (int)(BH_VIRTIO_NET_POLL_BUDGET * 2U));
    /* No more RX completions. */
    assert(virtio_net_poll(NULL) >= 0);

    /* Bounded TX completion polling. */
    for (uint32_t i = 0U; i < BH_VIRTIO_NET_QUEUE_LEN; i++) {
        packet_buf_t *p = packet_alloc();
        assert(p != NULL);
        p->data_len = 50U;
        memset(p->data, 0x5A, 50U);
        assert(virtio_net_tx(NULL, p) == 0);
    }
    assert(fake_process_tx(BH_VIRTIO_NET_QUEUE_LEN) == BH_VIRTIO_NET_QUEUE_LEN);
    assert(virtio_net_get_status(&before) == 0);
    assert(virtio_net_poll(NULL) >= 0);
    assert(virtio_net_get_status(&after) == 0);
    assert(after.tx_completed == before.tx_completed + BH_VIRTIO_NET_POLL_BUDGET);
    assert(virtio_net_poll(NULL) >= 0);
    assert(virtio_net_get_status(&after) == 0);
    assert(after.tx_completed == before.tx_completed + BH_VIRTIO_NET_QUEUE_LEN);
    driver_stop_and_check();
}

static void test_invalid_and_duplicate_completions(void) {
    printf("test_invalid_and_duplicate_completions...\n");
    bh_virtio_net_status_t before;
    bh_virtio_net_status_t after;

    /* Invalid descriptor ID from device. */
    fake_device_reset();
    driver_ready();
    assert(virtio_net_get_status(&before) == 0);
    fake_write_used_raw(0U, 0xFFFFU, 12U);
    assert(virtio_net_poll(NULL) < 0);
    assert(virtio_net_get_status(&after) == 0);
    assert(after.invalid_completions == before.invalid_completions + 1U);
    assert(!after.started);
    driver_stop_and_check();

    /* Duplicate completion after descriptor release is rejected. */
    fake_device_reset();
    driver_ready();
    packet_buf_t *pkt = packet_alloc();
    assert(pkt != NULL);
    pkt->data_len = 32U;
    memset(pkt->data, 0x44, 32U);
    assert(virtio_net_tx(NULL, pkt) == 0);
    assert(fake_process_tx(1U) == 1);
    assert(virtio_net_poll(NULL) >= 0);
    assert(pkt->refcount == 0U);
    assert(virtio_net_get_status(&before) == 0);
    fake_duplicate_last_tx();
    assert(virtio_net_poll(NULL) < 0);
    assert(virtio_net_get_status(&after) == 0);
    assert(after.invalid_completions == before.invalid_completions + 1U);
    assert(!after.started);
    assert(pkt->refcount == 0U); /* no double release */
    driver_stop_and_check();
}

/* ---- Adapter and stack integration over the fake VirtIO device ---- */

static netstack_backend_rx_fn g_be_rx;
static void *g_be_rx_ctx;

static void backend_driver_rx(packet_buf_t *pkt) {
    if (g_be_rx != NULL) {
        g_be_rx(g_be_rx_ctx, pkt->data, pkt->data_len);
    }
    packet_unref(pkt);
}

static int backend_probe(void *ctx) {
    (void)ctx;
    return virtio_net_probe(&g_pci);
}

static int backend_start(void *ctx) {
    (void)ctx;
    int rc = virtio_net_bind(NULL);
    if (rc != 0) {
        return rc;
    }
    return virtio_net_start(NULL, backend_driver_rx);
}

static void backend_stop(void *ctx) {
    (void)ctx;
    (void)virtio_net_stop(NULL);
}

static int backend_tx(void *ctx, const uint8_t *frame, size_t len) {
    (void)ctx;
    if (frame == NULL || len == 0U || len > BH_VIRTIO_NET_MAX_FRAME) {
        return -1;
    }
    packet_buf_t *pkt = packet_alloc();
    if (pkt == NULL || len > pkt->tail_len) {
        if (pkt != NULL) {
            packet_unref(pkt);
        }
        return -1;
    }
    memcpy(pkt->data, frame, len);
    pkt->data_len = (uint32_t)len;
    int rc = virtio_net_tx(NULL, pkt);
    if (rc != 0) {
        packet_unref(pkt);
    }
    return rc;
}

static void backend_poll(void *ctx, uint32_t budget) {
    (void)ctx;
    (void)budget;
    (void)virtio_net_poll(NULL);
}

static void backend_set_rx(void *ctx, netstack_backend_rx_fn rx, void *rx_ctx) {
    (void)ctx;
    g_be_rx = rx;
    g_be_rx_ctx = rx_ctx;
}

static bool backend_link_up(void *ctx) {
    (void)ctx;
    bh_virtio_net_status_t st;
    if (virtio_net_get_status(&st) != 0) {
        return false;
    }
    return st.started && !st.failed;
}

static const netstack_backend_ops_t g_backend_ops = {
    .probe = backend_probe,
    .start = backend_start,
    .stop = backend_stop,
    .tx = backend_tx,
    .poll = backend_poll,
    .set_rx = backend_set_rx,
    .link_up = backend_link_up,
};

static netstack_backend_t g_backend = {.ctx = NULL, .ops = &g_backend_ops};

static int g_udp_count;
static uint8_t g_udp_last[128];
static uint16_t g_udp_last_len;

static void test_udp_callback(int id, uint32_t src_ip, uint16_t src_port,
                              const uint8_t *data, uint16_t len) {
    (void)id;
    (void)src_ip;
    (void)src_port;
    g_udp_count++;
    g_udp_last_len = len;
    assert(len <= sizeof(g_udp_last));
    memcpy(g_udp_last, data, len);
}

static size_t build_arp_reply(uint8_t *frame, const uint8_t dst_mac[6],
                              const uint8_t sha[6], uint32_t spa, uint32_t tpa) {
    ethhdr_t *eth = (ethhdr_t *)frame;
    memcpy(eth->h_dest, dst_mac, 6U);
    memcpy(eth->h_source, sha, 6U);
    eth->h_proto = bnet_htons(ETH_P_ARP);
    arphdr_t *arph = (arphdr_t *)(frame + 14U);
    arph->ar_hrd = bnet_htons(ARP_HRD_ETHER);
    arph->ar_pro = bnet_htons(ARP_PRO_IP);
    arph->ar_hln = 6U;
    arph->ar_pln = 4U;
    arph->ar_op = bnet_htons(ARP_OP_REPLY);
    arphdr_payload_t *p = (arphdr_payload_t *)(frame + 14U + sizeof(arphdr_t));
    memcpy(p->ar_sha, sha, 6U);
    p->ar_sip = spa;
    memcpy(p->ar_tha, dst_mac, 6U);
    p->ar_tip = tpa;
    return 14U + sizeof(arphdr_t) + sizeof(arphdr_payload_t);
}

static size_t build_ipv4_udp(uint8_t *frame, const uint8_t dst_mac[6],
                             const uint8_t src_mac[6], uint32_t src_ip,
                             uint32_t dst_ip, uint16_t sport, uint16_t dport,
                             const uint8_t *payload, uint16_t payload_len) {
    ethhdr_t *eth = (ethhdr_t *)frame;
    memcpy(eth->h_dest, dst_mac, 6U);
    memcpy(eth->h_source, src_mac, 6U);
    eth->h_proto = bnet_htons(ETH_P_IP);

    iphdr_t *ip = (iphdr_t *)(frame + 14U);
    memset(ip, 0, sizeof(*ip));
    ip->version = 4U;
    ip->ihl = 5U;
    uint16_t total = (uint16_t)(sizeof(iphdr_t) + sizeof(udphdr_t) + payload_len);
    ip->tot_len = bnet_htons(total);
    ip->frag_off = bnet_htons(0x4000U);
    ip->ttl = 64U;
    ip->protocol = IPPROTO_UDP;
    ip->saddr = src_ip;
    ip->daddr = dst_ip;
    ip->check = 0U;
    ip->check = net_csum_finalize(net_csum_partial(ip, sizeof(*ip), 0U));

    udphdr_t *udp = (udphdr_t *)(frame + 14U + sizeof(iphdr_t));
    udp->source = bnet_htons(sport);
    udp->dest = bnet_htons(dport);
    udp->len = bnet_htons((uint16_t)(sizeof(udphdr_t) + payload_len));
    udp->check = 0U;
    memcpy((uint8_t *)udp + sizeof(udphdr_t), payload, payload_len);
    udp->check = net_csum_udp_ipv4(udp, (size_t)sizeof(udphdr_t) + payload_len,
                                   src_ip, dst_ip);
    return 14U + total;
}

static void test_adapter_and_stack_exchange(void) {
    printf("test_adapter_and_stack_exchange...\n");
    fake_device_reset();
    driver_configure();
    virtio_adapter_unbind();
    g_be_rx = NULL;
    g_be_rx_ctx = NULL;
    assert(virtio_adapter_bind(&g_backend) == 0);
    assert(virtio_adapter_loopback_available());
    assert(!virtio_adapter_device_discovered());
    assert(!virtio_adapter_driver_initialized());
    assert(!virtio_adapter_link_available());
    assert(!virtio_adapter_is_ready(NULL));

    assert(virtio_adapter_probe() == 0);
    assert(virtio_adapter_device_discovered());
    assert(!virtio_adapter_driver_initialized());
    assert(virtio_adapter_start() == 0);
    assert(virtio_adapter_driver_initialized());
    assert(virtio_adapter_link_available());
    assert(virtio_adapter_is_ready(NULL));
    assert(virtio_adapter_bind(&g_backend) != 0); /* already started */

    extern uint8_t local_mac[6];
    const uint8_t peer_mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
    const uint32_t local_ip = IPV4_ADDR(10, 0, 2, 15);
    const uint32_t peer_ip = IPV4_ADDR(10, 0, 2, 16);
    memcpy(local_mac, g_dev_cfg, 6U);
    socket_table_init();
    assert(ipv4_set_local_ip(local_ip) == 0);

    /* ARP request leaves through the driver and fake device. */
    assert(arp_send_request(peer_ip) == 0);
    assert(fake_process_tx(1U) == 1);
    assert(g_tx_frame_count == 1U);
    assert(g_tx_frames[0].len >= 42U);
    ethhdr_t *req_eth = (ethhdr_t *)g_tx_frames[0].data;
    assert(bnet_ntohs(req_eth->h_proto) == ETH_P_ARP);
    arphdr_t *req_arp = (arphdr_t *)(g_tx_frames[0].data + 14U);
    assert(bnet_ntohs(req_arp->ar_op) == ARP_OP_REQUEST);
    arphdr_payload_t *req_payload =
        (arphdr_payload_t *)(g_tx_frames[0].data + 14U + sizeof(arphdr_t));
    assert(req_payload->ar_tip == peer_ip);
    assert(req_payload->ar_sip == local_ip);

    /* ARP reply arrives from the fake device and updates the stack cache. */
    uint8_t arp_reply[64];
    size_t arp_len = build_arp_reply(arp_reply, local_mac, peer_mac, peer_ip, local_ip);
    assert(fake_inject_rx(arp_reply, arp_len));
    virtio_adapter_poll(NULL, 8U);
    uint8_t resolved_mac[6];
    assert(arp_resolve(peer_ip, resolved_mac) == 0);
    assert(memcmp(resolved_mac, peer_mac, 6U) == 0);
    assert(virtio_adapter_rx_frames() >= 1U);

    /* Outgoing UDP frame goes through adapter, driver, queues and DMA. */
    int sock = socket_create();
    assert(sock >= 0);
    assert(socket_bind(sock, SOCK_ANY_IP, 5555U) == 0);
    assert(socket_set_rx_callback(sock, test_udp_callback) == 0);
    const uint8_t tx_payload[] = "hello";
    size_t tx_before = g_tx_frame_count;
    assert(udp_tx(sock, peer_ip, 9999U, tx_payload, (uint16_t)(sizeof(tx_payload) - 1U)) == 0);
    assert(fake_process_tx(1U) == 1);
    assert(g_tx_frame_count == tx_before + 1U);
    const fake_frame_t *udp_frame = &g_tx_frames[tx_before];
    ethhdr_t *ueth = (ethhdr_t *)udp_frame->data;
    assert(bnet_ntohs(ueth->h_proto) == ETH_P_IP);
    iphdr_t *uip = (iphdr_t *)(udp_frame->data + 14U);
    assert(uip->protocol == IPPROTO_UDP);
    assert(uip->saddr == local_ip && uip->daddr == peer_ip);
    udphdr_t *uudp = (udphdr_t *)(udp_frame->data + 14U + sizeof(iphdr_t));
    assert(bnet_ntohs(uudp->dest) == 9999U);
    assert(memcmp((const uint8_t *)uudp + sizeof(udphdr_t), tx_payload,
                  sizeof(tx_payload) - 1U) == 0);
    assert(virtio_adapter_tx_frames() >= 2U);

    /* Inbound UDP frame reaches the bound socket after software checksums. */
    const uint8_t rx_payload[] = "world";
    uint8_t udp_in[14 + 20 + 8 + 64];
    size_t udp_in_len = build_ipv4_udp(udp_in, local_mac, peer_mac, peer_ip, local_ip,
                                       9999U, 5555U, rx_payload,
                                       (uint16_t)(sizeof(rx_payload) - 1U));
    g_udp_count = 0;
    assert(fake_inject_rx(udp_in, udp_in_len));
    virtio_adapter_poll(NULL, 8U);
    assert(g_udp_count == 1);
    assert(g_udp_last_len == (uint16_t)(sizeof(rx_payload) - 1U));
    assert(memcmp(g_udp_last, rx_payload, sizeof(rx_payload) - 1U) == 0);

    /* Link loss reported by backend clears readiness. */
    assert(virtio_adapter_stop() == 0);
    assert(virtio_adapter_device_discovered());
    assert(!virtio_adapter_driver_initialized());
    assert(!virtio_adapter_link_available());
    assert(!virtio_adapter_is_ready(NULL));
    assert(g_active_allocs == 0);
    virtio_adapter_unbind();
    assert(!virtio_adapter_device_discovered());
    assert(!virtio_adapter_driver_initialized());
    assert(!virtio_adapter_link_available());
}

int main(void) {
    libpacket_init();
    test_unbound_and_mock_isolation();
    test_pci_and_initialization_failures();
    test_packet_lifecycle_and_malformed();
    test_queue_exhaustion_wrap_and_bounds();
    test_invalid_and_duplicate_completions();
    test_adapter_and_stack_exchange();
    printf("ALL test_virtio_net tests PASSED\n");
    return 0;
}
