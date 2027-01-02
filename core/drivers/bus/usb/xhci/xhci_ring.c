// SPDX-License-Identifier: MIT
#include "xhci_ring.h"

static void ring_zero(void *ptr, size_t len)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

static void ring_mem_publish(bh_xhci_ring_t *ring, uint64_t dma, size_t bytes)
{
    if (ring->mem == NULL) {
        return;
    }
    if (ring->mem->release != NULL) {
        ring->mem->release(ring->mem_ctx);
    }
    if (ring->mem->publish != NULL) {
        ring->mem->publish(ring->mem_ctx, dma, bytes);
    }
}

static bool ring_dma_in_range(const bh_xhci_ring_config_t *config)
{
    uint64_t offset;
    uint64_t bytes;
    if (config->dma_base == 0u) {
        return false;
    }
    if (!bh_xhci_is_aligned(config->dma_base, 16u)) {
        return false;
    }
    bytes = (uint64_t)config->trb_count * (uint64_t)BH_XHCI_TRB_BYTES;
    if (!bh_xhci_range_ok(config->dma_base, (uint32_t)(bytes - 1u)) &&
        bytes > 1u) {
        return false;
    }
    if (config->dma_base > UINT64_MAX - (bytes - 1u)) {
        return false;
    }
    offset = config->dma_base & 0xFFFFu;
    if (offset + bytes > 0x10000u) {
        return false;
    }
    return true;
}

