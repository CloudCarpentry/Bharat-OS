// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_XHCI_SIM_H
#define BHARAT_DRIVER_USB_XHCI_SIM_H

/*
 * Deterministic host-only simulated xHCI controller.
 *
 * The model consumes real caller-provided command and transfer rings, writes
 * real event TRBs into a caller-provided event ring, and models command
 * completion, transfer completion, wraparound, cycle transitions, short
 * transfers, stalls, controller errors, delayed completions, duplicate
 * completions, invalid completion addresses, controller reset, device
 * disconnect and cancellation.
 *
 * It never touches hardware, allocates memory or sleeps. Software time is
 * provided by bh_xhci_sim_advance_ns().
 */

#include "xhci_event.h"
#include "xhci_ring.h"
#include "xhci_transfer.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BH_XHCI_SIM_MAX_SLOTS 32u
#define BH_XHCI_SIM_MAX_ENDPOINTS 16u
#define BH_XHCI_SIM_MAX_PENDING 32u
#define BH_XHCI_SIM_MAX_SCRIPT 16u

typedef struct {
    uint8_t completion_code; /* 0 = automatic (success unless state error) */
    uint32_t completion_parameter;
    uint64_t delay_ns;
    bool duplicate;
    bool corrupt_address;
    bool corrupt_code;
    bool unknown_event_type;
} bh_xhci_sim_command_result_t;

typedef struct {
    uint8_t completion_code; /* 0 = automatic SUCCESS */
    uint32_t residual;       /* transfer length residual bytes */
    uint64_t delay_ns;
    bool duplicate;
    bool corrupt_address;
    bool corrupt_code;
    bool unknown_event_type;
    bool corrupt_slot;
    bool corrupt_endpoint;
} bh_xhci_sim_transfer_result_t;

typedef struct {
    bool valid;
    bool is_command;
    uint8_t slot_id;
    uint8_t endpoint_id;
    uint8_t completion_code;
    bool duplicate;
    bool corrupt_address;
    bool corrupt_code;
    bool unknown_event_type;
    bool corrupt_slot;
    bool corrupt_endpoint;
    uint32_t transfer_length;
    uint32_t completion_parameter;
    uint64_t trb_pointer;
    uint64_t ready_ns;
} bh_xhci_sim_pending_t;

typedef struct {
    bool in_use;
    uint8_t slot_id;
    uint8_t endpoint_id;
    bh_xhci_ring_t *ring;
    uint32_t dequeue_index;
    uint8_t ccs;
    bool stopped;
    bool halted;
    bh_xhci_sim_transfer_result_t script[BH_XHCI_SIM_MAX_SCRIPT];
    uint32_t script_head;
    uint32_t script_count;
} bh_xhci_sim_ep_t;

typedef struct {
    bh_xhci_ring_t *command_ring;
    bh_xhci_event_ring_t *event_ring;
    uint64_t now_ns;
} bh_xhci_sim_config_t;

typedef struct {
    bh_xhci_ring_t *command_ring;
    bh_xhci_event_ring_t *event_ring;
    uint32_t cmd_dequeue_index;
    uint8_t cmd_ccs;

    uint32_t ev_segment_index;
    uint32_t ev_trb_index;
    uint8_t ev_cycle;

    uint64_t now_ns;
    uint64_t generation;
    uint8_t next_slot_id;
    uint8_t slot_state[BH_XHCI_SIM_MAX_SLOTS + 1u]; /* 0 free, 1 enabled, 2 addressed, 3 configured */

    bh_xhci_sim_ep_t eps[BH_XHCI_SIM_MAX_ENDPOINTS];
    bh_xhci_sim_pending_t pending[BH_XHCI_SIM_MAX_PENDING];

    bh_xhci_sim_command_result_t cmd_script[BH_XHCI_SIM_MAX_SCRIPT];
    uint32_t cmd_script_head;
    uint32_t cmd_script_count;

    /* Observable diagnostics. */
    uint64_t commands_processed;
    uint64_t transfers_processed;
    uint64_t events_written;
    uint64_t events_dropped;
    uint64_t resets;
    uint64_t disconnects;
} bh_xhci_sim_t;

bh_xhci_status_t bh_xhci_sim_init(bh_xhci_sim_t *sim,
                                  const bh_xhci_sim_config_t *config);

bh_xhci_status_t bh_xhci_sim_attach_command_ring(bh_xhci_sim_t *sim,
                                                 bh_xhci_ring_t *ring);
bh_xhci_status_t bh_xhci_sim_attach_transfer_ring(bh_xhci_sim_t *sim,
                                                  uint8_t slot_id,
                                                  uint8_t endpoint_id,
                                                  bh_xhci_ring_t *ring);

bh_xhci_status_t bh_xhci_sim_push_command_result(
    bh_xhci_sim_t *sim, const bh_xhci_sim_command_result_t *result);
bh_xhci_status_t bh_xhci_sim_push_transfer_result(
    bh_xhci_sim_t *sim, uint8_t slot_id, uint8_t endpoint_id,
    const bh_xhci_sim_transfer_result_t *result);

/* Ring the command doorbell: consume available commands, bounded. */
bh_xhci_status_t bh_xhci_sim_ring_command(bh_xhci_sim_t *sim);

/* Ring an endpoint doorbell: consume available transfer descriptors. */
bh_xhci_status_t bh_xhci_sim_ring_transfer(bh_xhci_sim_t *sim,
                                           uint8_t slot_id,
                                           uint8_t endpoint_id);

/* Advance the simulated clock and emit due delayed completions. */
bh_xhci_status_t bh_xhci_sim_advance_ns(bh_xhci_sim_t *sim, uint64_t delta_ns);

/* Mark a slot disconnected and emit a Port Status Change Event. */
bh_xhci_status_t bh_xhci_sim_disconnect(bh_xhci_sim_t *sim, uint8_t slot_id,
                                        uint8_t port_id);

/* Controller reset: bump generation, drop pending work and rewind rings. */
bh_xhci_status_t bh_xhci_sim_controller_reset(bh_xhci_sim_t *sim);

uint64_t bh_xhci_sim_generation(const bh_xhci_sim_t *sim);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_XHCI_SIM_H */
