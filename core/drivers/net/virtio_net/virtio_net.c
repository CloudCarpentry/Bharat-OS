#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include <bharat/packet/packet.h>
#include "drivers/net/net_driver.h"
#include "virtio_net.h"
#include "../../virtio/pci/virtio_pci.h"

#define VNET_F_MAC        (1ULL << 5)
#define VNET_F_VERSION_1  (1ULL << 32)

#define VNET_QUEUE_MEM_SIZE 4096U
#define VNET_QUEUE_DESC_OFF 0U
#define VNET_QUEUE_AVAIL_OFF 1024U
#define VNET_QUEUE_USED_OFF 1160U

#define VNET_RX_QUEUE 0U
#define VNET_TX_QUEUE 1U
#define VNET_QUEUE_COUNT 2U

#define VNET_MOCK_QUEUE_LEN 8U

_Static_assert(VNET_QUEUE_USED_OFF + sizeof(bh_virtq_used_t) <= VNET_QUEUE_MEM_SIZE,
               "virtqueue rings must fit in one DMA page");
_Static_assert(BH_VIRTIO_NET_RX_BUF_SIZE >= BH_VIRTIO_NET_MAX_FRAME + 12U,
               "RX DMA buffer must hold the modern virtio-net header and max frame");
_Static_assert(BH_VIRTIO_NET_TX_BUF_SIZE >= BH_VIRTIO_NET_MAX_FRAME + 12U,
               "TX DMA buffer must hold the modern virtio-net header and max frame");

typedef enum {
    VNET_BACKEND_NONE = 0,
    VNET_BACKEND_PCI,
    VNET_BACKEND_MOCK,
} vnet_backend_t;

typedef struct {
    bool present;
    void *handle;
    void *cpu;
    uint64_t dma;
    size_t size;
} vnet_dma_region_t;

typedef struct {
    bool in_use;
    packet_buf_t *pkt;
    uint16_t buf_idx;
    uint32_t len;
} vnet_tx_slot_t;

typedef struct {
    bh_virtio_net_dma_ops_t dma_ops;
    bool dma_configured;

    bh_virtio_pci_device_t vpci;
    vnet_backend_t backend;
    bool has_pci;
    bool started;
    bool failed;
    bool quarantined;
    uint16_t queue_size;
    uint16_t header_len;
    uint64_t negotiated_features;

    vnet_dma_region_t rx_queue_mem;
    vnet_dma_region_t tx_queue_mem;
    vnet_dma_region_t rx_pool;
    vnet_dma_region_t tx_pool;

    bh_virtqueue_t rx_vq;
    bh_virtqueue_t tx_vq;

    bool rx_desc_valid[BH_VIRTIO_NET_QUEUE_LEN];
    uint16_t rx_desc_buf[BH_VIRTIO_NET_QUEUE_LEN];
    bool tx_buf_busy[BH_VIRTIO_NET_QUEUE_LEN];
    vnet_tx_slot_t tx_slots[BH_VIRTIO_NET_QUEUE_LEN];

    packet_buf_t *mock_rx_ring[VNET_MOCK_QUEUE_LEN];
    uint32_t mock_rx_head;
    uint32_t mock_rx_tail;
    uint32_t mock_rx_count;
    packet_buf_t *mock_tx_ring[VNET_MOCK_QUEUE_LEN];
    uint32_t mock_tx_count;

    bh_virtio_net_status_t status;
#ifdef BHARAT_HOST_TEST
    bool test_fail_next_rx_replenish;
#endif
} virtio_net_priv_t;

static void (*netstack_rx_cb)(packet_buf_t *pkt);
static virtio_net_priv_t g_vnet_priv;
static netdrv_device_t g_vnet_device;
static bool g_vnet_inited;

static const uint8_t g_default_mac[NETDRV_MAC_LEN] = {0x02, 0x54, 0x00, 0x12, 0x34, 0x56};

static bool vnet_mac_valid(const uint8_t mac[6]) {
    if ((mac[0] & 0x01U) != 0U) {
        return false; /* multicast/broadcast is not a unicast device address */
    }
    uint8_t any = 0U;
    for (uint32_t i = 0U; i < 6U; i++) {
        any |= mac[i];
    }
    return any != 0U;
}

static void vnet_set_mac_default(netdrv_device_t *dev) {
    (void)netdrv_set_mac(dev, g_default_mac);
}

static int vnet_dma_alloc(vnet_dma_region_t *region, size_t size, size_t align) {
    virtio_net_priv_t *priv = &g_vnet_priv;
    if (region == NULL || !priv->dma_configured || priv->dma_ops.alloc == NULL ||
        priv->dma_ops.free == NULL || size == 0U) {
        return -1;
    }
    region->present = false;
    region->handle = NULL;
    region->cpu = NULL;
    region->dma = 0U;
    region->size = size;

    int rc = priv->dma_ops.alloc(priv->dma_ops.ctx, size, align, true,
                                 &region->cpu, &region->dma, &region->handle);
    if (rc != 0 || region->handle == NULL || region->cpu == NULL ||
        region->dma == 0U || (region->dma & (align - 1U)) != 0U) {
        if (rc == 0 && region->handle != NULL) {
            priv->dma_ops.free(priv->dma_ops.ctx, region->handle, size);
        }
        region->handle = NULL;
        region->cpu = NULL;
        region->dma = 0U;
        return -1;
    }
    region->present = true;
    priv->status.dma_bytes_allocated += (uint64_t)size;
    return 0;
}

static void vnet_dma_free(vnet_dma_region_t *region) {
    virtio_net_priv_t *priv = &g_vnet_priv;
    if (region == NULL || !region->present) {
        return;
    }
    if (priv->dma_configured && priv->dma_ops.free != NULL && region->handle != NULL) {
        priv->dma_ops.free(priv->dma_ops.ctx, region->handle, region->size);
    }
    if (priv->status.dma_bytes_allocated >= (uint64_t)region->size) {
        priv->status.dma_bytes_allocated -= (uint64_t)region->size;
    }
    region->present = false;
    region->handle = NULL;
    region->cpu = NULL;
    region->dma = 0U;
    region->size = 0U;
}

