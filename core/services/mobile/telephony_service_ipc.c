#include "telephony_service_ipc.h"
#include <string.h>

bh_tel_status_t bh_tel_server_init(bh_tel_server_t *srv,
                                   bh_modem_clock_ms_fn clock_ms,
                                   void *clock_ctx) {
    if (!srv) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    memset(srv, 0, sizeof(*srv));
    bh_tel_status_t st = bh_sim_cell_init(&srv->sim, clock_ms, clock_ctx);
    if (st == BH_TEL_OK) {
        srv->running = 1U;
    }
    return st;
}

bh_tel_status_t bh_tel_server_grant_client(bh_tel_server_t *srv,
                                           uint64_t sender_pid,
                                           uint32_t caps) {
    if (!srv || sender_pid == 0U) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    int free_idx = -1;
    for (uint32_t i = 0U; i < BH_TEL_MAX_CLIENTS; ++i) {
        if (srv->acl[i].active && srv->acl[i].sender_pid == sender_pid) {
            srv->acl[i].granted_caps = caps;
            return BH_TEL_OK;
        }
        if (!srv->acl[i].active && free_idx < 0) {
            free_idx = (int)i;
        }
    }
    if (free_idx < 0) {
        return BH_TEL_ERR_BUSY;
    }
    srv->acl[free_idx].sender_pid = sender_pid;
    srv->acl[free_idx].granted_caps = caps;
    srv->acl[free_idx].active = 1U;
    return BH_TEL_OK;
}

void bh_tel_server_revoke_client(bh_tel_server_t *srv, uint64_t sender_pid) {
    if (!srv || sender_pid == 0U) {
        return;
    }
    for (uint32_t i = 0U; i < BH_TEL_MAX_CLIENTS; ++i) {
        if (srv->acl[i].active && srv->acl[i].sender_pid == sender_pid) {
            memset(&srv->acl[i], 0, sizeof(srv->acl[i]));
        }
    }
}

static uint32_t lookup_kernel_caps(const bh_tel_server_t *srv, uint64_t sender_pid) {
    if (!srv || sender_pid == 0U) {
        return 0U;
    }
    for (uint32_t i = 0U; i < BH_TEL_MAX_CLIENTS; ++i) {
        if (srv->acl[i].active && srv->acl[i].sender_pid == sender_pid) {
            return srv->acl[i].granted_caps;
        }
    }
    return 0U;
}

bh_tel_status_t bh_tel_server_handle_request(bh_tel_server_t *srv,
                                             uint64_t kernel_sender_pid,
                                             const bh_tel_msg_header_t *req_hdr,
                                             const void *req_payload,
                                             uint32_t req_len,
                                             bh_tel_msg_header_t *resp_hdr,
                                             void *resp_payload,
                                             uint32_t resp_cap,
                                             uint32_t *resp_len) {
    if (!srv || !req_hdr || !resp_hdr || !resp_len) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    if (!srv->running) {
        memset(resp_hdr, 0, sizeof(*resp_hdr));
        resp_hdr->abi_version = BH_TELEPHONY_ABI_VERSION;
        resp_hdr->opcode = req_hdr->opcode;
        resp_hdr->seq_id = req_hdr->seq_id;
        resp_hdr->status = BH_TEL_ERR_MODEM_DOWN;
        *resp_len = 0U;
        return BH_TEL_ERR_MODEM_DOWN;
    }
    if (req_len > BH_TEL_MAX_WIRE_PAYLOAD) {
        memset(resp_hdr, 0, sizeof(*resp_hdr));
        resp_hdr->abi_version = BH_TELEPHONY_ABI_VERSION;
        resp_hdr->opcode = req_hdr->opcode;
        resp_hdr->seq_id = req_hdr->seq_id;
        resp_hdr->status = BH_TEL_ERR_INVALID_ARG;
        *resp_len = 0U;
        return BH_TEL_ERR_INVALID_ARG;
    }

    /* Never trust client-supplied flags/caps; derive from kernel_sender_pid ACL */
    const uint32_t derived_caps = lookup_kernel_caps(srv, kernel_sender_pid);

    uint8_t scratch[BH_TEL_MAX_WIRE_PAYLOAD];
    uint32_t out_len = 0U;
    bh_tel_status_t st = bh_tel_ipc_dispatch(
        &srv->sim, derived_caps, req_hdr, req_payload, req_len, resp_hdr, scratch, &out_len
    );
    if (out_len > resp_cap || (out_len > 0U && !resp_payload)) {
        resp_hdr->status = BH_TEL_ERR_INVALID_ARG;
        resp_hdr->payload_bytes = 0U;
        *resp_len = 0U;
        return BH_TEL_ERR_INVALID_ARG;
    }
    if (out_len > 0U) {
        memcpy(resp_payload, scratch, out_len);
    }
    *resp_len = out_len;
    return st;
}