static bh_xhci_status_t ring_write_link(bh_xhci_ring_t *ring, uint8_t cycle)
{
    bh_xhci_link_trb_t link;
    bh_xhci_status_t st;
    uint32_t index = ring->usable;
    uint64_t dma;

    link.segment_pointer = ring->dma_base;
    link.interrupter_target = 0u;
    link.tc = true;
    link.chain = false;
    link.ioc = false;
    st = bh_xhci_trb_encode_link(&link, cycle, &ring->trbs[index]);
    if (st != BH_XHCI_OK) {
        return st;
    }
    ring->slot_active[index] = 0u;
    dma = ring->dma_base + (uint64_t)index * (uint64_t)BH_XHCI_TRB_BYTES;
    ring_mem_publish(ring, dma, BH_XHCI_TRB_BYTES);
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_ring_init(bh_xhci_ring_t *ring,
                                   const bh_xhci_ring_config_t *config)
{
    bh_xhci_status_t st;

    if (ring == NULL || config == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (config->trbs == NULL || config->slot_active == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (config->trb_count < BH_XHCI_MIN_RING_TRBS ||
        config->trb_count > BH_XHCI_MAX_RING_TRBS) {
        return BH_XHCI_ERR_LENGTH;
    }
    if (config->kind != BH_XHCI_RING_COMMAND &&
        config->kind != BH_XHCI_RING_TRANSFER) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (!ring_dma_in_range(config)) {
        return BH_XHCI_ERR_ALIGNMENT;
    }

    ring_zero(ring, sizeof(*ring));
    ring->trbs = config->trbs;
    ring->slot_active = config->slot_active;
    ring->dma_base = config->dma_base;
    ring->trb_count = config->trb_count;
    ring->usable = config->trb_count - 1u;
    ring->enqueue_index = 0u;
    ring->active_count = 0u;
    ring->producer_cycle = 1u;
    ring->kind = config->kind;
    ring->mem = config->mem;
    ring->mem_ctx = config->mem_ctx;

    ring_zero(ring->trbs, (size_t)ring->trb_count * sizeof(bh_xhci_trb_t));
    ring_zero(ring->slot_active, (size_t)ring->trb_count);

    st = ring_write_link(ring, ring->producer_cycle);
    if (st != BH_XHCI_OK) {
        ring_zero(ring, sizeof(*ring));
        return st;
    }
    ring->initialized = true;
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_ring_reset(bh_xhci_ring_t *ring)
{
    bh_xhci_status_t st;

    if (ring == NULL || !ring->initialized) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    ring_zero(ring->trbs, (size_t)ring->trb_count * sizeof(bh_xhci_trb_t));
    ring_zero(ring->slot_active, (size_t)ring->trb_count);
    ring->enqueue_index = 0u;
    ring->active_count = 0u;
    ring->producer_cycle = 1u;
    st = ring_write_link(ring, ring->producer_cycle);
    if (st != BH_XHCI_OK) {
        return st;
    }
    return BH_XHCI_OK;
}

bool bh_xhci_ring_is_empty(const bh_xhci_ring_t *ring)
{
    return ring == NULL || ring->active_count == 0u;
}

bool bh_xhci_ring_is_full(const bh_xhci_ring_t *ring)
{
    if (ring == NULL || !ring->initialized) {
        return true;
    }
    if (ring->active_count >= ring->usable) {
        return true;
    }
    if (ring->enqueue_index < ring->usable &&
        ring->slot_active[ring->enqueue_index] != 0u) {
        return true;
    }
    return false;
}

uint32_t bh_xhci_ring_free_trbs(const bh_xhci_ring_t *ring)
{
    if (ring == NULL || !ring->initialized || ring->active_count >= ring->usable) {
        return 0u;
    }
    return ring->usable - ring->active_count;
}

uint64_t bh_xhci_ring_enqueue_dma(const bh_xhci_ring_t *ring)
{
    if (ring == NULL || !ring->initialized) {
        return 0u;
    }
    return ring->dma_base +
           (uint64_t)ring->enqueue_index * (uint64_t)BH_XHCI_TRB_BYTES;
}

static bool trb_type_allowed(bh_xhci_ring_kind_t kind, uint8_t type)
{
    if (kind == BH_XHCI_RING_COMMAND) {
        switch (type) {
        case BH_XHCI_TRB_ENABLE_SLOT:
        case BH_XHCI_TRB_DISABLE_SLOT:
        case BH_XHCI_TRB_ADDRESS_DEVICE:
        case BH_XHCI_TRB_CONFIGURE_ENDPOINT:
        case BH_XHCI_TRB_EVALUATE_CONTEXT:
        case BH_XHCI_TRB_RESET_ENDPOINT:
        case BH_XHCI_TRB_STOP_ENDPOINT:
        case BH_XHCI_TRB_SET_TR_DEQUEUE:
        case BH_XHCI_TRB_RESET_DEVICE:
        case BH_XHCI_TRB_NO_OP_COMMAND:
            return true;
        default:
            return false;
        }
    }
    switch (type) {
    case BH_XHCI_TRB_NORMAL:
    case BH_XHCI_TRB_SETUP_STAGE:
    case BH_XHCI_TRB_DATA_STAGE:
    case BH_XHCI_TRB_STATUS_STAGE:
    case BH_XHCI_TRB_NO_OP_TRANSFER:
        return true;
    default:
        return false;
    }
}

static bh_xhci_status_t ring_push_one(bh_xhci_ring_t *ring,
                                      const bh_xhci_trb_t *trb,
                                      uint32_t *out_index,
                                      uint8_t *out_cycle,
                                      uint64_t *out_dma)
{
    uint32_t index;
    uint8_t cycle;
    uint64_t dma;
    bh_xhci_status_t st;

    if (ring == NULL || trb == NULL || !ring->initialized) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (!trb_type_allowed(ring->kind, bh_xhci_trb_type(trb))) {
        return BH_XHCI_ERR_TYPE;
    }
    if (bh_xhci_trb_type(trb) == BH_XHCI_TRB_LINK) {
        return BH_XHCI_ERR_TYPE;
    }
    if (bh_xhci_ring_is_full(ring)) {
        ring->rejected_full++;
        return BH_XHCI_ERR_RING_FULL;
    }

    index = ring->enqueue_index;
    cycle = ring->producer_cycle;
    dma = ring->dma_base + (uint64_t)index * (uint64_t)BH_XHCI_TRB_BYTES;

    for (size_t i = 0u; i < BH_XHCI_TRB_BYTES; i++) {
        ring->trbs[index].bytes[i] = trb->bytes[i];
    }
    bh_xhci_trb_set_cycle(&ring->trbs[index], cycle);
    ring->slot_active[index] = 1u;
    ring->active_count++;
    ring->submissions++;
    ring_mem_publish(ring, dma, BH_XHCI_TRB_BYTES);

    if (out_index != NULL) {
        *out_index = index;
    }
    if (out_cycle != NULL) {
        *out_cycle = cycle;
    }
    if (out_dma != NULL) {
        *out_dma = dma;
    }

    ring->enqueue_index++;
    if (ring->enqueue_index >= ring->usable) {
        st = ring_write_link(ring, ring->producer_cycle);
        if (st != BH_XHCI_OK) {
            return st;
        }
        ring->producer_cycle ^= 1u;
        ring->enqueue_index = 0u;
        ring->wraps++;
    }
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_ring_submit_trb(bh_xhci_ring_t *ring,
                                         const bh_xhci_trb_t *trb,
                                         bh_xhci_td_t *out_td)
{
    uint32_t index;
    uint8_t cycle;
    uint64_t dma;
    bh_xhci_status_t st;

    st = ring_push_one(ring, trb, &index, &cycle, &dma);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (out_td != NULL) {
        out_td->last_trb_dma = dma;
        out_td->first_index = index;
        out_td->trb_count = 1u;
        out_td->first_cycle = cycle;
        out_td->last_cycle = cycle;
    }
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_td_begin(bh_xhci_td_builder_t *builder,
                                  bh_xhci_ring_t *ring)
{
    if (builder == NULL || ring == NULL || !ring->initialized) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    ring_zero(builder, sizeof(*builder));
    builder->ring = ring;
    builder->start_index = ring->enqueue_index;
    builder->start_cycle = ring->producer_cycle;
    builder->count = 0u;
    builder->wraps_before = ring->wraps;
    builder->open = true;
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_td_push(bh_xhci_td_builder_t *builder,
                                 const bh_xhci_trb_t *trb)
{
    bh_xhci_status_t st;
    if (builder == NULL || !builder->open || builder->ring == NULL) {
        return BH_XHCI_ERR_BAD_STATE;
    }
    st = ring_push_one(builder->ring, trb, NULL, NULL, NULL);
    if (st != BH_XHCI_OK) {
        return st;
    }
    builder->count++;
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_td_commit(bh_xhci_td_builder_t *builder,
                                   bh_xhci_td_t *out_td)
{
    bh_xhci_ring_t *ring;
    uint32_t last_index;
    uint8_t last_cycle;
    uint64_t dma;

    if (builder == NULL || !builder->open || builder->ring == NULL ||
        builder->count == 0u || out_td == NULL) {
        return BH_XHCI_ERR_BAD_STATE;
    }
    ring = builder->ring;
    last_index = (builder->start_index + builder->count - 1u) % ring->usable;
    dma = ring->dma_base + (uint64_t)last_index * (uint64_t)BH_XHCI_TRB_BYTES;
    last_cycle = bh_xhci_trb_cycle(&ring->trbs[last_index]);

    out_td->last_trb_dma = dma;
    out_td->first_index = builder->start_index;
    out_td->trb_count = builder->count;
    out_td->first_cycle = builder->start_cycle;
    out_td->last_cycle = last_cycle;
    builder->open = false;
    return BH_XHCI_OK;
}

void bh_xhci_td_abort(bh_xhci_td_builder_t *builder)
{
    bh_xhci_ring_t *ring;
    uint32_t len;

    if (builder == NULL || !builder->open || builder->ring == NULL) {
        return;
    }
    ring = builder->ring;
    len = builder->count;
    for (uint32_t i = 0u; i < len; i++) {
        uint32_t idx = (builder->start_index + i) % ring->usable;
        if (ring->slot_active[idx] != 0u) {
            ring->slot_active[idx] = 0u;
            if (ring->active_count > 0u) {
                ring->active_count--;
            }
        }
    }
    ring->enqueue_index = builder->start_index;
    ring->producer_cycle = builder->start_cycle;
    ring->wraps = builder->wraps_before;
    (void)ring_write_link(
        ring, (ring->wraps == 0u) ? ring->producer_cycle
                                  : (uint8_t)(ring->producer_cycle ^ 1u));
    builder->open = false;
}

bh_xhci_status_t bh_xhci_ring_retire_td(bh_xhci_ring_t *ring,
                                        const bh_xhci_td_t *td)
{
    uint32_t last_index;
    uint64_t dma;

    if (ring == NULL || td == NULL || !ring->initialized) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (td->trb_count == 0u || td->trb_count > ring->usable ||
        td->first_index >= ring->usable) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    last_index = (td->first_index + td->trb_count - 1u) % ring->usable;
    dma = ring->dma_base + (uint64_t)last_index * (uint64_t)BH_XHCI_TRB_BYTES;
    if (dma != td->last_trb_dma) {
        return BH_XHCI_ERR_STALE;
    }
    if (ring->slot_active[last_index] == 0u) {
        return BH_XHCI_ERR_STALE;
    }
    if (bh_xhci_trb_cycle(&ring->trbs[last_index]) != td->last_cycle) {
        return BH_XHCI_ERR_STALE;
    }
    for (uint32_t i = 0u; i < td->trb_count; i++) {
        uint32_t idx = (td->first_index + i) % ring->usable;
        if (ring->slot_active[idx] == 0u) {
            return BH_XHCI_ERR_STALE;
        }
    }
    for (uint32_t i = 0u; i < td->trb_count; i++) {
        uint32_t idx = (td->first_index + i) % ring->usable;
        ring->slot_active[idx] = 0u;
        if (ring->active_count > 0u) {
            ring->active_count--;
        }
    }
    ring->retirements++;
    return BH_XHCI_OK;
}