static int vnet_dma_sync(void *cpu_addr, size_t size, bool to_device) {
    virtio_net_priv_t *priv = &g_vnet_priv;
    if (priv->dma_ops.sync == NULL) {
        return 0;
    }
    return priv->dma_ops.sync(priv->dma_ops.ctx, cpu_addr, size, to_device);
}

static void vnet_mark_failed(virtio_net_priv_t *priv, netdrv_device_t *dev) {
    priv->failed = true;
    priv->started = false;
    priv->status.failed = true;
    priv->status.started = false;
    if (dev != NULL) {
        dev->state = NETDRV_STATE_ERROR;
        (void)netdrv_set_carrier(dev, false);
        dev->caps.flags &= ~(NETDRV_CAP_TX_CSUM | NETDRV_CAP_RX_CSUM);
    }
}

static void vnet_release_tx_packets(virtio_net_priv_t *priv) {
    for (uint32_t i = 0U; i < BH_VIRTIO_NET_QUEUE_LEN; i++) {
        if (priv->tx_slots[i].in_use) {
            if (priv->tx_slots[i].pkt != NULL) {
                packet_unref(priv->tx_slots[i].pkt);
            }
            priv->tx_buf_busy[priv->tx_slots[i].buf_idx] = false;
            priv->tx_slots[i] = (vnet_tx_slot_t){0};
        }
    }
    for (uint32_t i = 0U; i < BH_VIRTIO_NET_QUEUE_LEN; i++) {
        priv->tx_buf_busy[i] = false;
    }
}

static void vnet_free_resources(virtio_net_priv_t *priv) {
    priv->rx_vq = (bh_virtqueue_t){0};
    priv->tx_vq = (bh_virtqueue_t){0};
    for (uint32_t i = 0U; i < BH_VIRTIO_NET_QUEUE_LEN; i++) {
        priv->rx_desc_valid[i] = false;
        priv->rx_desc_buf[i] = 0U;
        priv->tx_buf_busy[i] = false;
        priv->tx_slots[i] = (vnet_tx_slot_t){0};
    }
    vnet_dma_free(&priv->rx_pool);
    vnet_dma_free(&priv->tx_pool);
    vnet_dma_free(&priv->rx_queue_mem);
    vnet_dma_free(&priv->tx_queue_mem);
}

/* Reset the device before releasing DMA memory. If reset cannot be verified,
 * keep the DMA regions quarantined so the device cannot touch freed memory. */
static int vnet_quiesce_and_release(virtio_net_priv_t *priv, netdrv_device_t *dev) {
    int reset_rc = 0;
    if (priv->backend == VNET_BACKEND_PCI && priv->has_pci &&
        (priv->rx_queue_mem.present || priv->tx_queue_mem.present || priv->vpci.started)) {
        reset_rc = bh_virtio_pci_reset_device_checked(&priv->vpci);
    }

    vnet_release_tx_packets(priv);

    if (reset_rc != 0) {
        priv->quarantined = true;
        priv->status.quarantined = true;
        priv->started = false;
        priv->failed = true;
        priv->status.started = false;
        priv->status.failed = true;
        if (dev != NULL) {
            dev->state = NETDRV_STATE_ERROR;
            (void)netdrv_set_carrier(dev, false);
        }
        return reset_rc;
    }

    vnet_free_resources(priv);
    priv->quarantined = false;
    priv->status.quarantined = false;
    priv->started = false;
    priv->status.started = false;
    return 0;
}

static void vnet_caps_init(netdrv_device_t *dev) {
    dev->caps.link_up = false;
    dev->caps.mtu = 1500U;
    dev->caps.min_mtu = 576U;
    dev->caps.max_mtu = 1500U;
    /* No checksum offload is advertised or negotiated. The stack uses
     * software checksums for every packet. */
    dev->caps.flags = NETDRV_CAP_POLL_FALLBACK;
    dev->caps.tx_queues = 1U;
    dev->caps.rx_queues = 1U;
}

static int virtio_drv_probe(netdrv_device_t *dev, void *bus_device) {
    if (dev == NULL || dev->priv == NULL) {
        return BH_VIRTIO_NET_ERR_INVALID;
    }
    virtio_net_priv_t *priv = (virtio_net_priv_t *)dev->priv;
    if (priv->started || priv->rx_queue_mem.present || priv->tx_queue_mem.present) {
        return BH_VIRTIO_NET_ERR_STATE;
    }
    if (bus_device == NULL) {
        dev->state = NETDRV_STATE_ERROR;
        priv->backend = VNET_BACKEND_NONE;
        return BH_VIRTIO_NET_ERR_NO_DEVICE;
    }
    if (!priv->dma_configured || priv->dma_ops.alloc == NULL ||
        priv->dma_ops.free == NULL) {
        dev->state = NETDRV_STATE_ERROR;
        return BH_VIRTIO_NET_ERR_DMA;
    }

    pci_device_t *pci = (pci_device_t *)bus_device;
    if (pci->vendor_id != 0x1AF4U ||
        (pci->device_id != 0x1000U && pci->device_id != 0x1041U)) {
        dev->state = NETDRV_STATE_ERROR;
        return BH_VIRTIO_NET_ERR_NO_DEVICE;
    }

    __builtin_memset(&priv->vpci, 0, sizeof(priv->vpci));
    int rc = bh_virtio_pci_probe(&priv->vpci, pci);
    if (rc != 0) {
        dev->state = NETDRV_STATE_ERROR;
        priv->backend = VNET_BACKEND_NONE;
        priv->has_pci = false;
        return BH_VIRTIO_NET_ERR_PROBE;
    }

    dev->bus_ctx = bus_device;
    priv->backend = VNET_BACKEND_PCI;
    priv->has_pci = true;
    priv->failed = false;
    priv->status.present = true;
    priv->status.failed = false;
    dev->state = NETDRV_STATE_PROBED;
    return 0;
}

