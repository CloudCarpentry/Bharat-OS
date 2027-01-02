// SPDX-License-Identifier: MIT
#include "xhci_sim.h"

typedef struct {
    uint32_t index;
    uint8_t ccs;
} sim_pos_t;

static void sim_zero(void *ptr, size_t len)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

static uint8_t script_pop_transfer(bh_xhci_sim_ep_t *ep,
                                   bh_xhci_sim_transfer_result_t *out)
{
    if (ep->script_count == 0u) {
        sim_zero(out, sizeof(*out));
        return 0u;
    }
    *out = ep->script[ep->script_head];
    ep->script_head = (ep->script_head + 1u) % BH_XHCI_SIM_MAX_SCRIPT;
    ep->script_count--;
    return 1u;
}

static uint8_t script_pop_command(bh_xhci_sim_t *sim,
                                  bh_xhci_sim_command_result_t *out)
{
    if (sim->cmd_script_count == 0u) {
        sim_zero(out, sizeof(*out));
        return 0u;
    }
    *out = sim->cmd_script[sim->cmd_script_head];
    sim->cmd_script_head = (sim->cmd_script_head + 1u) % BH_XHCI_SIM_MAX_SCRIPT;
    sim->cmd_script_count--;
    return 1u;
}

static uint64_t event_capacity(const bh_xhci_event_ring_t *ring)
{
    uint64_t total = 0u;
    for (uint32_t i = 0u; i < ring->segment_count; i++) {
        total += (uint64_t)ring->segments[i].trb_count;
    }
    return total;
}

static bool sim_event_space(const bh_xhci_sim_t *sim, uint32_t needed)
{
    uint64_t total;
    uint64_t in_flight;

    if (sim->event_ring == NULL || !sim->event_ring->initialized) {
        return false;
    }
    total = event_capacity(sim->event_ring);
    if (sim->events_written < sim->event_ring->events_consumed) {
        return false;
    }
    in_flight = sim->events_written - sim->event_ring->events_consumed;
    if (in_flight > total) {
        return false;
    }
    return (total - in_flight) >= (uint64_t)needed;
}

static void sim_event_emit_bytes(bh_xhci_sim_t *sim, uint8_t bytes[16])
{
    bh_xhci_event_segment_t *seg;
    uint32_t offset;
    uint32_t control;
    uint64_t dma;

    seg = &sim->event_ring->segments[sim->ev_segment_index];
    offset = sim->ev_trb_index;
    control = bh_xhci_read_le32(bytes + 12u);
    control &= ~1u;
    control |= (uint32_t)(sim->ev_cycle & 1u);
    bh_xhci_write_le32(bytes + 12u, control);

    dma = seg->dma_base + (uint64_t)offset * (uint64_t)BH_XHCI_TRB_BYTES;
    if (sim->event_ring->mem != NULL &&
        sim->event_ring->mem->release != NULL) {
        sim->event_ring->mem->release(sim->event_ring->mem_ctx);
    }
    for (size_t i = 0u; i < BH_XHCI_TRB_BYTES; i++) {
        seg->storage[offset].bytes[i] = bytes[i];
    }
    if (sim->event_ring->mem != NULL &&
        sim->event_ring->mem->publish != NULL) {
        sim->event_ring->mem->publish(sim->event_ring->mem_ctx, dma,
                                      BH_XHCI_TRB_BYTES);
    }
    sim->events_written++;

    sim->ev_trb_index++;
    if (sim->ev_trb_index >= seg->trb_count) {
        sim->ev_trb_index = 0u;
        sim->ev_segment_index++;
        if (sim->ev_segment_index >= sim->event_ring->segment_count) {
            sim->ev_segment_index = 0u;
            sim->ev_cycle ^= 1u;
        }
    }
}

static void build_transfer_event(uint8_t out[16], uint64_t pointer,
                                 uint32_t residual, uint8_t code,
                                 uint8_t slot_id, uint8_t endpoint_id,
                                 bool event_data, bool unknown_type)
{
    uint32_t control;
    sim_zero(out, 16u);
    bh_xhci_write_le64(out, pointer);
    bh_xhci_write_le32(out + 8u,
                       (residual & 0xFFFFFFu) | ((uint32_t)code << 24u));
    control = (unknown_type ? (0x3Fu << 10u)
                            : ((uint32_t)BH_XHCI_TRB_TRANSFER_EVENT << 10u)) |
              (event_data ? 0x00000004u : 0u) |
              ((uint32_t)endpoint_id << 16u) |
              ((uint32_t)slot_id << 24u);
    bh_xhci_write_le32(out + 12u, control);
}

