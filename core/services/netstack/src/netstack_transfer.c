#include "netstack_transfer.h"
#include <stddef.h>
#include <bharat/runtime/freestanding_string.h>

typedef struct {
    uint8_t active;
    uint8_t rights;
    uint16_t gen;
    uint32_t cap_handle;
    uint16_t size;
    uint16_t reserved;
    uint64_t owner_id;
    uint8_t data[NETSTACK_TRANSFER_MAX_SIZE];
} transfer_slot_t;

static transfer_slot_t g_slots[NETSTACK_TRANSFER_MAX_SLOTS];
static uint16_t g_next_gen = 2u;
static netstack_transfer_cap_check_t g_check;

void netstack_transfer_init(const netstack_transfer_cap_check_t *check) {
    memset(g_slots, 0, sizeof(g_slots));
    g_next_gen = 2u;
    if (check) {
        g_check = *check;
    } else {
        memset(&g_check, 0, sizeof(g_check));
    }
}

static uint32_t make_token(uint32_t index, uint16_t gen) {
    return ((index + 1u) << 16) | (uint32_t)gen;
}

static transfer_slot_t *lookup_slot(uint32_t token, uint32_t *out_index) {
    uint32_t index = (token >> 16);
    if (index == 0u || index > NETSTACK_TRANSFER_MAX_SLOTS) {
        return NULL;
    }
    index--;
    transfer_slot_t *slot = &g_slots[index];
    if (!slot->active || slot->gen != (uint16_t)(token & 0xFFFFu)) {
        return NULL;
    }
    if (out_index) {
        *out_index = index;
    }
    return slot;
}

static int32_t validate_slot(transfer_slot_t *slot, uint64_t caller_id,
                             uint32_t required_rights) {
    if (!slot || !slot->active) {
        return NETSTACK_IPC_ERR_STATE;
    }
    if (slot->owner_id != caller_id) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    if ((slot->rights & required_rights) != required_rights) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    if (slot->cap_handle == 0u || !g_check.check) {
        memset(slot, 0, sizeof(*slot));
        return NETSTACK_IPC_ERR_DENIED;
    }
    int32_t cap_st = g_check.check(g_check.ctx, slot->cap_handle, slot->owner_id,
                                   slot->rights);
    if (cap_st != NETSTACK_IPC_OK) {
        /* Revoked/stale capability invalidates the transfer slot. */
        memset(slot, 0, sizeof(*slot));
        return NETSTACK_IPC_ERR_DENIED;
    }
    return NETSTACK_IPC_OK;
}

static int32_t check_bounds(const transfer_slot_t *slot, uint16_t offset, uint16_t len) {
    uint32_t end = (uint32_t)offset + (uint32_t)len;
    if (end < (uint32_t)offset || end > (uint32_t)slot->size) {
        return NETSTACK_IPC_ERR_INVALID;
    }
    return NETSTACK_IPC_OK;
}

uint32_t netstack_transfer_register(uint64_t owner_id, uint32_t cap_handle,
                                    uint16_t size, uint32_t rights) {
    if (owner_id == 0ULL || cap_handle == 0u || size == 0u ||
        size > NETSTACK_TRANSFER_MAX_SIZE ||
        (rights & (NETSTACK_TRANSFER_READ | NETSTACK_TRANSFER_WRITE)) == 0u) {
        return 0u;
    }
    for (uint32_t i = 0; i < NETSTACK_TRANSFER_MAX_SLOTS; i++) {
        transfer_slot_t *slot = &g_slots[i];
        if (slot->active) {
            continue;
        }
        if (!g_check.check) {
            return 0u;
        }
        if (g_check.check(g_check.ctx, cap_handle, owner_id, rights) != NETSTACK_IPC_OK) {
            return 0u;
        }
        memset(slot, 0, sizeof(*slot));
        slot->active = 1u;
        slot->rights = (uint8_t)rights;
        slot->gen = g_next_gen++;
        if (g_next_gen == 0u) {
            g_next_gen = 2u;
        }
        slot->cap_handle = cap_handle;
        slot->size = size;
        slot->owner_id = owner_id;
        return make_token(i, slot->gen);
    }
    return 0u;
}