static int virtio_drv_init(netdrv_device_t *dev) {
    if (dev == NULL || dev->priv == NULL) {
        return BH_VIRTIO_NET_ERR_INVALID;
    }
    virtio_net_priv_t *priv = (virtio_net_priv_t *)dev->priv;
    vnet_caps_init(dev);
    priv->failed = false;
    priv->status.failed = false;

    if (priv->backend == VNET_BACKEND_NONE) {
        dev->state = NETDRV_STATE_ERROR;
        return BH_VIRTIO_NET_ERR_NO_DEVICE;
    }

    if (priv->backend == VNET_BACKEND_MOCK) {
        priv->negotiated_features = 0U;
        priv->header_len = 0U;
        priv->status.negotiated_features = 0U;
        priv->status.header_len = 0U;
        vnet_set_mac_default(dev);
        dev->state = NETDRV_STATE_INITIALIZED;
        return 0;
    }

    if (!priv->has_pci) {
        dev->state = NETDRV_STATE_ERROR;
        return BH_VIRTIO_NET_ERR_NO_DEVICE;
    }

    const uint64_t supported = VNET_F_VERSION_1 | VNET_F_MAC;
    const uint64_t required = VNET_F_VERSION_1;
    uint64_t agreed = 0U;
    int rc = bh_virtio_pci_negotiate_features_ex(&priv->vpci, supported, required, &agreed);
    if (rc != 0 || (agreed & VNET_F_VERSION_1) == 0U) {
        priv->failed = true;
        priv->status.failed = true;
        dev->state = NETDRV_STATE_ERROR;
        return BH_VIRTIO_NET_ERR_FEATURES;
    }

    /* Do not request or advertise CSUM/GUEST_CSUM/TSO/MRG_RXBUF. */
    agreed &= ~((1ULL << 0) | (1ULL << 1) | (1ULL << 15));
    priv->negotiated_features = agreed;
    priv->header_len = 12U; /* modern VERSION_1 virtio-net header */
    priv->status.negotiated_features = agreed;
    priv->status.header_len = priv->header_len;

    uint8_t mac[NETDRV_MAC_LEN];
    if ((agreed & VNET_F_MAC) != 0U) {
        if (priv->vpci.device_cfg == NULL) {
            priv->failed = true;
            dev->state = NETDRV_STATE_ERROR;
            return BH_VIRTIO_NET_ERR_FEATURES;
        }
        for (uint32_t i = 0U; i < NETDRV_MAC_LEN; i++) {
            mac[i] = priv->vpci.device_cfg[i];
        }
        if (!vnet_mac_valid(mac)) {
            priv->failed = true;
            dev->state = NETDRV_STATE_ERROR;
            return BH_VIRTIO_NET_ERR_FEATURES;
        }
    } else {
        for (uint32_t i = 0U; i < NETDRV_MAC_LEN; i++) {
            mac[i] = g_default_mac[i];
        }
    }
    if (netdrv_set_mac(dev, mac) != 0) {
        dev->state = NETDRV_STATE_ERROR;
        return BH_VIRTIO_NET_ERR_STATE;
    }
    dev->caps.flags &= ~(NETDRV_CAP_TX_CSUM | NETDRV_CAP_RX_CSUM);
    dev->state = NETDRV_STATE_INITIALIZED;
    return 0;
}

static int vnet_setup_pci_queues(virtio_net_priv_t *priv) {
    if (vnet_dma_alloc(&priv->rx_queue_mem, VNET_QUEUE_MEM_SIZE, 4096U) != 0 ||
        vnet_dma_alloc(&priv->tx_queue_mem, VNET_QUEUE_MEM_SIZE, 4096U) != 0 ||
        vnet_dma_alloc(&priv->rx_pool,
                       (size_t)BH_VIRTIO_NET_QUEUE_LEN * BH_VIRTIO_NET_RX_BUF_SIZE,
                       4096U) != 0 ||
        vnet_dma_alloc(&priv->tx_pool,
                       (size_t)BH_VIRTIO_NET_QUEUE_LEN * BH_VIRTIO_NET_TX_BUF_SIZE,
                       4096U) != 0) {
        return BH_VIRTIO_NET_ERR_DMA;
    }

    uint8_t *rx_base = (uint8_t *)priv->rx_queue_mem.cpu;
    uint8_t *tx_base = (uint8_t *)priv->tx_queue_mem.cpu;
    bh_virtq_desc_t *rx_desc = (bh_virtq_desc_t *)(rx_base + VNET_QUEUE_DESC_OFF);
    bh_virtq_avail_t *rx_avail = (bh_virtq_avail_t *)(rx_base + VNET_QUEUE_AVAIL_OFF);
    bh_virtq_used_t *rx_used = (bh_virtq_used_t *)(rx_base + VNET_QUEUE_USED_OFF);
    bh_virtq_desc_t *tx_desc = (bh_virtq_desc_t *)(tx_base + VNET_QUEUE_DESC_OFF);
    bh_virtq_avail_t *tx_avail = (bh_virtq_avail_t *)(tx_base + VNET_QUEUE_AVAIL_OFF);
    bh_virtq_used_t *tx_used = (bh_virtq_used_t *)(tx_base + VNET_QUEUE_USED_OFF);

    int rc = bh_virtio_pci_setup_queue_dma(
        &priv->vpci, VNET_RX_QUEUE, &priv->rx_vq, rx_desc, rx_avail, rx_used,
        priv->rx_queue_mem.dma + VNET_QUEUE_DESC_OFF,
        priv->rx_queue_mem.dma + VNET_QUEUE_AVAIL_OFF,
        priv->rx_queue_mem.dma + VNET_QUEUE_USED_OFF,
        BH_VIRTIO_NET_QUEUE_LEN);
    if (rc != 0) {
        return BH_VIRTIO_NET_ERR_QUEUE;
    }
    rc = bh_virtio_pci_setup_queue_dma(
        &priv->vpci, VNET_TX_QUEUE, &priv->tx_vq, tx_desc, tx_avail, tx_used,
        priv->tx_queue_mem.dma + VNET_QUEUE_DESC_OFF,
        priv->tx_queue_mem.dma + VNET_QUEUE_AVAIL_OFF,
        priv->tx_queue_mem.dma + VNET_QUEUE_USED_OFF,
        BH_VIRTIO_NET_QUEUE_LEN);
    if (rc != 0) {
        return BH_VIRTIO_NET_ERR_QUEUE;
    }

    if (priv->rx_vq.queue_size != priv->tx_vq.queue_size) {
        return BH_VIRTIO_NET_ERR_QUEUE;
    }
    priv->queue_size = (uint16_t)priv->rx_vq.queue_size;
    priv->status.queue_size = priv->queue_size;

    for (uint32_t i = 0U; i < BH_VIRTIO_NET_QUEUE_LEN; i++) {
        priv->rx_desc_valid[i] = false;
        priv->rx_desc_buf[i] = 0U;
        priv->tx_buf_busy[i] = false;
        priv->tx_slots[i] = (vnet_tx_slot_t){0};
    }

    for (uint32_t i = 0U; i < priv->queue_size; i++) {
        uint64_t dma = priv->rx_pool.dma +
                       (uint64_t)i * (uint64_t)BH_VIRTIO_NET_RX_BUF_SIZE;
        uint16_t desc_idx = 0U;
        if (bh_virtqueue_add_rx_dma(&priv->rx_vq, dma, BH_VIRTIO_NET_RX_BUF_SIZE,
                                    &desc_idx) != 0 ||
            desc_idx >= priv->queue_size || priv->rx_desc_valid[desc_idx]) {
            return BH_VIRTIO_NET_ERR_QUEUE;
        }
        priv->rx_desc_valid[desc_idx] = true;
        priv->rx_desc_buf[desc_idx] = (uint16_t)i;
    }
    return 0;
}

