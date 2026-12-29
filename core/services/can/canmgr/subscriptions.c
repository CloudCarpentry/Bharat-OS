#include "../can_service.h"
#include <lib/base/string.h>
#include <stddef.h>

#define CAN_STD_ID_MAX 0x7FFu
#define CAN_EXT_ID_MAX 0x1FFFFFFFu
#define CAN_CLIENT_SLOT_BITS 4U
#define CAN_CLIENT_SLOT_MASK ((1U << CAN_CLIENT_SLOT_BITS) - 1U)
#define CAN_CLIENT_GENERATION_MAX (UINT32_MAX >> CAN_CLIENT_SLOT_BITS)

_Static_assert(CAN_SVC_MAX_CLIENTS <= (1U << CAN_CLIENT_SLOT_BITS),
               "client ID slot encoding must cover all client slots");

typedef struct {
    can_frame_t frames[CAN_SVC_RX_QUEUE_DEPTH];
    uint8_t head;
    uint8_t tail;
    uint8_t count;
    uint64_t dropped;
} can_client_rx_queue_t;

typedef struct {
    bool in_use;
    bool retired;
    uint32_t generation;
    uint32_t client_id;
    uint64_t owner_id;
    uint32_t rights;
    can_client_rx_queue_t rx;
} can_client_slot_t;

typedef struct {
    bool in_use;
    uint32_t client_id;
    can_filter_t filter;
} can_sub_slot_t;

static can_client_slot_t g_clients[CAN_SVC_MAX_CLIENTS];
static can_sub_slot_t g_subs[CAN_SVC_MAX_FILTERS];
static uint64_t g_total_rx_drops[CAN_CTRL_MAX_CONTROLLERS];

static bool filter_valid(const can_filter_t *filter) {
    if (!filter || (filter->extended_only && !filter->match_extended)) {
        return false;
    }
    return filter->id <= (filter->match_extended ? CAN_EXT_ID_MAX : CAN_STD_ID_MAX) &&
           filter->mask <= (filter->match_extended ? CAN_EXT_ID_MAX : CAN_STD_ID_MAX);
}

bool can_service_validate_frame(const can_frame_t *frame) {
    if (!frame || frame->controller_id >= CAN_CTRL_MAX_CONTROLLERS ||
        frame->kind != CAN_FRAME_DATA || frame->dlc != frame->data_len ||
        frame->data_len > CAN_MAX_DATA_LEN ||
        (frame->is_fd ? frame->data_len > 64U : frame->data_len > 8U) ||
        (!frame->is_fd && (frame->bitrate_switch || frame->error_state_indicator))) {
        return false;
    }
    if (frame->is_extended) {
        return frame->id <= CAN_EXT_ID_MAX;
    }
    return frame->id <= CAN_STD_ID_MAX;
}

static int register_client(uint64_t owner_id,
                           uint32_t rights,
                           uint32_t *out_client_id,
                           bool allow_unowned) {
    if (!out_client_id || (!allow_unowned && owner_id == 0U)) {
        return -1;
    }
    for (uint32_t i = 0U; i < CAN_SVC_MAX_CLIENTS; ++i) {
        if (owner_id != 0U && g_clients[i].in_use &&
            g_clients[i].owner_id == owner_id) {
            return -1;
        }
    }
    for (uint32_t i = 0U; i < CAN_SVC_MAX_CLIENTS; ++i) {
        can_client_slot_t *slot = &g_clients[i];
        if (slot->in_use || slot->retired) {
            continue;
        }
        if (slot->generation >= CAN_CLIENT_GENERATION_MAX) {
            slot->retired = true;
            continue;
        }
        slot->generation++;
        slot->client_id = (slot->generation << CAN_CLIENT_SLOT_BITS) | i;
        slot->owner_id = owner_id;
        slot->rights = rights;
        slot->in_use = true;
        memset(&slot->rx, 0, sizeof(slot->rx));
        *out_client_id = slot->client_id;
        return 0;
    }
    return -1;
}

void can_subs_reset(void) {
    for (uint32_t i = 0U; i < CAN_SVC_MAX_CLIENTS; ++i) {
        uint32_t generation = g_clients[i].generation;
        bool retired = g_clients[i].retired;
        memset(&g_clients[i], 0, sizeof(g_clients[i]));
        g_clients[i].generation = generation;
        g_clients[i].retired = retired;
    }
    memset(g_subs, 0, sizeof(g_subs));
    memset(g_total_rx_drops, 0, sizeof(g_total_rx_drops));
}

int can_subs_register_client_for(uint64_t owner_id,
                                 uint32_t rights,
                                 uint32_t *out_client_id) {
    return register_client(owner_id, rights, out_client_id, false);
}

int can_subs_register_client(uint32_t *out_client_id) {
    return register_client(0U, 0U, out_client_id, true);
}

static can_client_slot_t *client_by_id(uint32_t client_id) {
    if (client_id == 0U) {
        return NULL;
    }
    for (uint32_t i = 0U; i < CAN_SVC_MAX_CLIENTS; ++i) {
        if (g_clients[i].in_use && g_clients[i].client_id == client_id) {
            return &g_clients[i];
        }
    }
    return NULL;
}

static can_client_slot_t *client_by_owner(uint64_t owner_id) {
    if (owner_id == 0U) {
        return NULL;
    }
    for (uint32_t i = 0U; i < CAN_SVC_MAX_CLIENTS; ++i) {
        if (g_clients[i].in_use && g_clients[i].owner_id == owner_id) {
            return &g_clients[i];
        }
    }
    return NULL;
}

