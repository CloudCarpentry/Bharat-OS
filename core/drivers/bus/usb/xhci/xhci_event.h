// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_XHCI_EVENT_H
#define BHARAT_DRIVER_USB_XHCI_EVENT_H

/*
 * xHCI Event Ring consumer with multi-segment Event Ring Segment Table (ERST)
 * support, bounded polling and explicit event decoding.
 *
 * The event ring is controller-producer / software-consumer. Software tracks a
 * dequeue pointer and Consumer Cycle State (CCS, initial value 1). Events are
 * valid while the TRB cycle bit equals CCS. When the dequeue pointer wraps from
 * the last segment to the first, CCS toggles.
 *
 * Malformed and unknown events are consumed (so the ring cannot stall) but are
 * reported with a non-OK decode_status and counted for rejection. Stale
 * (wrong cycle) events are not consumed. Duplicate completion ownership is
 * enforced by the transaction manager, which matches events against active
 * transactions rather than trusting event addresses alone.
 */

#include "xhci_trb.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint64_t dma_base;      /* segment base, 64-byte aligned */
    bh_xhci_trb_t *storage; /* caller-provided TRB array */
    uint32_t trb_count;     /* 16..4096 TRBs, no 64 KiB crossing */
} bh_xhci_event_segment_t;

typedef struct {
    bh_xhci_event_segment_t *segments;
    uint32_t segment_count; /* 1..BH_XHCI_MAX_EVENT_SEGMENTS */
    const bh_xhci_mem_hooks_t *mem;
    void *mem_ctx;
} bh_xhci_event_ring_config_t;

typedef enum {
    BH_XHCI_EVENT_UNKNOWN = 0,
    BH_XHCI_EVENT_COMMAND_COMPLETION = 1,
    BH_XHCI_EVENT_TRANSFER = 2,
    BH_XHCI_EVENT_PORT_STATUS_CHANGE = 3
} bh_xhci_event_kind_t;

typedef struct {
    bh_xhci_event_kind_t kind;
    uint8_t trb_type;
    uint8_t cycle;
    bh_xhci_status_t decode_status;
    union {
        bh_xhci_command_completion_event_t command;
        bh_xhci_transfer_event_t transfer;
        bh_xhci_port_status_change_event_t port;
    } u;
} bh_xhci_event_t;

typedef struct {
    bh_xhci_event_segment_t *segments;
    uint32_t segment_count;
    uint32_t dequeue_segment;
    uint32_t dequeue_index;
    uint8_t consumer_cycle;
    bool initialized;
    const bh_xhci_mem_hooks_t *mem;
    void *mem_ctx;

    /* Observable diagnostics. */
    uint64_t events_consumed;
    uint64_t events_rejected;
    uint64_t events_malformed;
    uint64_t events_unknown;
    uint64_t wraps;
} bh_xhci_event_ring_t;

bh_xhci_status_t bh_xhci_event_ring_init(bh_xhci_event_ring_t *ring,
                                         const bh_xhci_event_ring_config_t *config);

/* Rewind consumer state and clear all event TRBs. */
bh_xhci_status_t bh_xhci_event_ring_reset(bh_xhci_event_ring_t *ring);

/*
 * Consume up to max_events valid-cycle events. Stops early when an event TRB
 * has a cycle bit different from the consumer cycle state.
 * Every consumed slot produces one entry in `out`, even when malformed or
 * unknown; callers must check `decode_status == BH_XHCI_OK`.
 */
bh_xhci_status_t bh_xhci_event_ring_poll(bh_xhci_event_ring_t *ring,
                                         uint32_t max_events,
                                         bh_xhci_event_t *out,
                                         uint32_t *out_count);

uint64_t bh_xhci_event_ring_dequeue_pointer(const bh_xhci_event_ring_t *ring);
uint8_t bh_xhci_event_ring_cycle(const bh_xhci_event_ring_t *ring);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_XHCI_EVENT_H */