static int virtio_drv_start(netdrv_device_t *dev) {
    if (dev == NULL || dev->priv == NULL) {
        return BH_VIRTIO_NET_ERR_INVALID;
    }
    virtio_net_priv_t *priv = (virtio_net_priv_t *)dev->priv;
    if (priv->backend == VNET_BACKEND_NONE || dev->state != NETDRV_STATE_INITIALIZED) {
        if (priv->backend == VNET_BACKEND_NONE) {
            return BH_VIRTIO_NET_ERR_NO_DEVICE;
        }
        if (dev->state == NETDRV_STATE_STARTED) {
            return 0;
        }
        return BH_VIRTIO_NET_ERR_STATE;
    }
    if (priv->started) {
        return 0;
    }

    if (priv->backend == VNET_BACKEND_MOCK) {
        priv->started = true;
        priv->status.started = true;
        priv->failed = false;
        priv->status.failed = false;
        dev->state = NETDRV_STATE_STARTED;
        (void)netdrv_set_carrier(dev, true);
        return 0;
    }

    if (!priv->has_pci) {
        dev->state = NETDRV_STATE_ERROR;
        return BH_VIRTIO_NET_ERR_NO_DEVICE;
    }

    priv->failed = false;
    priv->status.failed = false;
    int rc = vnet_setup_pci_queues(priv);
    if (rc != 0) {
        (void)vnet_quiesce_and_release(priv, dev);
        dev->state = NETDRV_STATE_ERROR;
        return rc;
    }

    rc = bh_virtio_pci_start_device(&priv->vpci);
    if (rc != 0) {
        (void)vnet_quiesce_and_release(priv, dev);
        dev->state = NETDRV_STATE_ERROR;
        return BH_VIRTIO_NET_ERR_QUEUE;
    }

    bh_virtio_pci_notify_queue(&priv->vpci, VNET_RX_QUEUE, &priv->rx_vq);
    priv->started = true;
    priv->status.started = true;
    priv->status.present = true;
    dev->state = NETDRV_STATE_STARTED;
    (void)netdrv_set_carrier(dev, true);
    return 0;
}

static int virtio_drv_stop(netdrv_device_t *dev) {
    if (dev == NULL || dev->priv == NULL) {
        return BH_VIRTIO_NET_ERR_INVALID;
    }
    virtio_net_priv_t *priv = (virtio_net_priv_t *)dev->priv;
    netstack_rx_cb = NULL;

    if (priv->backend == VNET_BACKEND_MOCK) {
        while (priv->mock_rx_count > 0U) {
            packet_buf_t *pkt = priv->mock_rx_ring[priv->mock_rx_head];
            priv->mock_rx_ring[priv->mock_rx_head] = NULL;
            priv->mock_rx_head = (priv->mock_rx_head + 1U) % VNET_MOCK_QUEUE_LEN;
            priv->mock_rx_count--;
            packet_unref(pkt);
        }
        for (uint32_t i = 0U; i < priv->mock_tx_count; i++) {
            packet_unref(priv->mock_tx_ring[i]);
            priv->mock_tx_ring[i] = NULL;
        }
        priv->mock_tx_count = 0U;
        priv->started = false;
        priv->status.started = false;
        dev->state = NETDRV_STATE_STOPPED;
        (void)netdrv_set_carrier(dev, false);
        return 0;
    }

    int rc = vnet_quiesce_and_release(priv, dev);
    if (rc != 0) {
        return BH_VIRTIO_NET_ERR_STATE;
    }
    dev->state = NETDRV_STATE_STOPPED;
    (void)netdrv_set_carrier(dev, false);
    return 0;
}