bool can_subs_lookup_by_owner(uint64_t owner_id,
                              uint32_t *out_client_id,
                              uint32_t *out_rights) {
    can_client_slot_t *slot = client_by_owner(owner_id);
    if (!slot) {
        return false;
    }
    if (out_client_id) {
        *out_client_id = slot->client_id;
    }
    if (out_rights) {
        *out_rights = slot->rights;
    }
    return true;
}

bool can_subs_client_valid(uint32_t client_id) {
    return client_by_id(client_id) != NULL;
}

static bool filter_equal(const can_filter_t *a, const can_filter_t *b) {
    return a->id == b->id &&
           a->mask == b->mask &&
           a->match_extended == b->match_extended &&
           a->extended_only == b->extended_only;
}

int can_subs_subscribe(uint32_t client_id, const can_filter_t *filter) {
    if (!filter_valid(filter) || !can_subs_client_valid(client_id)) {
        return -1;
    }
    for (uint32_t i = 0U; i < CAN_SVC_MAX_FILTERS; ++i) {
        if (g_subs[i].in_use && g_subs[i].client_id == client_id &&
            filter_equal(&g_subs[i].filter, filter)) {
            return 0;
        }
    }
    for (uint32_t i = 0U; i < CAN_SVC_MAX_FILTERS; ++i) {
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
    if (!filter_valid(filter) || !can_subs_client_valid(client_id)) {
        return -1;
    }
    for (uint32_t i = 0U; i < CAN_SVC_MAX_FILTERS; ++i) {
        if (g_subs[i].in_use && g_subs[i].client_id == client_id &&
            filter_equal(&g_subs[i].filter, filter)) {
            g_subs[i].in_use = false;
            return 0;
        }
    }
    return -1;
}

int can_subs_release_client(uint64_t owner_id, uint32_t client_id) {
    can_client_slot_t *slot = client_by_id(client_id);
    if (!slot || owner_id == 0U || slot->owner_id != owner_id) {
        return -1;
    }
    for (uint32_t i = 0U; i < CAN_SVC_MAX_FILTERS; ++i) {
        if (g_subs[i].in_use && g_subs[i].client_id == client_id) {
            g_subs[i].in_use = false;
        }
    }
    slot->in_use = false;
    slot->owner_id = 0U;
    slot->rights = 0U;
    slot->client_id = 0U;
    memset(&slot->rx, 0, sizeof(slot->rx));
    return 0;
}

int can_subs_receive(uint64_t owner_id, uint32_t client_id, can_frame_t *out_frame) {
    can_client_slot_t *slot = client_by_id(client_id);
    if (!slot || !out_frame || owner_id == 0U || slot->owner_id != owner_id) {
        return -1;
    }
    if (slot->rx.count == 0U) {
        return 0;
    }
    *out_frame = slot->rx.frames[slot->rx.head];
    slot->rx.head = (uint8_t)((slot->rx.head + 1U) % CAN_SVC_RX_QUEUE_DEPTH);
    slot->rx.count--;
    return 1;
}

uint32_t can_subs_receive_depth(uint64_t owner_id, uint32_t client_id) {
    can_client_slot_t *slot = client_by_id(client_id);
    return slot && owner_id != 0U && slot->owner_id == owner_id
        ? slot->rx.count : 0U;
}

uint64_t can_subs_receive_drops(uint64_t owner_id, uint32_t client_id) {
    can_client_slot_t *slot = client_by_id(client_id);
    return slot && owner_id != 0U && slot->owner_id == owner_id
        ? slot->rx.dropped : 0U;
}

uint64_t can_subs_total_receive_drops(uint8_t controller_id) {
    return controller_id < CAN_CTRL_MAX_CONTROLLERS
        ? g_total_rx_drops[controller_id] : 0U;
}

int can_subs_dispatch_rx(const can_frame_t *frame,
                         can_client_deliver_fn_t deliver_fn,
                         void *ctx) {
    if (!can_service_validate_frame(frame)) {
        return -1;
    }
    int delivered = 0;
    bool overflow = false;
    for (uint32_t i = 0U; i < CAN_SVC_MAX_CLIENTS; ++i) {
        can_client_slot_t *client = &g_clients[i];
        if (!client->in_use) {
            continue;
        }
        bool matched = false;
        for (uint32_t j = 0U; j < CAN_SVC_MAX_FILTERS; ++j) {
            if (g_subs[j].in_use && g_subs[j].client_id == client->client_id &&
                can_filter_match(&g_subs[j].filter, frame)) {
                matched = true;
                break;
            }
        }
        if (!matched) {
            continue;
        }
        if (deliver_fn) {
            deliver_fn(client->client_id, frame, ctx);
            delivered++;
            continue;
        }
        if (client->rx.count >= CAN_SVC_RX_QUEUE_DEPTH) {
            if (client->rx.dropped != UINT64_MAX) {
                client->rx.dropped++;
            }
            uint64_t *total_drops = &g_total_rx_drops[frame->controller_id];
            if (*total_drops != UINT64_MAX) {
                (*total_drops)++;
            }
            overflow = true;
            continue;
        }
        client->rx.frames[client->rx.tail] = *frame;
        client->rx.tail = (uint8_t)((client->rx.tail + 1U) % CAN_SVC_RX_QUEUE_DEPTH);
        client->rx.count++;
        delivered++;
    }
    return overflow ? -1 : delivered;
}
