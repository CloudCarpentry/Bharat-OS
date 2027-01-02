// SPDX-License-Identifier: MIT
#include "xhci_event.h"

static void event_zero(void *ptr, size_t len)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

static void event_mem_consume(bh_xhci_event_ring_t *ring, uint64_t dma)
{
    if (ring->mem == NULL) {
        return;
    }
    if (ring->mem->consume != NULL) {
        ring->mem->consume(ring->mem_ctx, dma, BH_XHCI_TRB_BYTES);
    }
    if (ring->mem->acquire != NULL) {
        ring->mem->acquire(ring->mem_ctx);
    }
}

static bh_xhci_status_t validate_segment(const bh_xhci_event_segment_t *seg)
{
    bh_xhci_erst_entry_t entry;
    uint8_t wire[16];
    bh_xhci_status_t st;

    if (seg == NULL || seg->storage == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    entry.segment_base = seg->dma_base;
    entry.trb_count = (uint16_t)seg->trb_count;
    if (seg->trb_count > 0xFFFFu) {
        return BH_XHCI_ERR_LENGTH;
    }
    st = bh_xhci_erst_entry_encode(&entry, wire);
    return st;
}

bh_xhci_status_t bh_xhci_event_ring_init(bh_xhci_event_ring_t *ring,
                                         const bh_xhci_event_ring_config_t *config)
{
    bh_xhci_status_t st;

    if (ring == NULL || config == NULL || config->segments == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (config->segment_count == 0u ||
        config->segment_count > BH_XHCI_MAX_EVENT_SEGMENTS) {
        return BH_XHCI_ERR_LENGTH;
    }
    for (uint32_t i = 0u; i < config->segment_count; i++) {
        st = validate_segment(&config->segments[i]);
        if (st != BH_XHCI_OK) {
            return st;
        }
    }

    event_zero(ring, sizeof(*ring));
    ring->segments = config->segments;
    ring->segment_count = config->segment_count;
    ring->dequeue_segment = 0u;
    ring->dequeue_index = 0u;
    ring->consumer_cycle = 1u;
    ring->mem = config->mem;
    ring->mem_ctx = config->mem_ctx;
    for (uint32_t i = 0u; i < config->segment_count; i++) {
        event_zero(ring->segments[i].storage,
                   (size_t)ring->segments[i].trb_count * sizeof(bh_xhci_trb_t));
    }
    ring->initialized = true;
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_event_ring_reset(bh_xhci_event_ring_t *ring)
{
    if (ring == NULL || !ring->initialized) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    ring->dequeue_segment = 0u;
    ring->dequeue_index = 0u;
    ring->consumer_cycle = 1u;
    for (uint32_t i = 0u; i < ring->segment_count; i++) {
        event_zero(ring->segments[i].storage,
                   (size_t)ring->segments[i].trb_count * sizeof(bh_xhci_trb_t));
    }
    return BH_XHCI_OK;
}

static void event_advance(bh_xhci_event_ring_t *ring)
{
    bh_xhci_event_segment_t *seg = &ring->segments[ring->dequeue_segment];
    ring->dequeue_index++;
    if (ring->dequeue_index >= seg->trb_count) {
        ring->dequeue_index = 0u;
        ring->dequeue_segment++;
        if (ring->dequeue_segment >= ring->segment_count) {
            ring->dequeue_segment = 0u;
            ring->consumer_cycle ^= 1u;
            ring->wraps++;
        }
    }
}

bh_xhci_status_t bh_xhci_event_ring_poll(bh_xhci_event_ring_t *ring,
                                         uint32_t max_events,
                                         bh_xhci_event_t *out,
                                         uint32_t *out_count)
{
    uint32_t count = 0u;

    if (ring == NULL || out_count == NULL || !ring->initialized) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (max_events > 0u && out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    *out_count = 0u;

    while (count < max_events) {
        bh_xhci_event_segment_t *seg = &ring->segments[ring->dequeue_segment];
        bh_xhci_trb_t trb;
        uint64_t dma;
        uint8_t type;
        bh_xhci_event_t ev;

        if (ring->dequeue_index >= seg->trb_count) {
            event_advance(ring);
            continue;
        }
        dma = seg->dma_base +
              (uint64_t)ring->dequeue_index * (uint64_t)BH_XHCI_TRB_BYTES;
        event_mem_consume(ring, dma);
        trb = seg->storage[ring->dequeue_index];
        if (bh_xhci_trb_cycle(&trb) != ring->consumer_cycle) {
            break;
        }

        event_zero(&ev, sizeof(ev));
        ev.cycle = ring->consumer_cycle;
        ev.trb_type = bh_xhci_trb_type(&trb);
        type = ev.trb_type;

        switch (type) {
        case BH_XHCI_TRB_TRANSFER_EVENT:
            ev.kind = BH_XHCI_EVENT_TRANSFER;
            ev.decode_status = bh_xhci_trb_decode_transfer_event(&trb, &ev.u.transfer);
            break;
        case BH_XHCI_TRB_COMMAND_COMPLETION_EVENT:
            ev.kind = BH_XHCI_EVENT_COMMAND_COMPLETION;
            ev.decode_status = bh_xhci_trb_decode_command_completion_event(
                &trb, &ev.u.command);
            break;
        case BH_XHCI_TRB_PORT_STATUS_CHANGE_EVENT:
            ev.kind = BH_XHCI_EVENT_PORT_STATUS_CHANGE;
            ev.decode_status = bh_xhci_trb_decode_port_status_change_event(
                &trb, &ev.u.port);
            break;
        default:
            ev.kind = BH_XHCI_EVENT_UNKNOWN;
            ev.decode_status = BH_XHCI_ERR_UNSUPPORTED;
            ring->events_unknown++;
            ring->events_rejected++;
            break;
        }

        if (ev.kind != BH_XHCI_EVENT_UNKNOWN && ev.decode_status != BH_XHCI_OK) {
            ring->events_malformed++;
            ring->events_rejected++;
        }

        event_advance(ring);
        ring->events_consumed++;
        out[count] = ev;
        count++;
    }

    *out_count = count;
    return BH_XHCI_OK;
}

uint64_t bh_xhci_event_ring_dequeue_pointer(const bh_xhci_event_ring_t *ring)
{
    if (ring == NULL || !ring->initialized || ring->segment_count == 0u) {
        return 0u;
    }
    {
        const bh_xhci_event_segment_t *seg =
            &ring->segments[ring->dequeue_segment];
        return seg->dma_base +
               (uint64_t)ring->dequeue_index * (uint64_t)BH_XHCI_TRB_BYTES;
    }
}

uint8_t bh_xhci_event_ring_cycle(const bh_xhci_event_ring_t *ring)
{
    if (ring == NULL || !ring->initialized) {
        return 0u;
    }
    return ring->consumer_cycle;
}