static void build_command_event(uint8_t out[16], uint64_t pointer,
                                uint32_t parameter, uint8_t code,
                                uint8_t slot_id, bool unknown_type)
{
    uint32_t control;
    sim_zero(out, 16u);
    bh_xhci_write_le64(out, pointer);
    bh_xhci_write_le32(out + 8u,
                       (parameter & 0xFFFFFFu) | ((uint32_t)code << 24u));
    control = (unknown_type ? (0x3Fu << 10u)
                            : ((uint32_t)BH_XHCI_TRB_COMMAND_COMPLETION_EVENT << 10u)) |
              ((uint32_t)slot_id << 24u);
    bh_xhci_write_le32(out + 12u, control);
}

static void build_port_event(uint8_t out[16], uint8_t port_id, uint8_t code)
{
    sim_zero(out, 16u);
    bh_xhci_write_le32(out + 0u, (uint32_t)port_id << 24u);
    bh_xhci_write_le32(out + 8u, (uint32_t)code << 24u);
    bh_xhci_write_le32(out + 12u,
                       (uint32_t)BH_XHCI_TRB_PORT_STATUS_CHANGE_EVENT << 10u);
}

bh_xhci_status_t bh_xhci_sim_init(bh_xhci_sim_t *sim,
                                  const bh_xhci_sim_config_t *config)
{
    if (sim == NULL || config == NULL || config->event_ring == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (!config->event_ring->initialized) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (config->command_ring != NULL) {
        if (!config->command_ring->initialized ||
            config->command_ring->kind != BH_XHCI_RING_COMMAND) {
            return BH_XHCI_ERR_INVALID_ARG;
        }
    }
    sim_zero(sim, sizeof(*sim));
    sim->command_ring = config->command_ring;
    sim->event_ring = config->event_ring;
    sim->cmd_dequeue_index = 0u;
    sim->cmd_ccs = 1u;
    sim->ev_segment_index = 0u;
    sim->ev_trb_index = 0u;
    sim->ev_cycle = 1u;
    sim->now_ns = config->now_ns;
    sim->generation = 1u;
    sim->next_slot_id = 1u;
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_sim_attach_command_ring(bh_xhci_sim_t *sim,
                                                 bh_xhci_ring_t *ring)
{
    if (sim == NULL || ring == NULL || !ring->initialized ||
        ring->kind != BH_XHCI_RING_COMMAND) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    sim->command_ring = ring;
    sim->cmd_dequeue_index = 0u;
    sim->cmd_ccs = 1u;
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_sim_attach_transfer_ring(bh_xhci_sim_t *sim,
                                                  uint8_t slot_id,
                                                  uint8_t endpoint_id,
                                                  bh_xhci_ring_t *ring)
{
    bh_xhci_sim_ep_t *ep = NULL;

    if (sim == NULL || ring == NULL || !ring->initialized ||
        ring->kind != BH_XHCI_RING_TRANSFER || slot_id == 0u ||
        endpoint_id == 0u || endpoint_id > BH_XHCI_MAX_ENDPOINT_ID) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    for (uint32_t i = 0u; i < BH_XHCI_SIM_MAX_ENDPOINTS; i++) {
        if (sim->eps[i].in_use && sim->eps[i].slot_id == slot_id &&
            sim->eps[i].endpoint_id == endpoint_id) {
            ep = &sim->eps[i];
            break;
        }
    }
    if (ep == NULL) {
        for (uint32_t i = 0u; i < BH_XHCI_SIM_MAX_ENDPOINTS; i++) {
            if (!sim->eps[i].in_use) {
                ep = &sim->eps[i];
                sim_zero(ep, sizeof(*ep));
                ep->in_use = true;
                ep->slot_id = slot_id;
                ep->endpoint_id = endpoint_id;
                break;
            }
        }
    }
    if (ep == NULL) {
        return BH_XHCI_ERR_NO_SPACE;
    }
    ep->ring = ring;
    ep->dequeue_index = 0u;
    ep->ccs = 1u;
    ep->stopped = false;
    ep->halted = false;
    ep->script_head = 0u;
    ep->script_count = 0u;
    return BH_XHCI_OK;
}

static bh_xhci_sim_ep_t *find_ep(bh_xhci_sim_t *sim, uint8_t slot_id,
                                 uint8_t endpoint_id)
{
    for (uint32_t i = 0u; i < BH_XHCI_SIM_MAX_ENDPOINTS; i++) {
        if (sim->eps[i].in_use && sim->eps[i].slot_id == slot_id &&
            sim->eps[i].endpoint_id == endpoint_id) {
            return &sim->eps[i];
        }
    }
    return NULL;
}

bh_xhci_status_t bh_xhci_sim_push_command_result(
    bh_xhci_sim_t *sim, const bh_xhci_sim_command_result_t *result)
{
    uint32_t tail;
    if (sim == NULL || result == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (sim->cmd_script_count >= BH_XHCI_SIM_MAX_SCRIPT) {
        return BH_XHCI_ERR_NO_SPACE;
    }
    tail = (sim->cmd_script_head + sim->cmd_script_count) %
           BH_XHCI_SIM_MAX_SCRIPT;
    sim->cmd_script[tail] = *result;
    sim->cmd_script_count++;
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_sim_push_transfer_result(
    bh_xhci_sim_t *sim, uint8_t slot_id, uint8_t endpoint_id,
    const bh_xhci_sim_transfer_result_t *result)
{
    bh_xhci_sim_ep_t *ep;
    uint32_t tail;
    if (sim == NULL || result == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    ep = find_ep(sim, slot_id, endpoint_id);
    if (ep == NULL) {
        return BH_XHCI_ERR_NOT_FOUND;
    }
    if (ep->script_count >= BH_XHCI_SIM_MAX_SCRIPT) {
        return BH_XHCI_ERR_NO_SPACE;
    }
    tail = (ep->script_head + ep->script_count) % BH_XHCI_SIM_MAX_SCRIPT;
    ep->script[tail] = *result;
    ep->script_count++;
    return BH_XHCI_OK;
}

/* ------------------------- Ring position helpers ------------------------- */

static bool sim_peek(bh_xhci_ring_t *ring, sim_pos_t *pos, bh_xhci_trb_t *out)
{
    for (uint32_t attempt = 0u; attempt < ring->trb_count; attempt++) {
        bh_xhci_trb_t trb;
        uint32_t control;
        if (pos->index >= ring->trb_count) {
            pos->index = 0u;
        }
        trb = ring->trbs[pos->index];
        if (bh_xhci_trb_cycle(&trb) != pos->ccs) {
            return false;
        }
        if (bh_xhci_trb_type(&trb) == (uint8_t)BH_XHCI_TRB_LINK) {
            control = bh_xhci_trb_control(&trb);
            if ((control & 0x00000002u) != 0u) {
                pos->ccs ^= 1u;
            }
            pos->index = 0u;
            continue;
        }
        *out = trb;
        return true;
    }
    return false;
}

static void sim_pos_advance(bh_xhci_ring_t *ring, sim_pos_t *pos)
{
    pos->index++;
    if (pos->index >= ring->trb_count) {
        pos->index = 0u;
    }
}

static uint64_t pos_dma(bh_xhci_ring_t *ring, const sim_pos_t *pos)
{
    return ring->dma_base +
           (uint64_t)pos->index * (uint64_t)BH_XHCI_TRB_BYTES;
}

/* --------------------------- Pending completions ------------------------- */

static bool sim_emit_pending(bh_xhci_sim_t *sim,
                             const bh_xhci_sim_pending_t *p)
{
    uint8_t bytes[16];
    uint32_t needed = p->duplicate ? 2u : 1u;
    if (!sim_event_space(sim, needed)) {
        sim->events_dropped++;
        return false;
    }
    if (p->is_command) {
        uint64_t ptr = p->trb_pointer;
        uint8_t code = p->corrupt_code ? 0u : p->completion_code;
        if (p->corrupt_address) {
            ptr += BH_XHCI_TRB_BYTES;
        }
        build_command_event(bytes, ptr, p->completion_parameter, code,
                            p->slot_id, p->unknown_event_type);
    } else {
        uint64_t ptr = p->trb_pointer;
        uint8_t slot = p->slot_id;
        uint8_t ep = p->endpoint_id;
        uint8_t code = p->corrupt_code ? 0u : p->completion_code;
        if (p->corrupt_address) {
            ptr += BH_XHCI_TRB_BYTES;
        }
        if (p->corrupt_slot) {
            slot = (slot == 255u) ? 1u : (uint8_t)(slot + 1u);
        }
        if (p->corrupt_endpoint) {
            ep = (ep == 1u) ? 2u : (uint8_t)(ep - 1u);
        }
        build_transfer_event(bytes, ptr, p->transfer_length, code, slot, ep,
                             false, p->unknown_event_type);
    }
    sim_event_emit_bytes(sim, bytes);
    if (p->duplicate) {
        sim_event_emit_bytes(sim, bytes);
    }
    return true;
}

static bh_xhci_sim_pending_t *sim_pending_alloc(bh_xhci_sim_t *sim)
{
    for (uint32_t i = 0u; i < BH_XHCI_SIM_MAX_PENDING; i++) {
        if (!sim->pending[i].valid) {
            sim_zero(&sim->pending[i], sizeof(sim->pending[i]));
            sim->pending[i].valid = true;
            return &sim->pending[i];
        }
    }
    return NULL;
}

static void sim_cancel_pending_ep(bh_xhci_sim_t *sim, uint8_t slot_id,
                                  uint8_t endpoint_id)
{
    for (uint32_t i = 0u; i < BH_XHCI_SIM_MAX_PENDING; i++) {
        bh_xhci_sim_pending_t *p = &sim->pending[i];
        if (p->valid && !p->is_command && p->slot_id == slot_id &&
            p->endpoint_id == endpoint_id) {
            p->valid = false;
        }
    }
}

static void sim_cancel_pending_slot(bh_xhci_sim_t *sim, uint8_t slot_id)
{
    for (uint32_t i = 0u; i < BH_XHCI_SIM_MAX_PENDING; i++) {
        bh_xhci_sim_pending_t *p = &sim->pending[i];
        if (p->valid && !p->is_command && p->slot_id == slot_id) {
            p->valid = false;
        }
    }
}

static uint64_t saturating_add(uint64_t a, uint64_t b)
{
    if (UINT64_MAX - a < b) {
        return UINT64_MAX;
    }
    return a + b;
}

bh_xhci_status_t bh_xhci_sim_advance_ns(bh_xhci_sim_t *sim, uint64_t delta_ns)
{
    uint32_t emitted = 0u;
    if (sim == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    sim->now_ns = saturating_add(sim->now_ns, delta_ns);
    for (uint32_t i = 0u; i < BH_XHCI_SIM_MAX_PENDING; i++) {
        bh_xhci_sim_pending_t *p = &sim->pending[i];
        if (!p->valid || p->ready_ns > sim->now_ns) {
            continue;
        }
        if (!sim_emit_pending(sim, p)) {
            break;
        }
        p->valid = false;
        emitted++;
        if (!p->is_command) {
            sim->transfers_processed++;
        } else {
            sim->commands_processed++;
        }
    }
    (void)emitted;
    return BH_XHCI_OK;
}

/* --------------------------- Command processing -------------------------- */

static uint8_t find_free_slot(bh_xhci_sim_t *sim)
{
    for (uint32_t id = 1u; id <= BH_XHCI_SIM_MAX_SLOTS; id++) {
        if (sim->slot_state[id] == 0u) {
            return (uint8_t)id;
        }
    }
    return 0u;
}

static void stop_slot_endpoints(bh_xhci_sim_t *sim, uint8_t slot_id)
{
    for (uint32_t i = 0u; i < BH_XHCI_SIM_MAX_ENDPOINTS; i++) {
        if (sim->eps[i].in_use && sim->eps[i].slot_id == slot_id) {
            sim->eps[i].stopped = true;
            sim->eps[i].halted = false;
        }
    }
}

static uint8_t apply_command(bh_xhci_sim_t *sim, uint8_t type,
                             const bh_xhci_trb_t *trb, uint8_t *event_slot)
{
    uint32_t control = bh_xhci_trb_control(trb);
    uint8_t slot = (uint8_t)((control >> 24u) & 0xFFu);
    uint8_t ep_id = (uint8_t)((control >> 16u) & 0x1Fu);
    uint64_t param = bh_xhci_trb_parameter(trb);

    *event_slot = slot;
    switch (type) {
    case BH_XHCI_TRB_ENABLE_SLOT: {
        uint8_t assigned = find_free_slot(sim);
        if (assigned == 0u) {
            *event_slot = 0u;
            return (uint8_t)BH_XHCI_CC_NO_SLOTS_AVAILABLE;
        }
        sim->slot_state[assigned] = 1u;
        *event_slot = assigned;
        return (uint8_t)BH_XHCI_CC_SUCCESS;
    }
    case BH_XHCI_TRB_DISABLE_SLOT:
        if (slot == 0u || slot > BH_XHCI_SIM_MAX_SLOTS ||
            sim->slot_state[slot] == 0u) {
            return (uint8_t)BH_XHCI_CC_SLOT_NOT_ENABLED;
        }
        sim->slot_state[slot] = 0u;
        sim_cancel_pending_slot(sim, slot);
        stop_slot_endpoints(sim, slot);
        return (uint8_t)BH_XHCI_CC_SUCCESS;
    case BH_XHCI_TRB_ADDRESS_DEVICE:
        if (slot == 0u || slot > BH_XHCI_SIM_MAX_SLOTS ||
            sim->slot_state[slot] == 0u) {
            return (uint8_t)BH_XHCI_CC_SLOT_NOT_ENABLED;
        }
        if (sim->slot_state[slot] == 3u) {
            return (uint8_t)BH_XHCI_CC_CONTEXT_STATE_ERROR;
        }
        if ((control & 0x00000200u) != 0u) {
            sim->slot_state[slot] = 1u;
        } else {
            sim->slot_state[slot] = 2u;
        }
        return (uint8_t)BH_XHCI_CC_SUCCESS;
    case BH_XHCI_TRB_CONFIGURE_ENDPOINT:
        if (slot == 0u || slot > BH_XHCI_SIM_MAX_SLOTS ||
            sim->slot_state[slot] < 2u) {
            return (uint8_t)BH_XHCI_CC_CONTEXT_STATE_ERROR;
        }
        if ((control & 0x00000200u) != 0u) {
            sim->slot_state[slot] = 2u;
        } else {
            sim->slot_state[slot] = 3u;
        }
        return (uint8_t)BH_XHCI_CC_SUCCESS;
    case BH_XHCI_TRB_STOP_ENDPOINT: {
        bh_xhci_sim_ep_t *ep;
        if (slot == 0u || slot > BH_XHCI_SIM_MAX_SLOTS ||
            sim->slot_state[slot] == 0u) {
            return (uint8_t)BH_XHCI_CC_SLOT_NOT_ENABLED;
        }
        if (ep_id == 0u) {
            return (uint8_t)BH_XHCI_CC_ENDPOINT_NOT_ENABLED;
        }
        ep = find_ep(sim, slot, ep_id);
        if (ep != NULL) {
            ep->stopped = true;
        }
        sim_cancel_pending_ep(sim, slot, ep_id);
        return (uint8_t)BH_XHCI_CC_SUCCESS;
    }
    case BH_XHCI_TRB_RESET_ENDPOINT: {
        bh_xhci_sim_ep_t *ep;
        if (slot == 0u || slot > BH_XHCI_SIM_MAX_SLOTS ||
            sim->slot_state[slot] == 0u) {
            return (uint8_t)BH_XHCI_CC_SLOT_NOT_ENABLED;
        }
        ep = find_ep(sim, slot, ep_id);
        if (ep == NULL) {
            return (uint8_t)BH_XHCI_CC_ENDPOINT_NOT_ENABLED;
        }
        ep->halted = false;
        ep->stopped = false;
        return (uint8_t)BH_XHCI_CC_SUCCESS;
    }
    case BH_XHCI_TRB_SET_TR_DEQUEUE: {
        bh_xhci_sim_ep_t *ep;
        uint64_t ptr = param & ~(uint64_t)0xFu;
        uint8_t dcs = (uint8_t)(param & 1u);
        if (slot == 0u || slot > BH_XHCI_SIM_MAX_SLOTS ||
            sim->slot_state[slot] == 0u) {
            return (uint8_t)BH_XHCI_CC_SLOT_NOT_ENABLED;
        }
        ep = find_ep(sim, slot, ep_id);
        if (ep == NULL || ep->ring == NULL) {
            return (uint8_t)BH_XHCI_CC_ENDPOINT_NOT_ENABLED;
        }
        if (ptr < ep->ring->dma_base ||
            (ptr - ep->ring->dma_base) % BH_XHCI_TRB_BYTES != 0u) {
            return (uint8_t)BH_XHCI_CC_PARAMETER_ERROR;
        }
        if (((ptr - ep->ring->dma_base) / BH_XHCI_TRB_BYTES) >=
            ep->ring->trb_count) {
            return (uint8_t)BH_XHCI_CC_PARAMETER_ERROR;
        }
        ep->dequeue_index =
            (uint32_t)((ptr - ep->ring->dma_base) / BH_XHCI_TRB_BYTES);
        ep->ccs = dcs;
        ep->stopped = false;
        ep->halted = false;
        return (uint8_t)BH_XHCI_CC_SUCCESS;
    }
    case BH_XHCI_TRB_RESET_DEVICE:
        if (slot == 0u || slot > BH_XHCI_SIM_MAX_SLOTS ||
            sim->slot_state[slot] < 2u) {
            return (uint8_t)BH_XHCI_CC_CONTEXT_STATE_ERROR;
        }
        sim->slot_state[slot] = 1u;
        return (uint8_t)BH_XHCI_CC_SUCCESS;
    case BH_XHCI_TRB_NO_OP_COMMAND:
        *event_slot = 0u;
        return (uint8_t)BH_XHCI_CC_SUCCESS;
    case BH_XHCI_TRB_EVALUATE_CONTEXT:
        if (slot == 0u || slot > BH_XHCI_SIM_MAX_SLOTS ||
            sim->slot_state[slot] == 0u) {
            return (uint8_t)BH_XHCI_CC_CONTEXT_STATE_ERROR;
        }
        return (uint8_t)BH_XHCI_CC_SUCCESS;
    default:
        return (uint8_t)BH_XHCI_CC_TRB_ERROR;
    }
}

bh_xhci_status_t bh_xhci_sim_ring_command(bh_xhci_sim_t *sim)
{
    bh_xhci_ring_t *ring;
    uint32_t guard;

    if (sim == NULL || sim->command_ring == NULL) {
        return BH_XHCI_ERR_BAD_STATE;
    }
    ring = sim->command_ring;

    for (guard = 0u; guard < ring->trb_count + 2u; guard++) {
        sim_pos_t pos;
        bh_xhci_trb_t trb;
        uint8_t type;
        bh_xhci_sim_command_result_t script;
        uint8_t override_code;
        uint8_t code;
        uint8_t event_slot;
        uint64_t trb_dma;
        uint32_t needed;
        bool used_script;

        pos.index = sim->cmd_dequeue_index;
        pos.ccs = sim->cmd_ccs;
        if (!sim_peek(ring, &pos, &trb)) {
            sim->cmd_dequeue_index = pos.index;
            sim->cmd_ccs = pos.ccs;
            break;
        }
        sim->cmd_dequeue_index = pos.index;
        sim->cmd_ccs = pos.ccs;

        type = bh_xhci_trb_type(&trb);
        trb_dma = pos_dma(ring, &pos);
        used_script = script_pop_command(sim, &script) != 0u;
        (void)used_script;
        override_code = script.completion_code;
        needed = script.duplicate ? 2u : 1u;

        if (script.delay_ns == 0u && !sim_event_space(sim, needed)) {
            return BH_XHCI_ERR_EVENT_RING_FULL;
        }

        if (!script.corrupt_code && override_code != 0u &&
            override_code != (uint8_t)BH_XHCI_CC_SUCCESS) {
            code = override_code;
            event_slot = (uint8_t)((bh_xhci_trb_control(&trb) >> 24u) & 0xFFu);
        } else {
            code = apply_command(sim, type, &trb, &event_slot);
            if (!script.corrupt_code && override_code != 0u) {
                code = override_code;
            }
        }

        if (script.corrupt_code) {
            code = 0u;
        }

        sim_pos_advance(ring, &pos);
        sim->cmd_dequeue_index = pos.index;
        sim->cmd_ccs = pos.ccs;

        if (script.delay_ns > 0u) {
            bh_xhci_sim_pending_t *p = sim_pending_alloc(sim);
            if (p == NULL) {
                return BH_XHCI_ERR_NO_SPACE;
            }
            p->is_command = true;
            p->slot_id = event_slot;
            p->completion_code = code;
            p->duplicate = script.duplicate;
            p->corrupt_address = script.corrupt_address;
            p->corrupt_code = script.corrupt_code;
            p->unknown_event_type = script.unknown_event_type;
            p->completion_parameter = script.completion_parameter;
            p->trb_pointer = trb_dma;
            p->ready_ns = saturating_add(sim->now_ns, script.delay_ns);
            sim->commands_processed++;
        } else {
            uint8_t bytes[16];
            uint64_t ptr = trb_dma;
            if (script.corrupt_address) {
                ptr += BH_XHCI_TRB_BYTES;
            }
            build_command_event(bytes, ptr, script.completion_parameter,
                                script.corrupt_code ? 0u : code, event_slot,
                                script.unknown_event_type);
            sim_event_emit_bytes(sim, bytes);
            if (script.duplicate) {
                sim_event_emit_bytes(sim, bytes);
            }
            sim->commands_processed++;
        }
    }
    return BH_XHCI_OK;
}

/* -------------------------- Transfer processing -------------------------- */

static uint32_t trb_transfer_len(const bh_xhci_trb_t *trb)
{
    return bh_xhci_trb_status(trb) & 0x1FFFFu;
}

bh_xhci_status_t bh_xhci_sim_ring_transfer(bh_xhci_sim_t *sim,
                                           uint8_t slot_id,
                                           uint8_t endpoint_id)
{
    bh_xhci_sim_ep_t *ep;
    bh_xhci_ring_t *ring;
    uint32_t guard;

    if (sim == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    ep = find_ep(sim, slot_id, endpoint_id);
    if (ep == NULL || ep->ring == NULL) {
        return BH_XHCI_ERR_NOT_FOUND;
    }
    if (ep->stopped || ep->halted) {
        return BH_XHCI_OK;
    }
    ring = ep->ring;

    for (guard = 0u; guard < ring->trb_count + 2u; guard++) {
        sim_pos_t first_pos;
        sim_pos_t last_pos;
        sim_pos_t after_pos;
        bh_xhci_trb_t first_trb;
        bh_xhci_trb_t last_trb;
        uint8_t first_type;
        uint32_t total_length = 0u;
        uint64_t event_pointer;
        bh_xhci_sim_transfer_result_t result;
        uint8_t code;
        uint32_t needed;
        bool malformed_sequence = false;
        bool have_last = false;

        first_pos.index = ep->dequeue_index;
        first_pos.ccs = ep->ccs;
        if (!sim_peek(ring, &first_pos, &first_trb)) {
            ep->dequeue_index = first_pos.index;
            ep->ccs = first_pos.ccs;
            break;
        }
        first_type = bh_xhci_trb_type(&first_trb);
        last_pos = first_pos;
        last_trb = first_trb;
        total_length = trb_transfer_len(&first_trb);

        if (first_type == (uint8_t)BH_XHCI_TRB_SETUP_STAGE) {
            sim_pos_t p2 = first_pos;
            bh_xhci_trb_t t2;
            sim_pos_advance(ring, &p2);
            if (!sim_peek(ring, &p2, &t2)) {
                break; /* incomplete control sequence; wait for more TRBs */
            }
            if (bh_xhci_trb_type(&t2) == (uint8_t)BH_XHCI_TRB_DATA_STAGE) {
                sim_pos_t p3 = p2;
                bh_xhci_trb_t t3;
                total_length = trb_transfer_len(&t2);
                sim_pos_advance(ring, &p3);
                if (!sim_peek(ring, &p3, &t3)) {
                    break; /* wait for Status Stage */
                }
                if (bh_xhci_trb_type(&t3) !=
                    (uint8_t)BH_XHCI_TRB_STATUS_STAGE) {
                    malformed_sequence = true;
                    last_pos = p2;
                    last_trb = t2;
                    have_last = true;
                } else {
                    last_pos = p3;
                    last_trb = t3;
                    have_last = true;
                }
            } else if (bh_xhci_trb_type(&t2) ==
                       (uint8_t)BH_XHCI_TRB_STATUS_STAGE) {
                total_length = 0u;
                last_pos = p2;
                last_trb = t2;
                have_last = true;
            } else {
                malformed_sequence = true;
                last_pos = first_pos;
                last_trb = first_trb;
                have_last = true;
            }
        } else if (first_type == (uint8_t)BH_XHCI_TRB_NORMAL ||
                   first_type == (uint8_t)BH_XHCI_TRB_NO_OP_TRANSFER) {
            uint32_t control = bh_xhci_trb_control(&first_trb);
            have_last = true;
            while ((control & BH_XHCI_TRB_CH_BIT) != 0u) {
                sim_pos_t pn = last_pos;
                bh_xhci_trb_t tn;
                sim_pos_advance(ring, &pn);
                if (!sim_peek(ring, &pn, &tn)) {
                    have_last = false;
                    break; /* incomplete chained TD */
                }
                if (bh_xhci_trb_type(&tn) != (uint8_t)BH_XHCI_TRB_NORMAL &&
                    bh_xhci_trb_type(&tn) !=
                        (uint8_t)BH_XHCI_TRB_NO_OP_TRANSFER) {
                    malformed_sequence = true;
                    break;
                }
                last_pos = pn;
                last_trb = tn;
                if (UINT32_MAX - total_length < trb_transfer_len(&tn)) {
                    total_length = UINT32_MAX;
                } else {
                    total_length += trb_transfer_len(&tn);
                }
                control = bh_xhci_trb_control(&tn);
            }
        } else if (first_type == (uint8_t)BH_XHCI_TRB_DATA_STAGE ||
                   first_type == (uint8_t)BH_XHCI_TRB_STATUS_STAGE) {
            have_last = true;
        } else {
            malformed_sequence = true;
        }

        if (!have_last) {
            ep->dequeue_index = first_pos.index;
            ep->ccs = first_pos.ccs;
            break;
        }

        (void)last_trb;
        event_pointer = pos_dma(ring, &last_pos);
        after_pos = last_pos;
        sim_pos_advance(ring, &after_pos);

        (void)script_pop_transfer(ep, &result);
        if (result.corrupt_code) {
            code = 0u;
        } else if (result.completion_code != 0u) {
            code = result.completion_code;
        } else {
            code = malformed_sequence ? (uint8_t)BH_XHCI_CC_TRB_ERROR
                                      : (uint8_t)BH_XHCI_CC_SUCCESS;
        }
        needed = result.duplicate ? 2u : 1u;
        if (result.delay_ns == 0u && !sim_event_space(sim, needed)) {
            return BH_XHCI_ERR_EVENT_RING_FULL;
        }

        if (result.delay_ns > 0u) {
            bh_xhci_sim_pending_t *p = sim_pending_alloc(sim);
            if (p == NULL) {
                return BH_XHCI_ERR_NO_SPACE;
            }
            p->is_command = false;
            p->slot_id = slot_id;
            p->endpoint_id = endpoint_id;
            p->completion_code = code;
            p->duplicate = result.duplicate;
            p->corrupt_address = result.corrupt_address;
            p->corrupt_code = result.corrupt_code;
            p->unknown_event_type = result.unknown_event_type;
            p->corrupt_slot = result.corrupt_slot;
            p->corrupt_endpoint = result.corrupt_endpoint;
            p->transfer_length = result.residual;
            p->trb_pointer = event_pointer;
            p->ready_ns = saturating_add(sim->now_ns, result.delay_ns);
        } else {
            uint8_t bytes[16];
            uint64_t ptr = event_pointer;
            uint8_t ev_slot = slot_id;
            uint8_t ev_ep = endpoint_id;
            if (result.corrupt_address) {
                ptr += BH_XHCI_TRB_BYTES;
            }
            if (result.corrupt_slot) {
                ev_slot = (ev_slot == 255u) ? 1u : (uint8_t)(ev_slot + 1u);
            }
            if (result.corrupt_endpoint) {
                ev_ep = (ev_ep == 1u) ? 2u : (uint8_t)(ev_ep - 1u);
            }
            build_transfer_event(bytes, ptr, result.residual, code, ev_slot,
                                 ev_ep, false, result.unknown_event_type);
            sim_event_emit_bytes(sim, bytes);
            if (result.duplicate) {
                sim_event_emit_bytes(sim, bytes);
            }
        }

        ep->dequeue_index = after_pos.index;
        ep->ccs = after_pos.ccs;
        sim->transfers_processed++;
        if (code == (uint8_t)BH_XHCI_CC_STALL_ERROR) {
            ep->halted = true;
        }
        (void)total_length;
    }
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_sim_disconnect(bh_xhci_sim_t *sim, uint8_t slot_id,
                                        uint8_t port_id)
{
    uint8_t bytes[16];
    if (sim == NULL || slot_id == 0u ||
        slot_id > BH_XHCI_SIM_MAX_SLOTS || port_id == 0u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (!sim_event_space(sim, 1u)) {
        return BH_XHCI_ERR_EVENT_RING_FULL;
    }
    sim->slot_state[slot_id] = 0u;
    sim_cancel_pending_slot(sim, slot_id);
    stop_slot_endpoints(sim, slot_id);
    build_port_event(bytes, port_id, (uint8_t)BH_XHCI_CC_SUCCESS);
    sim_event_emit_bytes(sim, bytes);
    sim->disconnects++;
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_sim_controller_reset(bh_xhci_sim_t *sim)
{
    if (sim == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    sim->generation++;
    if (sim->generation == 0u) {
        sim->generation = 1u;
    }
    sim->cmd_dequeue_index = 0u;
    sim->cmd_ccs = 1u;
    sim->ev_segment_index = 0u;
    sim->ev_trb_index = 0u;
    sim->ev_cycle = 1u;
    sim->next_slot_id = 1u;
    sim_zero(sim->slot_state, sizeof(sim->slot_state));
    for (uint32_t i = 0u; i < BH_XHCI_SIM_MAX_ENDPOINTS; i++) {
        if (sim->eps[i].in_use) {
            sim->eps[i].dequeue_index = 0u;
            sim->eps[i].ccs = 1u;
            sim->eps[i].stopped = false;
            sim->eps[i].halted = false;
            sim->eps[i].script_head = 0u;
            sim->eps[i].script_count = 0u;
        }
    }
    for (uint32_t i = 0u; i < BH_XHCI_SIM_MAX_PENDING; i++) {
        sim->pending[i].valid = false;
    }
    /* Consumer counters are cumulative across event-ring resets; rebase the
     * producer watermark so a reset controller starts with no in-flight
     * completions. The caller must also reset the event ring storage. */
    sim->events_written = (sim->event_ring != NULL)
                              ? sim->event_ring->events_consumed
                              : 0u;
    sim->resets++;
    return BH_XHCI_OK;
}

uint64_t bh_xhci_sim_generation(const bh_xhci_sim_t *sim)
{
    return (sim != NULL) ? sim->generation : 0u;
}
