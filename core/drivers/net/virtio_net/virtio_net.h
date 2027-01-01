#ifndef BHARAT_VIRTIO_NET_H
#define BHARAT_VIRTIO_NET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <bharat/packet/packet.h>

#define BH_VIRTIO_NET_QUEUE_LEN 32U
#define BH_VIRTIO_NET_RX_BUF_SIZE 1536U
#define BH_VIRTIO_NET_TX_BUF_SIZE 1536U
#define BH_VIRTIO_NET_MAX_FRAME 1514U
#define BH_VIRTIO_NET_POLL_BUDGET 16U

#define BH_VIRTIO_NET_ERR_INVALID (-1)
#define BH_VIRTIO_NET_ERR_NO_DEVICE (-2)
#define BH_VIRTIO_NET_ERR_PROBE (-3)
#define BH_VIRTIO_NET_ERR_FEATURES (-4)
#define BH_VIRTIO_NET_ERR_QUEUE (-5)
#define BH_VIRTIO_NET_ERR_DMA (-6)
#define BH_VIRTIO_NET_ERR_STATE (-7)
#define BH_VIRTIO_NET_ERR_BACKPRESSURE (-8)
#define BH_VIRTIO_NET_ERR_UNSUPPORTED (-9)
#define BH_VIRTIO_NET_ERR_CORRUPT (-10)

/* Device-visible DMA operation contract. The driver never converts a CPU
 * pointer into a DMA address. An authorized driver-domain adapter supplies
 * coherent allocations with their device-visible addresses and cache
 * synchronization. Without this contract PCI operation fails closed. */
typedef struct bh_virtio_net_dma_ops {
    void *ctx;
    int (*alloc)(void *ctx, size_t size, size_t align, bool zero,
                 void **out_cpu, uint64_t *out_dma, void **out_handle);
    void (*free)(void *ctx, void *handle, size_t size);
    /* to_device=true: CPU wrote data, device may read. false: device wrote,
     * CPU may read. */
    int (*sync)(void *ctx, void *cpu_addr, size_t size, bool to_device);
} bh_virtio_net_dma_ops_t;

typedef struct {
    bool registered;
    bool present;
    bool started;
    bool failed;
    bool quarantined;
    uint16_t queue_size;
    uint16_t header_len;
    uint64_t negotiated_features;
    uint64_t rx_completed;
    uint64_t tx_completed;
    uint64_t rx_dropped;
    uint64_t rx_truncated;
    uint64_t rx_oversized;
    uint64_t rx_malformed;
    uint64_t rx_replenish_failures;
    uint64_t tx_backpressure;
    uint64_t invalid_completions;
    uint64_t dma_bytes_allocated;
} bh_virtio_net_status_t;

/* Configure the authorized DMA adapter before probe/start. Pass NULL to clear.
 * Changing it while a device is started fails. */
int virtio_net_driver_configure(const bh_virtio_net_dma_ops_t *dma_ops);

int virtio_net_init(void);
int virtio_net_probe(void *device);
int virtio_net_bind(void *device);
int virtio_net_start(void *device, void (*rx_callback)(packet_buf_t *));
int virtio_net_stop(void *device);
/* Returns 0 only when ownership of pkt passes to the driver. On error,
 * including backpressure, the caller keeps ownership. */
int virtio_net_tx(void *device, packet_buf_t *pkt);
int virtio_net_poll(void *device);
int virtio_net_get_status(bh_virtio_net_status_t *out_status);
int virtio_net_get_mac(uint8_t out_mac[6]);

#ifdef BHARAT_HOST_TEST
/* Explicit test-only automotive mock backend. Production code never calls
 * these. virtio_net_mock_rx() ignores input unless mock_init() enabled the
 * explicit mock backend. */
int virtio_net_mock_init(void);
void virtio_net_mock_rx(const void *buffer, size_t length);
uint32_t virtio_net_mock_tx_count(void);
int virtio_net_mock_tx_read(uint32_t index, uint8_t *out, size_t capacity, size_t *out_len);
void virtio_net_test_fail_next_rx_replenish(void);
#endif

#endif /* BHARAT_VIRTIO_NET_H */
