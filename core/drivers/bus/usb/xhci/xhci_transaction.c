// SPDX-License-Identifier: MIT
#include "xhci_transaction.h"

static void tx_zero(void *ptr, size_t len)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

static bh_xhci_transaction_t *tx_find_mut(bh_xhci_tx_manager_t *mgr, uint64_t tx_id)
{
    if (mgr == NULL || tx_id == 0u) {
        return NULL;
    }
    for (uint32_t i = 0u; i < mgr->capacity; i++) {
        if (mgr->entries[i].state != BH_XHCI_TX_FREE &&
            mgr->entries[i].id == tx_id) {
            return &mgr->entries[i];
        }
    }
    return NULL;
}

static bool command_code_valid(uint8_t code)
{
    if (!bh_xhci_completion_code_known(code)) {
        return false;
    }
    switch (code) {
    case BH_XHCI_CC_SHORT_PACKET:
    case BH_XHCI_CC_RING_UNDERRUN:
    case BH_XHCI_CC_RING_OVERRUN:
    case BH_XHCI_CC_MISSED_SERVICE:
    case BH_XHCI_CC_STOPPED:
    case BH_XHCI_CC_STOPPED_LENGTH_INVALID:
    case BH_XHCI_CC_STOPPED_SHORT_PACKET:
    case BH_XHCI_CC_ISOCH_BUFFER_OVERRUN:
        return false;
    default:
        return true;
    }
}

static bool transfer_code_valid(uint8_t code)
{
    if (!bh_xhci_completion_code_known(code)) {
        return false;
    }
    switch (code) {
    case BH_XHCI_CC_COMMAND_RING_STOPPED:
    case BH_XHCI_CC_COMMAND_ABORTED:
        return false;
    default:
        return true;
    }
}

