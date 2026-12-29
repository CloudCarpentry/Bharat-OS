#include "bharat/can_client/can_client.h"

#include <stddef.h>

static void can_mem_zero(void *dst, size_t len) {
    uint8_t *p = (uint8_t *)dst;
    for (size_t i = 0U; i < len; ++i) {
        p[i] = 0U;
    }
}

#define memset(ptr, val, sz) can_mem_zero((ptr), (sz))

static bool filter_equals(const can_filter_t *a, const can_filter_t *b) {
    return a->id == b->id &&
           a->mask == b->mask &&
           a->match_extended == b->match_extended &&
           a->extended_only == b->extended_only;
}

static bool frame_is_valid_basic(const can_frame_t *frame) {
    if (!frame) {
        return false;
    }
    if (frame->controller_id >= BH_CAN_MAX_CONTROLLERS) {
        return false;
    }
    if (frame->data_len > CAN_MAX_DATA_LEN) {
        return false;
    }
    if (!frame->is_fd && frame->data_len > 8U) {
        return false;
    }
    if (frame->is_extended) {
        if (frame->id > 0x1FFFFFFFU) {
            return false;
        }
    } else if (frame->id > 0x7FFU) {
        return false;
    }
    return true;
}

static bh_status_t map_service_error(int32_t svc_status) {
    if (svc_status == 0) {
        return BH_OK;
    }
    if (svc_status == -2) {
        return BH_ERR_TRY_AGAIN;
    }
    if (svc_status == -3) {
        return BH_ERR_TIMEOUT;
    }
    if (svc_status == -1 || svc_status == -4 || svc_status == -13) {
        return BH_ERR_ACCESS_DENIED;
    }
    return BH_ERR_INTERNAL;
}

static bh_status_t invoke_transport(bh_can_client_t *client,
                                    const bh_can_rpc_req_t *req,
                                    bh_can_rpc_resp_t *resp,
                                    uint32_t timeout_ms) {
    if (!client || !client->transport || !client->transport->call) {
        return BH_ERR_NOT_SUPPORTED;
    }
    uint32_t eff_timeout = timeout_ms ? timeout_ms : client->default_timeout_ms;
    bh_status_t st = client->transport->call(client->transport_ctx, req, resp, eff_timeout);
    if (st == BH_ERR_TIMEOUT) {
        client->stats.timeouts++;
    }
    return st;
}

bh_status_t bh_can_client_init(bh_can_client_t *client,
                               const bh_can_transport_ops_t *transport,
                               void *transport_ctx,
                               bh_can_rx_slot_t *rx_ring,
                               uint32_t rx_capacity,
                               uint32_t default_timeout_ms) {
    if (!client || !rx_ring || rx_capacity == 0U) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    memset(client, 0, sizeof(*client));
    client->transport = transport;
    client->transport_ctx = transport_ctx;
    client->rx_ring = rx_ring;
    client->rx_capacity = rx_capacity;
    client->default_timeout_ms = default_timeout_ms ? default_timeout_ms : 100U;
    client->service_generation = 1U;
    return BH_OK;
}

bh_status_t bh_can_client_connect(bh_can_client_t *client) {
    if (!client) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!client->transport || !client->transport->call) {
        return BH_ERR_NOT_SUPPORTED;
    }
    client->connected = true;
    return BH_OK;
}

bh_status_t bh_can_client_register(bh_can_client_t *client) {
    if (!client) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!client->connected) {
        bh_status_t st = bh_can_client_connect(client);
        if (st != BH_OK) {
            return st;
        }
    }
    bh_can_rpc_req_t req;
    bh_can_rpc_resp_t resp;
    memset(&req, 0, sizeof(req));
    memset(&resp, 0, sizeof(resp));
    req.op = BH_CAN_RPC_OP_REGISTER_CLIENT;

    bh_status_t st = invoke_transport(client, &req, &resp, client->default_timeout_ms);
    if (st != BH_OK) {
        return st;
    }
    if (resp.status != 0 || resp.register_res.client_id == 0U) {
        return map_service_error(resp.status);
    }
    client->client_id = resp.register_res.client_id;
    client->registered = true;
    return BH_OK;
}

bh_status_t bh_can_client_release(bh_can_client_t *client) {
    if (!client) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    client->registered = false;
    client->connected = false;
    client->client_id = 0U;
    client->rx_head = 0U;
    client->rx_tail = 0U;
    client->rx_count = 0U;
    memset(client->filter_active, 0, sizeof(client->filter_active));
    client->filter_count = 0U;
    return BH_OK;
}