static int vnet_tx_reap(virtio_net_priv_t *priv, netdrv_device_t *dev, uint32_t budget) {
    uint32_t processed = 0U;
    while (processed < budget) {
        uint16_t desc_idx = 0U;
        uint32_t used_len = 0U;
        bh_virtq_poll_result_t poll =
            bh_virtqueue_poll_used_ex(&priv->tx_vq, &desc_idx, &used_len);
        if (poll == BH_VIRTQ_POLL_EMPTY) {
            break;
        }
        if (poll == BH_VIRTQ_POLL_INVALID || desc_idx >= priv->queue_size ||
            !priv->tx_slots[desc_idx].in_use ||
            used_len != 0U) {
            priv->status.invalid_completions++;
            vnet_mark_failed(priv, dev);
            return BH_VIRTIO_NET_ERR_CORRUPT;
        }
        if (bh_virtqueue_free_descriptor_checked(&priv->tx_vq, desc_idx) != 0) {
            priv->status.invalid_completions++;
            vnet_mark_failed(priv, dev);
            return BH_VIRTIO_NET_ERR_CORRUPT;
        }
        vnet_tx_slot_t slot = priv->tx_slots[desc_idx];
        priv->tx_slots[desc_idx] = (vnet_tx_slot_t){0};
        if (slot.buf_idx < BH_VIRTIO_NET_QUEUE_LEN) {
            priv->tx_buf_busy[slot.buf_idx] = false;
        }
        if (slot.pkt != NULL) {
            packet_unref(slot.pkt);
        }
        priv->status.tx_completed++;
        processed++;
    }
    return (int)processed;
}

static int vnet_tx_find_buffer(const virtio_net_priv_t *priv) {
    for (uint32_t i = 0U; i < priv->queue_size; i++) {
        if (!priv->tx_buf_busy[i]) {
            return (int)i;
        }
    }
    return -1;
}

static int virtio_drv_tx(netdrv_device_t *dev, packet_buf_t *pkt, uint8_t queue_id) {
    if (dev == NULL || dev->priv == NULL || pkt == NULL) {
        return BH_VIRTIO_NET_ERR_INVALID;
    }
    if (queue_id != 0U) {
        return BH_VIRTIO_NET_ERR_INVALID;
    }
    virtio_net_priv_t *priv = (virtio_net_priv_t *)dev->priv;
    if (!priv->started || priv->failed || dev->state != NETDRV_STATE_STARTED) {
        return BH_VIRTIO_NET_ERR_STATE;
    }
    if (pkt->data_len > BH_VIRTIO_NET_MAX_FRAME) {
        return BH_VIRTIO_NET_ERR_INVALID;
    }
    if ((pkt->flags & PACKET_FLAG_TX_CSUM_REQ) != 0U) {
        /* We never negotiate VIRTIO_NET_F_CSUM; never drop while claiming success. */
        return BH_VIRTIO_NET_ERR_UNSUPPORTED;
    }

    if (priv->backend == VNET_BACKEND_MOCK) {
        if (priv->mock_tx_count >= VNET_MOCK_QUEUE_LEN) {
            priv->status.tx_backpressure++;
            return NETDRV_ERR_BACKPRESSURE;
        }
        priv->mock_tx_ring[priv->mock_tx_count++] = pkt;
        return 0;
    }

    int reap_rc = vnet_tx_reap(priv, dev, 4U);
    if (reap_rc < 0) {
        return reap_rc;
    }

    int buf_idx = vnet_tx_find_buffer(priv);
    if (buf_idx < 0) {
        priv->status.tx_backpressure++;
        return NETDRV_ERR_BACKPRESSURE;
    }
    if (priv->header_len == 0U || pkt->data_len == 0U ||
        (uint32_t)priv->header_len + pkt->data_len > BH_VIRTIO_NET_TX_BUF_SIZE) {
        return BH_VIRTIO_NET_ERR_INVALID;
    }

    uint8_t *dma_cpu = (uint8_t *)priv->tx_pool.cpu +
                       (size_t)buf_idx * BH_VIRTIO_NET_TX_BUF_SIZE;
    uint64_t dma_addr = priv->tx_pool.dma +
                        (uint64_t)buf_idx * (uint64_t)BH_VIRTIO_NET_TX_BUF_SIZE;
    __builtin_memset(dma_cpu, 0, priv->header_len);
    __builtin_memcpy(dma_cpu + priv->header_len, pkt->data, pkt->data_len);
    uint32_t total_len = (uint32_t)priv->header_len + pkt->data_len;
    if (vnet_dma_sync(dma_cpu, total_len, true) != 0) {
        return BH_VIRTIO_NET_ERR_DMA;
    }

    uint16_t desc_idx = 0U;
    int add_rc = bh_virtqueue_add_tx_dma(&priv->tx_vq, dma_addr, total_len, &desc_idx);
    if (add_rc != 0) {
        if (add_rc == -2 && !bh_virtqueue_is_corrupt(&priv->tx_vq)) {
            priv->status.tx_backpressure++;
            return NETDRV_ERR_BACKPRESSURE;
        }
        priv->status.invalid_completions++;
        vnet_mark_failed(priv, dev);
        return BH_VIRTIO_NET_ERR_CORRUPT;
    }
    if (desc_idx >= priv->queue_size || priv->tx_slots[desc_idx].in_use) {
        priv->status.invalid_completions++;
        vnet_mark_failed(priv, dev);
        return BH_VIRTIO_NET_ERR_CORRUPT;
    }

    priv->tx_buf_busy[buf_idx] = true;
    priv->tx_slots[desc_idx] = (vnet_tx_slot_t){
        .in_use = true,
        .pkt = pkt,
        .buf_idx = (uint16_t)buf_idx,
        .len = total_len,
    };
    bh_virtio_pci_notify_queue(&priv->vpci, VNET_TX_QUEUE, &priv->tx_vq);
    return 0;
}

static int vnet_rx_repost(virtio_net_priv_t *priv, uint16_t desc_idx) {
    if (desc_idx >= priv->queue_size || !priv->rx_desc_valid[desc_idx]) {
        return -1;
    }
    uint16_t buf_idx = priv->rx_desc_buf[desc_idx];
    if (bh_virtqueue_free_descriptor_checked(&priv->rx_vq, desc_idx) != 0) {
        return -1;
    }
    priv->rx_desc_valid[desc_idx] = false;
    priv->rx_desc_buf[desc_idx] = 0U;

#ifdef BHARAT_HOST_TEST
    if (priv->test_fail_next_rx_replenish) {
        priv->test_fail_next_rx_replenish = false;
        priv->status.rx_replenish_failures++;
        return -1;
    }
#endif

    if (buf_idx >= BH_VIRTIO_NET_QUEUE_LEN) {
        return -1;
    }
    uint64_t dma = priv->rx_pool.dma +
                   (uint64_t)buf_idx * (uint64_t)BH_VIRTIO_NET_RX_BUF_SIZE;
    uint16_t new_desc = 0U;
    if (bh_virtqueue_add_rx_dma(&priv->rx_vq, dma, BH_VIRTIO_NET_RX_BUF_SIZE,
                                &new_desc) != 0) {
        priv->status.rx_replenish_failures++;
        return -1;
    }
    if (new_desc >= priv->queue_size || priv->rx_desc_valid[new_desc]) {
        priv->status.rx_replenish_failures++;
        return -1;
    }
    priv->rx_desc_valid[new_desc] = true;
    priv->rx_desc_buf[new_desc] = buf_idx;
    bh_virtio_pci_notify_queue(&priv->vpci, VNET_RX_QUEUE, &priv->rx_vq);
    return 0;
}