bh_xhci_status_t bh_xhci_tx_init(bh_xhci_tx_manager_t *mgr,
                                 const bh_xhci_tx_manager_config_t *config)
{
    if (mgr == NULL || config == NULL || config->entries == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (config->capacity == 0u || config->capacity > BH_XHCI_TX_MAX_CAPACITY) {
        return BH_XHCI_ERR_LENGTH;
    }
    if (config->clock == NULL || config->clock->now_ns == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    tx_zero(mgr, sizeof(*mgr));
    mgr->entries = config->entries;
    mgr->capacity = config->capacity;
    mgr->next_id = 1u;
    mgr->generation = 1u;
    mgr->clock = config->clock;
    mgr->clock_ctx = config->clock_ctx;
    mgr->on_timeout = config->on_timeout;
    mgr->timeout_ctx = config->timeout_ctx;
    tx_zero(mgr->entries,
            (size_t)config->capacity * sizeof(bh_xhci_transaction_t));
    mgr->initialized = true;
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_tx_begin(bh_xhci_tx_manager_t *mgr,
                                  const bh_xhci_tx_params_t *params,
                                  uint64_t *out_tx_id)
{
    bh_xhci_transaction_t *slot = NULL;
    uint64_t now;
    uint64_t deadline;

    if (mgr == NULL || params == NULL || out_tx_id == NULL || !mgr->initialized) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (params->kind != BH_XHCI_TX_KIND_COMMAND &&
        params->kind != BH_XHCI_TX_KIND_TRANSFER) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (params->slot_id > BH_XHCI_MAX_SLOT_ID) {
        return BH_XHCI_ERR_SLOT;
    }
    if (params->endpoint_id > BH_XHCI_MAX_ENDPOINT_ID) {
        return BH_XHCI_ERR_ENDPOINT;
    }
    if (params->kind == BH_XHCI_TX_KIND_TRANSFER) {
        if (params->slot_id == 0u) {
            return BH_XHCI_ERR_SLOT;
        }
        if (params->endpoint_id == 0u) {
            return BH_XHCI_ERR_ENDPOINT;
        }
    } else if (params->length != 0u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (params->length > BH_XHCI_MAX_TRANSFER_LENGTH) {
        return BH_XHCI_ERR_LENGTH;
    }
    if (params->length > 0u && !bh_xhci_range_ok(params->buffer_dma, params->length)) {
        return BH_XHCI_ERR_OVERFLOW;
    }

    for (uint32_t i = 0u; i < mgr->capacity; i++) {
        if (mgr->entries[i].state == BH_XHCI_TX_FREE) {
            slot = &mgr->entries[i];
            break;
        }
    }
    if (slot == NULL) {
        return BH_XHCI_ERR_NO_SPACE;
    }

    now = mgr->clock->now_ns(mgr->clock_ctx);
    if (params->timeout_ns == 0u) {
        deadline = UINT64_MAX;
    } else if (UINT64_MAX - now < params->timeout_ns) {
        deadline = UINT64_MAX;
    } else {
        deadline = now + params->timeout_ns;
    }

    tx_zero(slot, sizeof(*slot));
    slot->id = mgr->next_id;
    mgr->next_id++;
    if (mgr->next_id == 0u) {
        mgr->next_id = 1u;
    }
    slot->generation = mgr->generation;
    slot->buffer_dma = params->buffer_dma;
    slot->created_ns = now;
    slot->deadline_ns = deadline;
    slot->length = params->length;
    slot->slot_id = (uint8_t)params->slot_id;
    slot->endpoint_id = params->endpoint_id;
    slot->kind = (uint8_t)params->kind;
    slot->state = (uint8_t)BH_XHCI_TX_PENDING;
    slot->status = BH_XHCI_OK;
    mgr->created++;
    *out_tx_id = slot->id;
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_tx_mark_submitted(bh_xhci_tx_manager_t *mgr,
                                            uint64_t tx_id,
                                            uint64_t trb_dma_addr)
{
    bh_xhci_transaction_t *tx;

    if (mgr == NULL || !mgr->initialized) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    tx = tx_find_mut(mgr, tx_id);
    if (tx == NULL) {
        return BH_XHCI_ERR_NOT_FOUND;
    }
    if (tx->state != (uint8_t)BH_XHCI_TX_PENDING) {
        return BH_XHCI_ERR_BAD_STATE;
    }
    if (tx->generation != mgr->generation) {
        return BH_XHCI_ERR_STALE;
    }
    if (trb_dma_addr == 0u || !bh_xhci_is_aligned(trb_dma_addr, 16u)) {
        return BH_XHCI_ERR_ALIGNMENT;
    }
    tx->trb_dma_addr = trb_dma_addr;
    tx->state = (uint8_t)BH_XHCI_TX_SUBMITTED;
    return BH_XHCI_OK;
}

static bh_xhci_status_t classify_unmatched(
    bh_xhci_tx_manager_t *mgr, bool transfer, uint64_t trb_addr, uint8_t slot_id,
    uint8_t endpoint_id)
{
    bool address_seen = false;

    for (uint32_t i = 0u; i < mgr->capacity; i++) {
        const bh_xhci_transaction_t *tx = &mgr->entries[i];
        if (tx->state == (uint8_t)BH_XHCI_TX_FREE || tx->trb_dma_addr != trb_addr) {
            continue;
        }
        if ((transfer && tx->kind != (uint8_t)BH_XHCI_TX_KIND_TRANSFER) ||
            (!transfer && tx->kind != (uint8_t)BH_XHCI_TX_KIND_COMMAND)) {
            continue;
        }
        address_seen = true;
        if (tx->generation != mgr->generation ||
            tx->state == (uint8_t)BH_XHCI_TX_CONTROLLER_RESET) {
            mgr->stale_events++;
            return BH_XHCI_ERR_STALE;
        }
        if (tx->state == (uint8_t)BH_XHCI_TX_COMPLETED) {
            mgr->duplicate_events++;
            return BH_XHCI_ERR_DUPLICATE;
        }
        if (tx->state == (uint8_t)BH_XHCI_TX_FAILED ||
            tx->state == (uint8_t)BH_XHCI_TX_CANCELLED) {
            mgr->stale_events++;
            return BH_XHCI_ERR_STALE;
        }
        if (tx->slot_id != slot_id) {
            mgr->invalid_events++;
            return BH_XHCI_ERR_NOT_FOUND;
        }
        if (transfer && tx->endpoint_id != endpoint_id) {
            mgr->invalid_events++;
            return BH_XHCI_ERR_NOT_FOUND;
        }
    }
    if (address_seen) {
        mgr->invalid_events++;
    } else {
        mgr->invalid_events++;
    }
    return BH_XHCI_ERR_NOT_FOUND;
}

bh_xhci_status_t bh_xhci_tx_on_command_completion(
    bh_xhci_tx_manager_t *mgr, uint64_t event_generation,
    const bh_xhci_command_completion_event_t *event, uint64_t *out_tx_id)
{
    bh_xhci_transaction_t *match = NULL;
    bh_xhci_transaction_t *cancel_match = NULL;

    if (mgr == NULL || event == NULL || out_tx_id == NULL || !mgr->initialized) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    *out_tx_id = 0u;
    if (event_generation != mgr->generation) {
        mgr->stale_events++;
        return BH_XHCI_ERR_STALE;
    }
    if (!command_code_valid(event->completion_code)) {
        mgr->malformed_events++;
        return BH_XHCI_ERR_COMPLETION_CODE;
    }
    if (event->command_trb_pointer == 0u ||
        !bh_xhci_is_aligned(event->command_trb_pointer, 16u)) {
        mgr->malformed_events++;
        return BH_XHCI_ERR_ALIGNMENT;
    }

    for (uint32_t i = 0u; i < mgr->capacity; i++) {
        bh_xhci_transaction_t *tx = &mgr->entries[i];
        if (tx->state == (uint8_t)BH_XHCI_TX_FREE ||
            tx->kind != (uint8_t)BH_XHCI_TX_KIND_COMMAND) {
            continue;
        }
        if (tx->generation != mgr->generation ||
            tx->trb_dma_addr != event->command_trb_pointer) {
            continue;
        }
        if (tx->slot_id != 0u && tx->slot_id != event->slot_id) {
            continue;
        }
        if (tx->state == (uint8_t)BH_XHCI_TX_SUBMITTED) {
            match = tx;
            break;
        }
        if (tx->state == (uint8_t)BH_XHCI_TX_CANCEL_PENDING) {
            cancel_match = tx;
        }
    }

    if (match == NULL && cancel_match == NULL) {
        return classify_unmatched(mgr, false, event->command_trb_pointer,
                                  event->slot_id, 0u);
    }

    if (cancel_match != NULL && match == NULL) {
        cancel_match->completion_code = event->completion_code;
        cancel_match->state = (uint8_t)BH_XHCI_TX_CANCELLED;
        cancel_match->status = BH_XHCI_ERR_CANCELLED;
        mgr->cancels_acknowledged++;
        *out_tx_id = cancel_match->id;
        return BH_XHCI_OK;
    }

    match->completion_code = event->completion_code;
    if (event->completion_code == (uint8_t)BH_XHCI_CC_SUCCESS) {
        match->state = (uint8_t)BH_XHCI_TX_COMPLETED;
        match->status = BH_XHCI_OK;
        if (match->slot_id == 0u && event->slot_id != 0u) {
            match->slot_id = event->slot_id;
        }
        mgr->completed++;
    } else {
        match->state = (uint8_t)BH_XHCI_TX_FAILED;
        match->status = bh_xhci_completion_code_to_status(event->completion_code);
        mgr->failed++;
    }
    *out_tx_id = match->id;
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_tx_on_transfer_event(
    bh_xhci_tx_manager_t *mgr, uint64_t event_generation,
    const bh_xhci_transfer_event_t *event, uint64_t *out_tx_id)
{
    bh_xhci_transaction_t *match = NULL;
    bh_xhci_transaction_t *cancel_match = NULL;

    if (mgr == NULL || event == NULL || out_tx_id == NULL || !mgr->initialized) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    *out_tx_id = 0u;
    if (event_generation != mgr->generation) {
        mgr->stale_events++;
        return BH_XHCI_ERR_STALE;
    }
    if (event->event_data) {
        mgr->malformed_events++;
        return BH_XHCI_ERR_UNSUPPORTED;
    }
    if (!transfer_code_valid(event->completion_code)) {
        mgr->malformed_events++;
        return BH_XHCI_ERR_COMPLETION_CODE;
    }
    if (event->trb_pointer == 0u || !bh_xhci_is_aligned(event->trb_pointer, 16u)) {
        mgr->malformed_events++;
        return BH_XHCI_ERR_ALIGNMENT;
    }
    if (event->slot_id == 0u) {
        mgr->malformed_events++;
        return BH_XHCI_ERR_SLOT;
    }
    if (event->endpoint_id == 0u ||
        event->endpoint_id > BH_XHCI_MAX_ENDPOINT_ID) {
        mgr->malformed_events++;
        return BH_XHCI_ERR_ENDPOINT;
    }

    for (uint32_t i = 0u; i < mgr->capacity; i++) {
        bh_xhci_transaction_t *tx = &mgr->entries[i];
        if (tx->state == (uint8_t)BH_XHCI_TX_FREE ||
            tx->kind != (uint8_t)BH_XHCI_TX_KIND_TRANSFER) {
            continue;
        }
        if (tx->generation != mgr->generation) {
            continue;
        }
        if (tx->trb_dma_addr != event->trb_pointer ||
            tx->slot_id != event->slot_id ||
            tx->endpoint_id != event->endpoint_id) {
            continue;
        }
        if (tx->state == (uint8_t)BH_XHCI_TX_SUBMITTED) {
            match = tx;
            break;
        }
        if (tx->state == (uint8_t)BH_XHCI_TX_CANCEL_PENDING) {
            cancel_match = tx;
        }
    }

    if (match == NULL && cancel_match == NULL) {
        return classify_unmatched(mgr, true, event->trb_pointer, event->slot_id,
                                  event->endpoint_id);
    }

    if (event->transfer_length > 0xFFFFFFu) {
        mgr->malformed_events++;
        return BH_XHCI_ERR_LENGTH;
    }

    if (cancel_match != NULL && match == NULL) {
        if (event->transfer_length <= cancel_match->length) {
            cancel_match->bytes_transferred =
                cancel_match->length - event->transfer_length;
        }
        cancel_match->completion_code = event->completion_code;
        cancel_match->state = (uint8_t)BH_XHCI_TX_CANCELLED;
        cancel_match->status = BH_XHCI_ERR_CANCELLED;
        mgr->cancels_acknowledged++;
        *out_tx_id = cancel_match->id;
        return BH_XHCI_OK;
    }

    if (event->transfer_length > match->length) {
        mgr->malformed_events++;
        return BH_XHCI_ERR_LENGTH;
    }

    match->completion_code = event->completion_code;
    match->bytes_transferred = match->length - event->transfer_length;
    if (event->completion_code == (uint8_t)BH_XHCI_CC_SUCCESS ||
        event->completion_code == (uint8_t)BH_XHCI_CC_SHORT_PACKET) {
        if (event->completion_code == (uint8_t)BH_XHCI_CC_SHORT_PACKET ||
            event->transfer_length > 0u) {
            match->flags |= BH_XHCI_TX_FLAG_SHORT_PACKET;
        }
        match->state = (uint8_t)BH_XHCI_TX_COMPLETED;
        match->status = BH_XHCI_OK;
        mgr->completed++;
    } else {
        match->state = (uint8_t)BH_XHCI_TX_FAILED;
        match->status = bh_xhci_completion_code_to_status(event->completion_code);
        mgr->failed++;
    }
    *out_tx_id = match->id;
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_tx_cancel(bh_xhci_tx_manager_t *mgr, uint64_t tx_id)
{
    bh_xhci_transaction_t *tx;

    if (mgr == NULL || !mgr->initialized) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    tx = tx_find_mut(mgr, tx_id);
    if (tx == NULL) {
        return BH_XHCI_ERR_NOT_FOUND;
    }
    if (tx->generation != mgr->generation) {
        return BH_XHCI_ERR_STALE;
    }
    if (tx->state == (uint8_t)BH_XHCI_TX_PENDING) {
        tx->state = (uint8_t)BH_XHCI_TX_CANCELLED;
        tx->status = BH_XHCI_ERR_CANCELLED;
        mgr->cancels_acknowledged++;
        return BH_XHCI_OK;
    }
    if (tx->state == (uint8_t)BH_XHCI_TX_SUBMITTED) {
        tx->state = (uint8_t)BH_XHCI_TX_CANCEL_PENDING;
        tx->status = BH_XHCI_ERR_CANCELLED;
        mgr->cancels_requested++;
        return BH_XHCI_IN_PROGRESS;
    }
    if (tx->state == (uint8_t)BH_XHCI_TX_CANCEL_PENDING) {
        return BH_XHCI_IN_PROGRESS;
    }
    return BH_XHCI_ERR_BAD_STATE;
}

uint32_t bh_xhci_tx_tick(bh_xhci_tx_manager_t *mgr)
{
    uint64_t now;
    uint32_t transitions = 0u;

    if (mgr == NULL || !mgr->initialized || mgr->clock == NULL) {
        return 0u;
    }
    now = mgr->clock->now_ns(mgr->clock_ctx);
    for (uint32_t i = 0u; i < mgr->capacity; i++) {
        bh_xhci_transaction_t *tx = &mgr->entries[i];
        if (tx->state != (uint8_t)BH_XHCI_TX_SUBMITTED &&
            tx->state != (uint8_t)BH_XHCI_TX_PENDING) {
            continue;
        }
        if (tx->deadline_ns == UINT64_MAX || now < tx->deadline_ns) {
            continue;
        }
        if ((tx->flags & BH_XHCI_TX_FLAG_TIMEOUT_NOTIFIED) != 0u) {
            continue;
        }
        tx->flags |= BH_XHCI_TX_FLAG_TIMEOUT_NOTIFIED;
        tx->status = BH_XHCI_ERR_TIMEOUT;
        if (tx->state == (uint8_t)BH_XHCI_TX_SUBMITTED) {
            tx->state = (uint8_t)BH_XHCI_TX_CANCEL_PENDING;
            mgr->cancels_requested++;
        } else {
            tx->state = (uint8_t)BH_XHCI_TX_FAILED;
            mgr->failed++;
        }
        mgr->timeouts++;
        transitions++;
        if (mgr->on_timeout != NULL) {
            mgr->on_timeout(mgr->timeout_ctx, tx->id);
        }
    }
    return transitions;
}

bh_xhci_status_t bh_xhci_tx_ack_cancel(bh_xhci_tx_manager_t *mgr,
                                       uint64_t tx_id,
                                       bh_xhci_status_t controller_status)
{
    bh_xhci_transaction_t *tx;

    if (mgr == NULL || !mgr->initialized) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    tx = tx_find_mut(mgr, tx_id);
    if (tx == NULL) {
        return BH_XHCI_ERR_NOT_FOUND;
    }
    if (tx->generation != mgr->generation) {
        return BH_XHCI_ERR_STALE;
    }
    if (tx->state != (uint8_t)BH_XHCI_TX_CANCEL_PENDING) {
        return BH_XHCI_ERR_BAD_STATE;
    }
    tx->state = (uint8_t)BH_XHCI_TX_CANCELLED;
    tx->status = (controller_status == BH_XHCI_OK) ? BH_XHCI_ERR_CANCELLED
                                                   : controller_status;
    mgr->cancels_acknowledged++;
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_tx_release(bh_xhci_tx_manager_t *mgr, uint64_t tx_id)
{
    bh_xhci_transaction_t *tx;

    if (mgr == NULL || !mgr->initialized) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    tx = tx_find_mut(mgr, tx_id);
    if (tx == NULL) {
        return BH_XHCI_ERR_NOT_FOUND;
    }
    if (tx->state != (uint8_t)BH_XHCI_TX_COMPLETED &&
        tx->state != (uint8_t)BH_XHCI_TX_FAILED &&
        tx->state != (uint8_t)BH_XHCI_TX_CANCELLED &&
        tx->state != (uint8_t)BH_XHCI_TX_CONTROLLER_RESET) {
        return BH_XHCI_ERR_BAD_STATE;
    }
    tx_zero(tx, sizeof(*tx));
    tx->state = (uint8_t)BH_XHCI_TX_FREE;
    return BH_XHCI_OK;
}

uint32_t bh_xhci_tx_on_controller_reset(bh_xhci_tx_manager_t *mgr)
{
    uint32_t invalidated = 0u;

    if (mgr == NULL || !mgr->initialized) {
        return 0u;
    }
    mgr->generation++;
    if (mgr->generation == 0u) {
        mgr->generation = 1u;
    }
    for (uint32_t i = 0u; i < mgr->capacity; i++) {
        bh_xhci_transaction_t *tx = &mgr->entries[i];
        if (tx->state == (uint8_t)BH_XHCI_TX_PENDING ||
            tx->state == (uint8_t)BH_XHCI_TX_SUBMITTED ||
            tx->state == (uint8_t)BH_XHCI_TX_CANCEL_PENDING) {
            tx->state = (uint8_t)BH_XHCI_TX_CONTROLLER_RESET;
            tx->status = BH_XHCI_ERR_RESET;
            mgr->reset_invalidations++;
            invalidated++;
        }
    }
    return invalidated;
}

uint32_t bh_xhci_tx_on_slot_disconnect(bh_xhci_tx_manager_t *mgr,
                                       uint8_t slot_id)
{
    uint32_t failed = 0u;

    if (mgr == NULL || !mgr->initialized || slot_id == 0u) {
        return 0u;
    }
    for (uint32_t i = 0u; i < mgr->capacity; i++) {
        bh_xhci_transaction_t *tx = &mgr->entries[i];
        if (tx->state != (uint8_t)BH_XHCI_TX_PENDING &&
            tx->state != (uint8_t)BH_XHCI_TX_SUBMITTED &&
            tx->state != (uint8_t)BH_XHCI_TX_CANCEL_PENDING) {
            continue;
        }
        if (tx->slot_id != slot_id) {
            continue;
        }
        tx->state = (uint8_t)BH_XHCI_TX_FAILED;
        tx->status = BH_XHCI_ERR_DISCONNECTED;
        mgr->failed++;
        failed++;
    }
    return failed;
}

const bh_xhci_transaction_t *bh_xhci_tx_find(const bh_xhci_tx_manager_t *mgr,
                                             uint64_t tx_id)
{
    if (mgr == NULL || tx_id == 0u) {
        return NULL;
    }
    for (uint32_t i = 0u; i < mgr->capacity; i++) {
        if (mgr->entries[i].state != (uint8_t)BH_XHCI_TX_FREE &&
            mgr->entries[i].id == tx_id) {
            return &mgr->entries[i];
        }
    }
    return NULL;
}

uint64_t bh_xhci_tx_generation(const bh_xhci_tx_manager_t *mgr)
{
    return (mgr != NULL) ? mgr->generation : 0u;
}

uint32_t bh_xhci_tx_active_count(const bh_xhci_tx_manager_t *mgr)
{
    uint32_t count = 0u;
    if (mgr == NULL || !mgr->initialized) {
        return 0u;
    }
    for (uint32_t i = 0u; i < mgr->capacity; i++) {
        if (mgr->entries[i].state != (uint8_t)BH_XHCI_TX_FREE) {
            count++;
        }
    }
    return count;
}

const char *bh_xhci_tx_state_string(bh_xhci_tx_state_t state)
{
    switch (state) {
    case BH_XHCI_TX_FREE: return "FREE";
    case BH_XHCI_TX_PENDING: return "PENDING";
    case BH_XHCI_TX_SUBMITTED: return "SUBMITTED";
    case BH_XHCI_TX_COMPLETED: return "COMPLETED";
    case BH_XHCI_TX_FAILED: return "FAILED";
    case BH_XHCI_TX_CANCEL_PENDING: return "CANCEL_PENDING";
    case BH_XHCI_TX_CANCELLED: return "CANCELLED";
    case BH_XHCI_TX_CONTROLLER_RESET: return "CONTROLLER_RESET";
    default: return "UNKNOWN";
    }
}
