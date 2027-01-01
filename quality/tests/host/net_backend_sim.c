/* SPDX-License-Identifier: MIT */
#include "net_backend_sim.h"

#include <bharat/packet/packet.h>
#include <stdlib.h>
#include <string.h>

static net_backend_sim_t *g_sim = NULL;

static int sim_probe(void *ctx) {
    (void)ctx;
    if (!g_sim) return -1;
    return 0;
}

static int sim_start(void *ctx) {
    (void)ctx;
    if (!g_sim) return -1;
    if (g_sim->fault == NET_BACKEND_SIM_FAULT_LINK_LOSS) {
        /* link stays down but start succeeds */
    }
    return 0;
}

static void sim_stop(void *ctx) {
    (void)ctx;
}

static int sim_tx(void *ctx, const uint8_t *frame, size_t len) {
    (void)ctx;
    if (!g_sim || frame == NULL || len == 0) return -1;
    if (g_sim->fault == NET_BACKEND_SIM_FAULT_BUSY && g_sim->busy_count > 0) {
        g_sim->busy_count--;
        return -1; /* temporarily busy */
    }
    if (g_sim->fault == NET_BACKEND_SIM_FAULT_BACKPRESSURE) {
        return -1; /* backpressure */
    }
    if (g_sim->fault == NET_BACKEND_SIM_FAULT_LINK_LOSS) {
        return -1; /* no link */
    }
    if (g_sim->fault == NET_BACKEND_SIM_FAULT_RESET) {
        return -1; /* reset in progress */
    }
    /* acceptance ambiguous? no - clear accept */
    g_sim->tx_accepted++;
    /* completion may be deferred to poll; record pending */
    g_sim->last_completion_gen = g_sim->reset_generation;
    g_sim->last_completion_len = (uint32_t)len;
    g_sim->last_completion_ok = true;
    return 0;
}

static void sim_set_rx(void *ctx, netstack_backend_rx_fn rx, void *rx_ctx) {
    (void)ctx; (void)rx; (void)rx_ctx;
    /* adapter stores callback internally; nothing to do here */
}

static void sim_poll(void *ctx, uint32_t budget) {
    (void)ctx;
    if (!g_sim || budget == 0) return;
    /* process at most one completion per poll for determinism */
    if (g_sim->tx_accepted > g_sim->tx_completed) {
        if (g_sim->fault == NET_BACKEND_SIM_FAULT_FAILED_COMPLETION) {
            g_sim->failed_tx++;
            g_sim->last_completion_ok = false;
            /* do not advance completed count */
            return;
        }
        if (g_sim->fault == NET_BACKEND_SIM_FAULT_INVALID_COMPLETION) {
            /* invalid metadata: reject, do not complete */
            g_sim->failed_tx++;
            g_sim->last_completion_ok = false;
            return;
        }
        if (g_sim->fault == NET_BACKEND_SIM_FAULT_STALE_COMPLETION) {
            /* completion belongs to previous generation */
            if (g_sim->last_completion_gen != g_sim->reset_generation) {
                g_sim->stale_rejected++;
                g_sim->last_completion_ok = false;
                /* advance accepted? no, keep pending */
                return;
            }
        }
        g_sim->tx_completed++;
        g_sim->completed_tx++;
        g_sim->last_completion_ok = true;
    }
}

static bool sim_link_up(void *ctx) {
    (void)ctx;
    if (!g_sim) return false;
    if (g_sim->fault == NET_BACKEND_SIM_FAULT_LINK_LOSS) return false;
    if (g_sim->fault == NET_BACKEND_SIM_FAULT_RESET) return false;
    return true;
}

static const netstack_backend_ops_t g_ops = {
    .probe   = sim_probe,
    .start   = sim_start,
    .stop    = sim_stop,
    .tx      = sim_tx,
    .poll    = sim_poll,
    .set_rx  = sim_set_rx,
    .link_up = sim_link_up,
};

const netstack_backend_ops_t *net_backend_sim_ops(void) {
    return &g_ops;
}

void net_backend_sim_init(net_backend_sim_t *s, net_backend_sim_mode_t mode) {
    if (!s) return;
    memset(s, 0, sizeof(*s));
    s->mode = mode;
    s->checksum_policy_enabled = true;
    g_sim = s;
}

void net_backend_sim_set_fault(net_backend_sim_t *s, net_backend_sim_fault_t fault) {
    if (!s) return;
    s->fault = fault;
    if (fault == NET_BACKEND_SIM_FAULT_BUSY) {
        if (s->busy_count == 0) s->busy_count = 3;
    }
}

void net_backend_sim_clear_fault(net_backend_sim_t *s) {
    if (!s) return;
    s->fault = NET_BACKEND_SIM_FAULT_NONE;
    s->busy_count = 0;
}

int net_backend_sim_bind_start(net_backend_sim_t *s) {
    if (!s) return -1;
    g_sim = s;
    netstack_backend_t be = { .ctx = s, .ops = net_backend_sim_ops() };
    if (virtio_adapter_bind(&be) != 0) return -1;
    if (virtio_adapter_init() != 0) return -1;
    return 0;
}

void net_backend_sim_unbind(net_backend_sim_t *s) {
    (void)s;
    virtio_adapter_unbind();
    g_sim = NULL;
}

int net_backend_sim_inject_rx(net_backend_sim_t *s, const uint8_t *frame, size_t len,
                             uint16_t checksum_meta, bool checksum_meta_valid) {
    if (!s || !frame || len == 0) return -1;
    s->rx_checksum_meta = checksum_meta;
    s->rx_checksum_meta_valid = checksum_meta_valid;
    s->rx_frames_injected++;
    /* deliver via adapter rx path (software verifies); use pooled packet for ownership */
    packet_buf_t *pkt = packet_alloc();
    if (!pkt) return -1;
    pkt->data = (uint8_t *)frame;
    pkt->data_len = (uint32_t)len;
    virtio_adapter_rx(pkt);
    return 0;
}

int net_backend_sim_tx(net_backend_sim_t *s, const uint8_t *frame, size_t len) {
    if (!s || !frame || len == 0) return -1;
    g_sim = s;
    netbuf_t nb;
    netbuf_init(&nb);
    uint8_t *buf = netbuf_put(&nb, (uint16_t)len);
    if (!buf) return -1;
    memcpy(buf, frame, len);
    return virtio_adapter_tx(&nb);
}

void net_backend_sim_poll(net_backend_sim_t *s, uint32_t budget) {
    if (!s) return;
    g_sim = s;
    virtio_adapter_poll(NULL, budget);
    /* also drive sim completion */
    sim_poll(s, budget);
}

void net_backend_sim_reset(net_backend_sim_t *s) {
    if (!s) return;
    /* unbind and rebind to simulate reset */
    s->reset_generation++;
    virtio_adapter_stop();
    /* mark reset fault during transition */
    net_backend_sim_fault_t prev = s->fault;
    s->fault = NET_BACKEND_SIM_FAULT_RESET;
    /* keep pending completions so stale completion detection can reject them */
    virtio_adapter_start();
    s->fault = prev;
}

bool net_backend_sim_link_up(net_backend_sim_t *s) {
    if (!s) return false;
    g_sim = s;
    if (s->fault == NET_BACKEND_SIM_FAULT_LINK_LOSS || s->fault == NET_BACKEND_SIM_FAULT_RESET) return false;
    return virtio_adapter_link_available();
}