/* Returns 0 empty, 1 dropped, 2 delivered, -1 error. */
static int vnet_rx_process_one(virtio_net_priv_t *priv, netdrv_device_t *dev,
                               packet_buf_t **out_pkt) {
    if (out_pkt != NULL) {
        *out_pkt = NULL;
    }
    uint16_t desc_idx = 0U;
    uint32_t used_len = 0U;
    bh_virtq_poll_result_t poll =
        bh_virtqueue_poll_used_ex(&priv->rx_vq, &desc_idx, &used_len);
    if (poll == BH_VIRTQ_POLL_EMPTY) {
        return 0;
    }
    if (poll == BH_VIRTQ_POLL_INVALID || desc_idx >= priv->queue_size ||
        !priv->rx_desc_valid[desc_idx]) {
        priv->status.invalid_completions++;
        vnet_mark_failed(priv, dev);
        return -1;
    }

    uint16_t buf_idx = priv->rx_desc_buf[desc_idx];
    if (buf_idx >= BH_VIRTIO_NET_QUEUE_LEN ||
        buf_idx >= priv->queue_size) {
        priv->status.invalid_completions++;
        vnet_mark_failed(priv, dev);
        return -1;
    }
    uint8_t *buf = (uint8_t *)priv->rx_pool.cpu +
                   (size_t)buf_idx * BH_VIRTIO_NET_RX_BUF_SIZE;
    if (vnet_dma_sync(buf, BH_VIRTIO_NET_RX_BUF_SIZE, false) != 0) {
        priv->status.rx_dropped++;
        if (vnet_rx_repost(priv, desc_idx) != 0) {
            vnet_mark_failed(priv, dev);
            return -1;
        }
        return 1;
    }

    uint32_t hdr_len = priv->header_len;
    if (used_len < hdr_len || used_len == 0U) {
        priv->status.rx_truncated++;
        priv->status.rx_dropped++;
        if (vnet_rx_repost(priv, desc_idx) != 0) {
            vnet_mark_failed(priv, dev);
            return -1;
        }
        return 1;
    }
    uint32_t payload_len = used_len - hdr_len;
    if (payload_len == 0U || payload_len > BH_VIRTIO_NET_MAX_FRAME ||
        payload_len > BH_VIRTIO_NET_RX_BUF_SIZE - hdr_len) {
        priv->status.rx_oversized++;
        priv->status.rx_dropped++;
        if (vnet_rx_repost(priv, desc_idx) != 0) {
            vnet_mark_failed(priv, dev);
            return -1;
        }
        return 1;
    }

    /* We negotiate neither CSUM nor GSO nor MRG_RXBUF. Only a zeroed header
     * (with num_buffers <= 1 for the 12-byte VERSION_1 format) is valid.
     * Never trust a feature bit as proof that this packet's checksum is good. */
    uint8_t hdr_flags = buf[0];
    uint8_t hdr_gso = buf[1];
    bool hdr_bad = (hdr_flags != 0U || hdr_gso != 0U);
    if (!hdr_bad && hdr_len >= 12U) {
        uint16_t num_buffers = (uint16_t)buf[10] | ((uint16_t)buf[11] << 8);
        if (num_buffers > 1U) {
            hdr_bad = true;
        }
    }
    if (hdr_bad) {
        priv->status.rx_malformed++;
        priv->status.rx_dropped++;
        if (vnet_rx_repost(priv, desc_idx) != 0) {
            vnet_mark_failed(priv, dev);
            return -1;
        }
        return 1;
    }

    packet_buf_t *pkt = packet_alloc();
    if (pkt == NULL || payload_len > pkt->tail_len) {
        if (pkt != NULL) {
            packet_unref(pkt);
        }
        priv->status.rx_dropped++;
        if (vnet_rx_repost(priv, desc_idx) != 0) {
            vnet_mark_failed(priv, dev);
            return -1;
        }
        return 1;
    }
    __builtin_memcpy(pkt->data, buf + hdr_len, payload_len);
    pkt->data_len = payload_len;
    pkt->flags = 0U; /* software checksum validation is always required */

    if (vnet_rx_repost(priv, desc_idx) != 0) {
        packet_unref(pkt);
        vnet_mark_failed(priv, dev);
        return -1;
    }

    priv->status.rx_completed++;
    if (out_pkt != NULL) {
        *out_pkt = pkt;
    }
    return 2;
}

static int vnet_mock_poll(virtio_net_priv_t *priv, netdrv_device_t *dev, uint32_t budget) {
    uint32_t work = 0U;
    while (work < budget && priv->mock_rx_count > 0U) {
        packet_buf_t *pkt = priv->mock_rx_ring[priv->mock_rx_head];
        priv->mock_rx_ring[priv->mock_rx_head] = NULL;
        priv->mock_rx_head = (priv->mock_rx_head + 1U) % VNET_MOCK_QUEUE_LEN;
        priv->mock_rx_count--;
        if (netstack_rx_cb != NULL) {
            netstack_rx_cb(pkt);
        } else {
            packet_unref(pkt);
        }
        dev->stats.rx_packets++;
        work++;
    }
    return (int)work;
}

