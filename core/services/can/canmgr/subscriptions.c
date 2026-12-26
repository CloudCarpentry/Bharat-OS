#include "../can_service.h"
#include <stddef.h>
#include <string.h>

#define CAN_STD_ID_MAX 0x7FFu
#define CAN_EXT_ID_MAX 0x1FFFFFFFu

typedef struct {
    bool in_use;
    uint32_t client_id;
    uint32_t owner_id;
    uint32_t rights;
} can_client_slot_t;

typedef struct {
    bool in_use;
    uint32_t client_id;
    can_filter_t filter;
} can_sub_slot_t;

static can_client_slot_t g_clients[CAN_SVC_MAX_CLIENTS];
static can_sub_slot_t g_subs[CAN_SVC_MAX_FILTERS];
static uint32_t g_next_client_id = 1u;

bool can_service_validate_frame(const can_frame_t *frame) {
    if (!frame) {
        return false;
    }
    if (frame->controller_id >= CAN_CTRL_MAX_CONTROLLERS) {
        return false;
    }
    if (frame->data_len > CAN_MAX_DATA_LEN) {
        return false;
    }
    if (!frame->is_fd && frame->data_len > 8u) {
        return false;
    }
    if (frame->is_extended) {
        if (frame->id > CAN_EXT_ID_MAX) {
            return false;
        }
    } else {
        if (frame->id > CAN_STD_ID_MAX) {
            return false;
        }
    }
    return true;
}

void can_subs_reset(void) {
    memset(g_clients, 0, sizeof(g_clients));
    memset(g_subs, 0, sizeof(g_subs));
    g_next_client_id = 1u;
}

int can_subs_register_client_for(uint32_t owner_id, uint32_t rights, uint32_t *out_client_id) {
    if (!out_client_id || owner_id == 0u) {
        return -1;
    }
    /* One registered slot per kernel-verified owner_id. */
    for (int i = 0; i < CAN_SVC_MAX_CLIENTS; i++) {
        if (g_clients[i].in_use && g_clients[i].owner_id == owner_id) {
            return -1;
        }
    }
    for (int i = 0; i < CAN_SVC_MAX_CLIENTS; i++) {
        if (!g_clients[i].in_use) {
            uint32_t cid = g_next_client_id++;
            if (g_next_client_id == 0u) {
                g_next_client_id = 1u;
            }
            g_clients[i].in_use = true;
            g_clients[i].client_id = cid;
            g_clients[i].owner_id = owner_id;
            g_clients[i].rights = rights;
            *out_client_id = cid;
            return 0;
        }
    }
    return -1;
}

int can_subs_register_client(uint32_t *out_client_id) {
    if (!out_client_id) {
        return -1;
    }
    /* Test/internal convenience registration with zero privileged rights. */
    for (int i = 0; i < CAN_SVC_MAX_CLIENTS; i++) {
        if (!g_clients[i].in_use) {
            uint32_t cid = g_next_client_id++;
            if (g_next_client_id == 0u) {
                g_next_client_id = 1u;
            }
            g_clients[i].in_use = true;
            g_clients[i].client_id = cid;
            g_clients[i].owner_id = 0u;
            g_clients[i].rights = 0u;
            *out_client_id = cid;
            return 0;
        }
    }
    return -1;
}

bool can_subs_lookup_by_owner(uint32_t owner_id, uint32_t *out_client_id, uint32_t *out_rights) {
    if (owner_id == 0u) {
        return false;
    }
    for (int i = 0; i < CAN_SVC_MAX_CLIENTS; i++) {
        if (g_clients[i].in_use && g_clients[i].owner_id == owner_id) {
            if (out_client_id) *out_client_id = g_clients[i].client_id;
            if (out_rights) *out_rights = g_clients[i].rights;
            return true;
        }
    }
    return false;
}

bool can_subs_client_valid(uint32_t client_id) {
    if (client_id == 0u) {
        return false;
    }
    for (int i = 0; i < CAN_SVC_MAX_CLIENTS; i++) {
        if (g_clients[i].in_use && g_clients[i].client_id == client_id) {
            return true;
        }
    }
    return false;
}

static bool filter_equal(const can_filter_t *a, const can_filter_t *b) {
    return a->id == b->id &&
           a->mask == b->mask &&
           a->match_extended == b->match_extended &&
           a->extended_only == b->extended_only;
}

int can_subs_subscribe(uint32_t client_id, const can_filter_t *filter) {
    if (!filter || !can_subs_client_valid(client_id)) {
        return -1;
    }
    /* Idempotent duplicate check */
    for (int i = 0; i < CAN_SVC_MAX_FILTERS; i++) {
        if (g_subs[i].in_use &&
            g_subs[i].client_id == client_id &&
            filter_equal(&g_subs[i].filter, filter)) {
            return 0;
        }
    }
    for (int i = 0; i < CAN_SVC_MAX_FILTERS; i++) {
        if (!g_subs[i].in_use) {
            g_subs[i].in_use = true;
            g_subs[i].client_id = client_id;
            g_subs[i].filter = *filter;
            return 0;
        }
    }
    return -1;
}

int can_subs_unsubscribe(uint32_t client_id, const can_filter_t *filter) {
    if (!filter || !can_subs_client_valid(client_id)) {
        return -1;
    }
    for (int i = 0; i < CAN_SVC_MAX_FILTERS; i++) {
        if (g_subs[i].in_use &&
            g_subs[i].client_id == client_id &&
            filter_equal(&g_subs[i].filter, filter)) {
            g_subs[i].in_use = false;
            return 0;
        }
    }
    return -1;
}

int can_subs_dispatch_rx(const can_frame_t *frame,
                         can_client_deliver_fn_t deliver_fn, void *ctx) {
    if (!can_service_validate_frame(frame)) {
        return -1;
    }
    int delivered = 0;
    for (int i = 0; i < CAN_SVC_MAX_FILTERS; i++) {
        if (g_subs[i].in_use && can_filter_match(&g_subs[i].filter, frame)) {
            if (deliver_fn) {
                deliver_fn(g_subs[i].client_id, frame, ctx);
            }
            delivered++;
        }
    }
    return delivered;
}