int32_t netstack_transfer_release(uint64_t caller_id, uint32_t token) {
    transfer_slot_t *slot = lookup_slot(token, NULL);
    if (!slot) {
        return NETSTACK_IPC_ERR_STATE;
    }
    if (slot->owner_id != caller_id) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    memset(slot, 0, sizeof(*slot));
    return NETSTACK_IPC_OK;
}

int32_t netstack_transfer_validate(uint64_t caller_id, uint32_t token,
                                   uint16_t offset, uint16_t len, uint32_t required_rights) {
    transfer_slot_t *slot = lookup_slot(token, NULL);
    if (!slot) {
        return NETSTACK_IPC_ERR_STATE;
    }
    int32_t st = validate_slot(slot, caller_id, required_rights);
    if (st != NETSTACK_IPC_OK) {
        return st;
    }
    return check_bounds(slot, offset, len);
}

int32_t netstack_transfer_service_read(uint64_t caller_id, uint32_t token,
                                       uint16_t offset, uint8_t *dst, uint16_t len) {
    if (!dst && len > 0u) {
        return NETSTACK_IPC_ERR_INVALID;
    }
    transfer_slot_t *slot = lookup_slot(token, NULL);
    if (!slot) {
        return NETSTACK_IPC_ERR_STATE;
    }
    int32_t st = validate_slot(slot, caller_id, NETSTACK_TRANSFER_READ);
    if (st != NETSTACK_IPC_OK) {
        return st;
    }
    st = check_bounds(slot, offset, len);
    if (st != NETSTACK_IPC_OK) {
        return st;
    }
    if (len > 0u) {
        memcpy(dst, &slot->data[offset], len);
    }
    return NETSTACK_IPC_OK;
}

int32_t netstack_transfer_service_write(uint64_t caller_id, uint32_t token,
                                        uint16_t offset, const uint8_t *src, uint16_t len) {
    if (!src && len > 0u) {
        return NETSTACK_IPC_ERR_INVALID;
    }
    transfer_slot_t *slot = lookup_slot(token, NULL);
    if (!slot) {
        return NETSTACK_IPC_ERR_STATE;
    }
    int32_t st = validate_slot(slot, caller_id, NETSTACK_TRANSFER_WRITE);
    if (st != NETSTACK_IPC_OK) {
        return st;
    }
    st = check_bounds(slot, offset, len);
    if (st != NETSTACK_IPC_OK) {
        return st;
    }
    if (len > 0u) {
        memcpy(&slot->data[offset], src, len);
    }
    return NETSTACK_IPC_OK;
}

int32_t netstack_transfer_client_write(uint64_t owner_id, uint32_t token,
                                       uint16_t offset, const uint8_t *src, uint16_t len) {
    if (!src && len > 0u) {
        return NETSTACK_IPC_ERR_INVALID;
    }
    transfer_slot_t *slot = lookup_slot(token, NULL);
    if (!slot) {
        return NETSTACK_IPC_ERR_STATE;
    }
    int32_t st = validate_slot(slot, owner_id, 0u);
    if (st != NETSTACK_IPC_OK) {
        return st;
    }
    st = check_bounds(slot, offset, len);
    if (st != NETSTACK_IPC_OK) {
        return st;
    }
    if (len > 0u) {
        memcpy(&slot->data[offset], src, len);
    }
    return NETSTACK_IPC_OK;
}

int32_t netstack_transfer_client_read(uint64_t owner_id, uint32_t token,
                                      uint16_t offset, uint8_t *dst, uint16_t len) {
    if (!dst && len > 0u) {
        return NETSTACK_IPC_ERR_INVALID;
    }
    transfer_slot_t *slot = lookup_slot(token, NULL);
    if (!slot) {
        return NETSTACK_IPC_ERR_STATE;
    }
    int32_t st = validate_slot(slot, owner_id, 0u);
    if (st != NETSTACK_IPC_OK) {
        return st;
    }
    st = check_bounds(slot, offset, len);
    if (st != NETSTACK_IPC_OK) {
        return st;
    }
    if (len > 0u) {
        memcpy(dst, &slot->data[offset], len);
    }
    return NETSTACK_IPC_OK;
}