static int virtio_drv_rx(netdrv_device_t *dev, packet_buf_t **out_pkt, uint8_t queue_id) {
    if (dev == NULL || dev->priv == NULL || out_pkt == NULL || queue_id != 0U) {
        return -1;
    }
    virtio_net_priv_t *priv = (virtio_net_priv_t *)dev->priv;
    if (!priv->started || priv->failed) {
        return -1;
    }
    if (priv->backend == VNET_BACKEND_MOCK) {
        if (priv->mock_rx_count == 0U) {
            return -1;
        }
        *out_pkt = priv->mock_rx_ring[priv->mock_rx_head];
        priv->mock_rx_ring[priv->mock_rx_head] = NULL;
        priv->mock_rx_head = (priv->mock_rx_head + 1U) % VNET_MOCK_QUEUE_LEN;
        priv->mock_rx_count--;
        return *out_pkt != NULL ? 0 : -1;
    }
    packet_buf_t *pkt = NULL;
    int rc = vnet_rx_process_one(priv, dev, &pkt);
    if (rc == 2 && pkt != NULL) {
        *out_pkt = pkt;
        return 0;
    }
    return -1;
}

static int virtio_drv_poll(netdrv_device_t *dev) {
    if (dev == NULL || dev->priv == NULL) {
        return -1;
    }
    virtio_net_priv_t *priv = (virtio_net_priv_t *)dev->priv;
    dev->stats.poll_count++;
    if (!priv->started || priv->failed) {
        return BH_VIRTIO_NET_ERR_STATE;
    }
    if (priv->backend == VNET_BACKEND_MOCK) {
        return vnet_mock_poll(priv, dev, BH_VIRTIO_NET_POLL_BUDGET);
    }

    int work = 0;
    int tx_done = vnet_tx_reap(priv, dev, BH_VIRTIO_NET_POLL_BUDGET);
    if (tx_done < 0) {
        return tx_done;
    }
    work += tx_done;

    uint32_t rx_processed = 0U;
    while (rx_processed < BH_VIRTIO_NET_POLL_BUDGET) {
        packet_buf_t *pkt = NULL;
        int rc = vnet_rx_process_one(priv, dev, &pkt);
        if (rc < 0) {
            return BH_VIRTIO_NET_ERR_CORRUPT;
        }
        if (rc == 0) {
            break;
        }
        rx_processed++;
        work++;
        if (rc == 2 && pkt != NULL) {
            dev->stats.rx_packets++;
            dev->stats.rx_bytes += pkt->data_len;
            if (netstack_rx_cb != NULL) {
                netstack_rx_cb(pkt);
            } else {
                packet_unref(pkt);
            }
        }
    }
    return work;
}

static int virtio_drv_irq(netdrv_device_t *dev, uint32_t irq_status) {
    if (dev == NULL || dev->priv == NULL) {
        return -1;
    }
    virtio_net_priv_t *priv = (virtio_net_priv_t *)dev->priv;
    if (!priv->started) {
        return BH_VIRTIO_NET_ERR_STATE;
    }
    if (priv->backend == VNET_BACKEND_PCI) {
        uint8_t isr = bh_virtio_pci_ack_irq(&priv->vpci);
        if (irq_status == 0U) {
            irq_status = isr;
        } else {
            (void)isr;
        }
    }
    (void)irq_status;
    return virtio_drv_poll(dev);
}

static int virtio_drv_set_mtu(netdrv_device_t *dev, uint32_t mtu) {
    if (dev == NULL || mtu < 576U || mtu > 1500U) {
        return -1;
    }
    return 0;
}

static int virtio_drv_set_promisc(netdrv_device_t *dev, bool enabled) {
    (void)dev;
    (void)enabled;
    /* The driver has no control queue to program a receive filter. Do not
     * claim that promiscuous mode was enabled. */
    return -1;
}

static const netdrv_ops_t g_vnet_ops = {
    .probe = virtio_drv_probe,
    .init = virtio_drv_init,
    .start = virtio_drv_start,
    .stop = virtio_drv_stop,
    .tx = virtio_drv_tx,
    .rx = virtio_drv_rx,
    .poll = virtio_drv_poll,
    .irq = virtio_drv_irq,
    .set_mtu = virtio_drv_set_mtu,
    .set_promisc = virtio_drv_set_promisc,
};

int virtio_net_driver_configure(const bh_virtio_net_dma_ops_t *dma_ops) {
    if (g_vnet_priv.started || g_vnet_priv.rx_queue_mem.present ||
        g_vnet_priv.tx_queue_mem.present) {
        return BH_VIRTIO_NET_ERR_STATE;
    }
    if (dma_ops == NULL) {
        g_vnet_priv.dma_ops = (bh_virtio_net_dma_ops_t){0};
        g_vnet_priv.dma_configured = false;
        return 0;
    }
    if (dma_ops->alloc == NULL || dma_ops->free == NULL) {
        return BH_VIRTIO_NET_ERR_INVALID;
    }
    g_vnet_priv.dma_ops = *dma_ops;
    g_vnet_priv.dma_configured = true;
    return 0;
}

int virtio_net_init(void) {
    if (g_vnet_inited) {
        return 0;
    }
    __builtin_memset(&g_vnet_device, 0, sizeof(g_vnet_device));
    g_vnet_device.name = "virtio-net0";
    g_vnet_device.device_id = 0U;
    g_vnet_device.ops = &g_vnet_ops;
    g_vnet_device.priv = &g_vnet_priv;
    vnet_caps_init(&g_vnet_device);
    g_vnet_priv.backend = VNET_BACKEND_NONE;
    g_vnet_priv.has_pci = false;
    g_vnet_priv.started = false;
    g_vnet_priv.failed = false;
    g_vnet_priv.quarantined = false;
    g_vnet_priv.queue_size = 0U;
    g_vnet_priv.header_len = 0U;
    g_vnet_priv.negotiated_features = 0U;
    g_vnet_priv.status = (bh_virtio_net_status_t){0};
    if (netdrv_register(&g_vnet_device) != 0) {
        return -1;
    }
    if (netdrv_set_mac(&g_vnet_device, g_default_mac) != 0) {
        (void)netdrv_unregister(&g_vnet_device);
        return -1;
    }
    g_vnet_inited = true;
    return 0;
}