bh_status_t bh_can_client_select_controller(bh_can_client_t *client,
                                            uint8_t controller_id) {
    if (!client || controller_id >= BH_CAN_MAX_CONTROLLERS) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    client->controller_id = controller_id;
    return BH_OK;
}

bh_status_t bh_can_client_subscribe(bh_can_client_t *client,
                                    const can_filter_t *filter) {
    if (!client || !filter) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!client->registered) {
        return BH_ERR_BAD_STATE;
    }

    int free_idx = -1;
    for (uint32_t i = 0U; i < BH_CAN_CLIENT_MAX_FILTERS; ++i) {
        if (client->filter_active[i]) {
            if (filter_equals(&client->filters[i], filter)) {
                return BH_OK;
            }
        } else if (free_idx < 0) {
            free_idx = (int)i;
        }
    }
    if (free_idx < 0) {
        return BH_ERR_BUFFER_FULL;
    }

    bh_can_rpc_req_t req;
    bh_can_rpc_resp_t resp;
    memset(&req, 0, sizeof(req));
    memset(&resp, 0, sizeof(resp));
    req.op = BH_CAN_RPC_OP_SUBSCRIBE_FILTER;
    req.client_id = client->client_id;
    req.subscribe.filter = *filter;

    bh_status_t st = invoke_transport(client, &req, &resp, client->default_timeout_ms);
    if (st != BH_OK) {
        return st;
    }
    if (resp.status != 0) {
        return map_service_error(resp.status);
    }

    client->filters[free_idx] = *filter;
    client->filter_active[free_idx] = true;
    client->filter_count++;
    return BH_OK;
}

bh_status_t bh_can_client_unsubscribe(bh_can_client_t *client,
                                      const can_filter_t *filter) {
    if (!client || !filter) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!client->registered) {
        return BH_ERR_BAD_STATE;
    }

    bh_can_rpc_req_t req;
    bh_can_rpc_resp_t resp;
    memset(&req, 0, sizeof(req));
    memset(&resp, 0, sizeof(resp));
    req.op = BH_CAN_RPC_OP_UNSUBSCRIBE_FILTER;
    req.client_id = client->client_id;
    req.unsubscribe.filter = *filter;

    bh_status_t st = invoke_transport(client, &req, &resp, client->default_timeout_ms);
    if (st != BH_OK) {
        return st;
    }
    if (resp.status != 0) {
        return map_service_error(resp.status);
    }

    for (uint32_t i = 0U; i < BH_CAN_CLIENT_MAX_FILTERS; ++i) {
        if (client->filter_active[i] && filter_equals(&client->filters[i], filter)) {
            client->filter_active[i] = false;
            if (client->filter_count > 0U) {
                client->filter_count--;
            }
            break;
        }
    }
    return BH_OK;
}

bh_status_t bh_can_client_send(bh_can_client_t *client,
                               const can_frame_t *frame,
                               bh_can_tx_priority_t priority,
                               uint32_t timeout_ms) {
    if (!client || !frame) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!client->registered) {
        return BH_ERR_BAD_STATE;
    }

    can_frame_t tx = *frame;
    if (tx.controller_id == 0U && client->controller_id != 0U) {
        tx.controller_id = client->controller_id;
    }
    if (!frame_is_valid_basic(&tx)) {
        client->stats.tx_failures++;
        return BH_ERR_INVALID_ARGUMENT;
    }

    bh_can_rpc_req_t req;
    bh_can_rpc_resp_t resp;
    memset(&req, 0, sizeof(req));
    memset(&resp, 0, sizeof(resp));
    req.op = BH_CAN_RPC_OP_TRANSMIT_FRAME;
    req.client_id = client->client_id;
    req.transmit.frame = tx;
    req.transmit.priority = priority;

    bh_status_t st = invoke_transport(client, &req, &resp, timeout_ms);
    if (st != BH_OK) {
        client->stats.tx_failures++;
        return st;
    }
    if (resp.status != 0) {
        client->stats.tx_failures++;
        return map_service_error(resp.status);
    }
    client->stats.tx_frames++;
    return BH_OK;
}

