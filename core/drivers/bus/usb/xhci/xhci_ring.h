// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_XHCI_RING_H
#define BHARAT_DRIVER_USB_XHCI_RING_H

/*
 * Bounded xHCI command and transfer ring engine.
 *
 * The ring is a single caller-provided segment of N 16-byte TRBs. Slot N-1 is
 * the permanent Link TRB that wraps back to slot 0 with Toggle Cycle (TC) set.
 * The remaining N-1 slots carry descriptors. Software owns the producer index,
 * producer cycle state (PCS) and per-slot active bitmap.
 *
 * Active descriptors are never overwritten: a slot stays active until the
 * completion path explicitly retires the transfer descriptor that owns it.
 *
 * All multibyte TRB encoding is little-endian. The controller-visible DMA base
 * address is supplied by the caller and is validated independently of the CPU
 * storage pointer.
 */

#include "xhci_trb.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BH_XHCI_RING_COMMAND = 0,
    BH_XHCI_RING_TRANSFER = 1
} bh_xhci_ring_kind_t;

typedef struct {
    bh_xhci_trb_t *trbs;    /* caller-provided array of trb_count TRBs */
    uint8_t *slot_active;   /* caller-provided array of trb_count flags */
    uint64_t dma_base;      /* controller-visible base, 16-byte aligned */
    uint32_t trb_count;     /* 2..BH_XHCI_MAX_RING_TRBS (includes Link TRB) */
    bh_xhci_ring_kind_t kind;
    const bh_xhci_mem_hooks_t *mem;
    void *mem_ctx;
} bh_xhci_ring_config_t;

typedef struct {
    bh_xhci_trb_t *trbs;
    uint8_t *slot_active;
    uint64_t dma_base;
    uint32_t trb_count;
    uint32_t usable;
    uint32_t enqueue_index;
    uint32_t active_count;
    uint8_t producer_cycle;
    bh_xhci_ring_kind_t kind;
    bool initialized;
    const bh_xhci_mem_hooks_t *mem;
    void *mem_ctx;

    /* Observable diagnostics. */
    uint64_t submissions;
    uint64_t retirements;
    uint64_t wraps;
    uint64_t rejected_full;
} bh_xhci_ring_t;

/* One transfer descriptor (single command or one or more chained TRBs). */
typedef struct {
    uint64_t last_trb_dma;
    uint32_t first_index;
    uint32_t trb_count;
    uint8_t first_cycle;
    uint8_t last_cycle;
} bh_xhci_td_t;

typedef struct {
    bh_xhci_ring_t *ring;
    uint32_t start_index;
    uint8_t start_cycle;
    uint32_t count;
    uint64_t wraps_before;
    bool open;
} bh_xhci_td_builder_t;

bh_xhci_status_t bh_xhci_ring_init(bh_xhci_ring_t *ring,
                                   const bh_xhci_ring_config_t *config);

/* Reset the ring to empty, PCS = 1, and rewrite the Link TRB. */
bh_xhci_status_t bh_xhci_ring_reset(bh_xhci_ring_t *ring);

bool bh_xhci_ring_is_empty(const bh_xhci_ring_t *ring);
bool bh_xhci_ring_is_full(const bh_xhci_ring_t *ring);
uint32_t bh_xhci_ring_free_trbs(const bh_xhci_ring_t *ring);
uint64_t bh_xhci_ring_enqueue_dma(const bh_xhci_ring_t *ring);

/*
 * Submit one single-TRB transfer descriptor. The ring overwrites the TRB cycle
 * bit with its current producer cycle before publication. Fails with
 * BH_XHCI_ERR_RING_FULL when no slot is available (backpressure).
 */
bh_xhci_status_t bh_xhci_ring_submit_trb(bh_xhci_ring_t *ring,
                                         const bh_xhci_trb_t *trb,
                                         bh_xhci_td_t *out_td);

/* Begin a multi-TRB descriptor. */
bh_xhci_status_t bh_xhci_td_begin(bh_xhci_td_builder_t *builder,
                                  bh_xhci_ring_t *ring);
bh_xhci_status_t bh_xhci_td_push(bh_xhci_td_builder_t *builder,
                                 const bh_xhci_trb_t *trb);
bh_xhci_status_t bh_xhci_td_commit(bh_xhci_td_builder_t *builder,
                                   bh_xhci_td_t *out_td);
void bh_xhci_td_abort(bh_xhci_td_builder_t *builder);

/*
 * Retire a completed descriptor and free its slots for reuse. Completion
 * ownership must already have been validated by the transaction manager.
 */
bh_xhci_status_t bh_xhci_ring_retire_td(bh_xhci_ring_t *ring,
                                        const bh_xhci_td_t *td);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_XHCI_RING_H */