int virtio_net_probe(void *device) {
    if (!g_vnet_inited) {
        if (virtio_net_init() != 0) {
            return BH_VIRTIO_NET_ERR_STATE;
        }
    }
    return g_vnet_device.ops->probe(&g_vnet_device, device);
}

int virtio_net_bind(void *device) {
    (void)device;
    if (!g_vnet_inited) {
        return BH_VIRTIO_NET_ERR_STATE;
    }
    return g_vnet_device.ops->init(&g_vnet_device);
}

int virtio_net_start(void *device, void (*rx_callback)(packet_buf_t *)) {
    (void)device;
    if (!g_vnet_inited) {
        return BH_VIRTIO_NET_ERR_STATE;
    }
    netstack_rx_cb = rx_callback;
    int rc = g_vnet_device.ops->start(&g_vnet_device);
    if (rc != 0) {
        netstack_rx_cb = NULL;
    }
    return rc;
}

int virtio_net_stop(void *device) {
    (void)device;
    if (!g_vnet_inited) {
        return BH_VIRTIO_NET_ERR_STATE;
    }
    return g_vnet_device.ops->stop(&g_vnet_device);
}

int virtio_net_tx(void *device, packet_buf_t *pkt) {
    (void)device;
    if (!g_vnet_inited) {
        return BH_VIRTIO_NET_ERR_STATE;
    }
    return netdrv_submit_tx(&g_vnet_device, pkt, 0U);
}

int virtio_net_poll(void *device) {
    (void)device;
    if (!g_vnet_inited) {
        return BH_VIRTIO_NET_ERR_STATE;
    }
    return g_vnet_device.ops->poll(&g_vnet_device);
}

int virtio_net_get_status(bh_virtio_net_status_t *out_status) {
    if (out_status == NULL) {
        return -1;
    }
    g_vnet_priv.status.registered = g_vnet_inited;
    g_vnet_priv.status.present = g_vnet_priv.has_pci ||
                                 g_vnet_priv.backend == VNET_BACKEND_MOCK;
    g_vnet_priv.status.started = g_vnet_priv.started;
    g_vnet_priv.status.failed = g_vnet_priv.failed;
    g_vnet_priv.status.quarantined = g_vnet_priv.quarantined;
    g_vnet_priv.status.queue_size = g_vnet_priv.queue_size;
    g_vnet_priv.status.header_len = g_vnet_priv.header_len;
    g_vnet_priv.status.negotiated_features = g_vnet_priv.negotiated_features;
    *out_status = g_vnet_priv.status;
    return 0;
}

int virtio_net_get_mac(uint8_t out_mac[6]) {
    if (out_mac == NULL || !g_vnet_inited) {
        return -1;
    }
    for (uint32_t i = 0U; i < 6U; i++) {
        out_mac[i] = g_vnet_device.mac[i];
    }
    return 0;
}

#ifdef BHARAT_HOST_TEST
int virtio_net_mock_init(void) {
    if (g_vnet_priv.started || g_vnet_priv.rx_queue_mem.present ||
        g_vnet_priv.tx_queue_mem.present) {
        return BH_VIRTIO_NET_ERR_STATE;
    }
    if (virtio_net_init() != 0) {
        return BH_VIRTIO_NET_ERR_STATE;
    }
    g_vnet_priv.backend = VNET_BACKEND_MOCK;
    g_vnet_priv.has_pci = false;
    g_vnet_priv.mock_rx_head = 0U;
    g_vnet_priv.mock_rx_tail = 0U;
    g_vnet_priv.mock_rx_count = 0U;
    g_vnet_priv.mock_tx_count = 0U;
    g_vnet_priv.failed = false;
    g_vnet_priv.status.failed = false;
    return virtio_net_bind(NULL);
}

void virtio_net_mock_rx(const void *buffer, size_t length) {
    if (!g_vnet_inited || g_vnet_priv.backend != VNET_BACKEND_MOCK ||
        !g_vnet_priv.started || buffer == NULL || length == 0U ||
        length > BH_VIRTIO_NET_MAX_FRAME) {
        g_vnet_device.stats.rx_errors++;
        g_vnet_priv.status.rx_dropped++;
        return;
    }
    if (g_vnet_priv.mock_rx_count >= VNET_MOCK_QUEUE_LEN) {
        g_vnet_device.stats.rx_drops++;
        g_vnet_priv.status.rx_dropped++;
        return;
    }
    packet_buf_t *pkt = packet_alloc();
    if (pkt == NULL || length > pkt->tail_len) {
        if (pkt != NULL) {
            packet_unref(pkt);
        }
        g_vnet_device.stats.rx_drops++;
        g_vnet_priv.status.rx_dropped++;
        return;
    }
    __builtin_memcpy(pkt->data, buffer, length);
    pkt->data_len = (uint32_t)length;
    pkt->flags = 0U;
    g_vnet_priv.mock_rx_ring[g_vnet_priv.mock_rx_tail] = pkt;
    g_vnet_priv.mock_rx_tail = (g_vnet_priv.mock_rx_tail + 1U) % VNET_MOCK_QUEUE_LEN;
    g_vnet_priv.mock_rx_count++;
}

uint32_t virtio_net_mock_tx_count(void) {
    return g_vnet_priv.mock_tx_count;
}

int virtio_net_mock_tx_read(uint32_t index, uint8_t *out, size_t capacity, size_t *out_len) {
    if (index >= g_vnet_priv.mock_tx_count || out == NULL || out_len == NULL) {
        return -1;
    }
    packet_buf_t *pkt = g_vnet_priv.mock_tx_ring[index];
    if (pkt->data_len > capacity) {
        return -1;
    }
    __builtin_memcpy(out, pkt->data, pkt->data_len);
    *out_len = pkt->data_len;
    return 0;
}

void virtio_net_test_fail_next_rx_replenish(void) {
    g_vnet_priv.test_fail_next_rx_replenish = true;
}
#endif
