/* SPDX-License-Identifier: MIT
 * Host-only simulated network backend for BH-NET-P0-010A2 qualification.
 *
 * Implements netstack_backend_ops_t with deterministic fault injection.
 * Software-only networking remains the authoritative correctness baseline.
 */
#ifndef NET_BACKEND_SIM_H
#define NET_BACKEND_SIM_H

#include "driver_virtio_adapter.h"
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef enum {
    NET_BACKEND_SIM_MODE_SOFTWARE_ONLY = 0,   /* no offload */
    NET_BACKEND_SIM_MODE_CHECKSUM_SUPPORTED,   /* checksum offload available */
    NET_BACKEND_SIM_MODE_CHECKSUM_UNSUPPORTED, /* advertised but unsupported */
} net_backend_sim_mode_t;

typedef enum {
    NET_BACKEND_SIM_FAULT_NONE = 0,
    NET_BACKEND_SIM_FAULT_BUSY,               /* backend temporarily busy */
    NET_BACKEND_SIM_FAULT_BACKPRESSURE,       /* TX backpressure */
    NET_BACKEND_SIM_FAULT_RESET,              /* device reset */
    NET_BACKEND_SIM_FAULT_LINK_LOSS,          /* link down */
    NET_BACKEND_SIM_FAULT_FAILED_COMPLETION,  /* TX accepted but completion fails */
    NET_BACKEND_SIM_FAULT_INVALID_COMPLETION, /* bad completion metadata */
    NET_BACKEND_SIM_FAULT_STALE_COMPLETION,   /* completion after reset */
} net_backend_sim_fault_t;

typedef struct {
    net_backend_sim_mode_t mode;
    net_backend_sim_fault_t fault;
    bool checksum_policy_enabled; /* product policy may disable offload */
    uint32_t busy_count;          /* remaining busy responses */
    uint32_t reset_generation;   /* incremented on reset */
    uint32_t completed_tx;       /* successful completions */
    uint32_t failed_tx;          /* failed completions */
    uint32_t stale_rejected;     /* stale completions rejected */
    uint32_t rx_frames_injected;
    /* ownership tracking */
    uint32_t tx_accepted;
    uint32_t tx_completed;
    /* last injected RX frame checksum metadata (untrusted) */
    uint16_t rx_checksum_meta;
    bool rx_checksum_meta_valid;
    /* completion metadata for last TX */
    uint32_t last_completion_gen;
    uint32_t last_completion_len;
    bool last_completion_ok;
} net_backend_sim_t;

void net_backend_sim_init(net_backend_sim_t *s, net_backend_sim_mode_t mode);
void net_backend_sim_set_fault(net_backend_sim_t *s, net_backend_sim_fault_t fault);
void net_backend_sim_clear_fault(net_backend_sim_t *s);
/* bind to adapter and start */
int  net_backend_sim_bind_start(net_backend_sim_t *s);
void net_backend_sim_unbind(net_backend_sim_t *s);
/* inject a received frame (software verifies checksums) */
int  net_backend_sim_inject_rx(net_backend_sim_t *s, const uint8_t *frame, size_t len,
                               uint16_t checksum_meta, bool checksum_meta_valid);
/* transmit; returns 0 on acceptance */
int  net_backend_sim_tx(net_backend_sim_t *s, const uint8_t *frame, size_t len);
/* poll completions */
void net_backend_sim_poll(net_backend_sim_t *s, uint32_t budget);
/* reset device */
void net_backend_sim_reset(net_backend_sim_t *s);
/* link state */
bool net_backend_sim_link_up(net_backend_sim_t *s);

/* expose backend ops for adapter binding */
const netstack_backend_ops_t *net_backend_sim_ops(void);

#endif /* NET_BACKEND_SIM_H */