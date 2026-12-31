#ifndef NETSTACK_DRIVER_VIRTIO_ADAPTER_H
#define NETSTACK_DRIVER_VIRTIO_ADAPTER_H

#include "netbuf.h"
#include <bharat/packet/packet.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Explicit netstack network-device backend contract.
 *
 * The network service does not enumerate or claim PCI hardware. A trusted
 * device-manager/kernel adapter must bind an already-authorized backend here.
 * When no backend is bound, init, TX and readiness fail closed.
 */
typedef void (*netstack_backend_rx_fn)(void *ctx, const uint8_t *frame, size_t len);

typedef struct {
    int (*probe)(void *ctx);
    int (*start)(void *ctx);
    void (*stop)(void *ctx);
    int (*tx)(void *ctx, const uint8_t *frame, size_t len);
    void (*poll)(void *ctx, uint32_t budget);
    void (*set_rx)(void *ctx, netstack_backend_rx_fn rx, void *rx_ctx);
    bool (*link_up)(void *ctx);
} netstack_backend_ops_t;

typedef struct {
    void *ctx;
    const netstack_backend_ops_t *ops;
} netstack_backend_t;

/* Bind an explicit authorized backend. Binding fails if another backend is
 * currently started. */
int virtio_adapter_bind(const netstack_backend_t *backend);
void virtio_adapter_unbind(void);

/* Legacy helper: requires a bound backend. Calls probe then start. Never
 * enumerates PCI or falls back to a mock backend. */
int virtio_adapter_init(void);

/* Explicit lifecycle stages. */
int virtio_adapter_probe(void);
int virtio_adapter_start(void);
int virtio_adapter_stop(void);

/* Transmit a stack buffer. Returns 0 only after the backend accepts it. */
int virtio_adapter_tx(netbuf_t *nb);

/* Receive path callback used by a bound driver adapter. */
void virtio_adapter_rx(packet_buf_t *pkt);

/* Bounded poll callback matching netstack_runtime_backend_t.poll. */
void virtio_adapter_poll(void *ctx, uint32_t budget);

/* Readiness callback matching netstack_runtime_backend_t.is_ready. */
bool virtio_adapter_is_ready(void *ctx);

/* Separate state observations. Only verified stages become true. */
bool virtio_adapter_loopback_available(void);
bool virtio_adapter_device_discovered(void);
bool virtio_adapter_driver_initialized(void);
bool virtio_adapter_link_available(void);
uint64_t virtio_adapter_tx_frames(void);
uint64_t virtio_adapter_rx_frames(void);

#endif /* NETSTACK_DRIVER_VIRTIO_ADAPTER_H */