bh_status_t bh_can_client_deliver_rx(bh_can_client_t *client,
                                     const can_frame_t *frame,
                                     uint64_t timestamp_us) {
    if (!client || !frame || !client->rx_ring || client->rx_capacity == 0U) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!frame_is_valid_basic(frame)) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (client->rx_count >= client->rx_capacity) {
        client->stats.rx_drops_overflow++;
        return BH_ERR_BUFFER_FULL;
    }

    client->rx_ring[client->rx_tail].frame = *frame;
    client->rx_ring[client->rx_tail].rx_timestamp_us = timestamp_us;
    client->rx_tail = (client->rx_tail + 1U) % client->rx_capacity;
    client->rx_count++;
    client->stats.rx_frames++;
    return BH_OK;
}

bh_status_t bh_can_client_recv(bh_can_client_t *client,
                               can_frame_t *out_frame,
                               uint64_t *out_timestamp_us) {
    if (!client || !out_frame || !client->rx_ring) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (client->rx_count == 0U) {
        return BH_ERR_TRY_AGAIN;
    }

    *out_frame = client->rx_ring[client->rx_head].frame;
    if (out_timestamp_us) {
        *out_timestamp_us = client->rx_ring[client->rx_head].rx_timestamp_us;
    }
    client->rx_head = (client->rx_head + 1U) % client->rx_capacity;
    client->rx_count--;
    return BH_OK;
}

bh_status_t bh_can_client_query_state(bh_can_client_t *client,
                                      bh_can_ctrl_state_t *out_state) {
    if (!client || !out_state) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!client->registered) {
        return BH_ERR_BAD_STATE;
    }

    bh_can_rpc_req_t req;
    bh_can_rpc_resp_t resp;
    memset(&req, 0, sizeof(req));
    memset(&resp, 0, sizeof(resp));
    req.op = BH_CAN_RPC_OP_QUERY_STATE;
    req.client_id = client->client_id;
    req.query.controller_id = client->controller_id;

    bh_status_t st = invoke_transport(client, &req, &resp, client->default_timeout_ms);
    if (st != BH_OK) {
        return st;
    }
    if (resp.status != 0) {
        return map_service_error(resp.status);
    }
    *out_state = resp.state.state;
    if (*out_state == BH_CAN_CTRL_BUS_OFF) {
        client->stats.controller_bus_offs++;
    }
    return BH_OK;
}

bh_status_t bh_can_client_query_stats(bh_can_client_t *client,
                                      bh_can_ctrl_stats_t *out_stats) {
    if (!client || !out_stats) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!client->registered) {
        return BH_ERR_BAD_STATE;
    }

    bh_can_rpc_req_t req;
    bh_can_rpc_resp_t resp;
    memset(&req, 0, sizeof(req));
    memset(&resp, 0, sizeof(resp));
    req.op = BH_CAN_RPC_OP_QUERY_STATS;
    req.client_id = client->client_id;
    req.query.controller_id = client->controller_id;

    bh_status_t st = invoke_transport(client, &req, &resp, client->default_timeout_ms);
    if (st != BH_OK) {
        return st;
    }
    if (resp.status != 0) {
        return map_service_error(resp.status);
    }
    *out_stats = resp.stats.stats;
    return BH_OK;
}

bh_status_t bh_can_client_handle_service_restart(bh_can_client_t *client,
                                                 uint32_t new_generation) {
    if (!client) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    client->stats.service_restarts++;
    client->service_generation = new_generation;
    client->registered = false;
    client->client_id = 0U;

    bh_status_t st = bh_can_client_register(client);
    if (st != BH_OK) {
        return st;
    }

    /* Replay previously active filters onto the restarted service. */
    for (uint32_t i = 0U; i < BH_CAN_CLIENT_MAX_FILTERS; ++i) {
        if (!client->filter_active[i]) {
            continue;
        }
        bh_can_rpc_req_t req;
        bh_can_rpc_resp_t resp;
        memset(&req, 0, sizeof(req));
        memset(&resp, 0, sizeof(resp));
        req.op = BH_CAN_RPC_OP_SUBSCRIBE_FILTER;
        req.client_id = client->client_id;
        req.subscribe.filter = client->filters[i];

        st = invoke_transport(client, &req, &resp, client->default_timeout_ms);
        if (st != BH_OK) {
            return st;
        }
        if (resp.status != 0) {
            return map_service_error(resp.status);
        }
    }
    return BH_OK;
}

void bh_can_client_get_client_stats(const bh_can_client_t *client,
                                    bh_can_client_stats_t *out_stats) {
    if (!client || !out_stats) {
        return;
    }
    *out_stats = client->stats;
}
