#include "driver_virtio_adapter.h"
#include "ethernet.h"
#include <stddef.h>
#include <string.h>

#define VIRTIO_ADAPTER_POLL_MAX 64u

typedef struct {
    bool bound;
    netstack_backend_t backend;
    bool discovered;
    bool initialized;
    bool link_available;
    uint64_t tx_frames;
    uint64_t rx_frames;
    uint64_t rx_dropped;
} adapter_state_t;

static adapter_state_t g_adapter;

static bool adapter_ops_valid(const netstack_backend_ops_t *ops) {
    return ops != NULL && ops->probe != NULL && ops->start != NULL &&
           ops->stop != NULL && ops->tx != NULL && ops->poll != NULL &&
           ops->set_rx != NULL && ops->link_up != NULL;
}

int virtio_adapter_bind(const netstack_backend_t *backend) {
    if (backend == NULL || backend->ops == NULL ||
        !adapter_ops_valid(backend->ops)) {
        return -1;
    }
    if (g_adapter.initialized) {
        return -1;
    }
    g_adapter.backend = *backend;
    g_adapter.bound = true;
    g_adapter.discovered = false;
    g_adapter.initialized = false;
    g_adapter.link_available = false;
    g_adapter.tx_frames = 0u;
    g_adapter.rx_frames = 0u;
    g_adapter.rx_dropped = 0u;
    return 0;
}

void virtio_adapter_unbind(void) {
    if (g_adapter.bound && g_adapter.initialized) {
        g_adapter.backend.ops->stop(g_adapter.backend.ctx);
    }
    g_adapter = (adapter_state_t){0};
}

int virtio_adapter_probe(void) {
    if (!g_adapter.bound || g_adapter.initialized) {
        return -1;
    }
    int rc = g_adapter.backend.ops->probe(g_adapter.backend.ctx);
    if (rc != 0) {
        g_adapter.discovered = false;
        g_adapter.link_available = false;
        return -1;
    }
    g_adapter.discovered = true;
    return 0;
}

static void adapter_frame_rx(void *ctx, const uint8_t *frame, size_t len) {
    (void)ctx;
    if (!g_adapter.initialized || frame == NULL || len == 0u ||
        len > (size_t)NETBUF_MAX_SIZE - (size_t)NETBUF_DEFAULT_HEADROOM) {
        g_adapter.rx_dropped++;
        return;
    }

    netbuf_t nb;
    netbuf_init(&nb);
    uint8_t *buf = netbuf_put(&nb, (uint16_t)len);
    if (buf == NULL) {
        g_adapter.rx_dropped++;
        return;
    }
    memcpy(buf, frame, len);
    /* No hardware checksum metadata is accepted from the backend. Every
     * packet remains subject to software checksum verification in the stack. */
    g_adapter.rx_frames++;
    (void)ethernet_rx(&nb);
}

int virtio_adapter_start(void) {
    if (!g_adapter.bound || !g_adapter.discovered || g_adapter.initialized) {
        return -1;
    }
    g_adapter.backend.ops->set_rx(g_adapter.backend.ctx, adapter_frame_rx, NULL);
    int rc = g_adapter.backend.ops->start(g_adapter.backend.ctx);
    if (rc != 0) {
        g_adapter.initialized = false;
        g_adapter.link_available = false;
        return -1;
    }
    g_adapter.initialized = true;
    g_adapter.link_available = g_adapter.backend.ops->link_up(g_adapter.backend.ctx);
    return 0;
}

int virtio_adapter_init(void) {
    if (!g_adapter.bound) {
        return -1;
    }
    if (virtio_adapter_probe() != 0) {
        return -1;
    }
    return virtio_adapter_start();
}

int virtio_adapter_stop(void) {
    if (!g_adapter.bound || !g_adapter.initialized) {
        return g_adapter.bound ? 0 : -1;
    }
    g_adapter.backend.ops->stop(g_adapter.backend.ctx);
    g_adapter.initialized = false;
    g_adapter.link_available = false;
    return 0;
}

void virtio_adapter_poll(void *ctx, uint32_t budget) {
    (void)ctx;
    if (!g_adapter.bound || !g_adapter.initialized) {
        return;
    }
    if (budget == 0u) {
        return;
    }
    if (budget > VIRTIO_ADAPTER_POLL_MAX) {
        budget = VIRTIO_ADAPTER_POLL_MAX;
    }
    g_adapter.backend.ops->poll(g_adapter.backend.ctx, budget);
    g_adapter.link_available = g_adapter.backend.ops->link_up(g_adapter.backend.ctx);
}

bool virtio_adapter_is_ready(void *ctx) {
    (void)ctx;
    return g_adapter.bound && g_adapter.discovered &&
           g_adapter.initialized && g_adapter.link_available;
}

int virtio_adapter_tx(netbuf_t *nb) {
    if (nb == NULL) {
        return -1;
    }
    if (!virtio_adapter_is_ready(NULL)) {
        return -1;
    }
    size_t len = netbuf_len(nb);
    if (len == 0u) {
        return -1;
    }
    const uint8_t *data = netbuf_data(nb);
    int rc = g_adapter.backend.ops->tx(g_adapter.backend.ctx, data, len);
    if (rc != 0) {
        return rc;
    }
    g_adapter.tx_frames++;
    return 0;
}

void virtio_adapter_rx(packet_buf_t *pkt) {
    if (pkt == NULL) {
        g_adapter.rx_dropped++;
        return;
    }
    if (!g_adapter.initialized || pkt->data_len == 0u ||
        pkt->data_len > (uint32_t)NETBUF_MAX_SIZE - (uint32_t)NETBUF_DEFAULT_HEADROOM) {
        g_adapter.rx_dropped++;
        packet_unref(pkt);
        return;
    }

    netbuf_t nb;
    netbuf_init(&nb);
    uint8_t *buf = netbuf_put(&nb, (uint16_t)pkt->data_len);
    if (buf == NULL) {
        g_adapter.rx_dropped++;
        packet_unref(pkt);
        return;
    }
    memcpy(buf, pkt->data, pkt->data_len);
    packet_unref(pkt);
    g_adapter.rx_frames++;
    (void)ethernet_rx(&nb);
}

bool virtio_adapter_loopback_available(void) {
    return true;
}

bool virtio_adapter_device_discovered(void) {
    return g_adapter.bound && g_adapter.discovered;
}

bool virtio_adapter_driver_initialized(void) {
    return g_adapter.bound && g_adapter.initialized;
}

bool virtio_adapter_link_available(void) {
    return g_adapter.bound && g_adapter.initialized && g_adapter.link_available;
}

uint64_t virtio_adapter_tx_frames(void) {
    return g_adapter.tx_frames;
}

uint64_t virtio_adapter_rx_frames(void) {
    return g_adapter.rx_frames;
}
