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

bh_tel_status_t bh_tel_server_grant_client_identity(bh_tel_server_t *srv,
                                                    uint64_t sender_pid,
                                                    uint64_t process_object_id,
                                                    uint64_t boot_session_id,
                                                    uint32_t caps) {
    if (!srv || sender_pid == 0U) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    int free_idx = -1;
    for (uint32_t i = 0U; i < BH_TEL_MAX_CLIENTS; ++i) {
        if (srv->acl[i].active && srv->acl[i].sender_pid == sender_pid) {
            srv->acl[i].process_object_id = process_object_id;
            srv->acl[i].boot_session_id = boot_session_id;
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
    srv->acl[free_idx].process_object_id = process_object_id;
    srv->acl[free_idx].boot_session_id = boot_session_id;
    srv->acl[free_idx].granted_caps = caps;
    srv->acl[free_idx].active = 1U;
    return BH_TEL_OK;
}

bh_tel_status_t bh_tel_server_grant_client(bh_tel_server_t *srv,
                                           uint64_t sender_pid,
                                           uint32_t caps) {
    return bh_tel_server_grant_client_identity(srv, sender_pid, 0U, 0U, caps);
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
    for (uint32_t i = 0U; i < BH_TEL_MAX_SMS_SESSIONS; ++i) {
        if (srv->sms_tx[i].active && srv->sms_tx[i].sender_pid == sender_pid) {
            memset(&srv->sms_tx[i], 0, sizeof(srv->sms_tx[i]));
        }
    }
}

static uint32_t lookup_and_validate_caps(bh_tel_server_t *srv,
                                         uint64_t sender_pid,
                                         uint64_t process_object_id,
                                         uint64_t boot_session_id) {
    if (!srv || sender_pid == 0U) {
        return 0U;
    }
    for (uint32_t i = 0U; i < BH_TEL_MAX_CLIENTS; ++i) {
        if (srv->acl[i].active && srv->acl[i].sender_pid == sender_pid) {
            /* Prevent PID reuse from inheriting old client authorization; evict stale entry */
            if ((srv->acl[i].process_object_id != 0U && process_object_id != 0U &&
                 srv->acl[i].process_object_id != process_object_id) ||
                (srv->acl[i].boot_session_id != 0U && boot_session_id != 0U &&
                 srv->acl[i].boot_session_id != boot_session_id)) {
                memset(&srv->acl[i], 0, sizeof(srv->acl[i]));
                return 0U;
            }
            return srv->acl[i].granted_caps;
        }
    }
    return 0U;
}

static uint64_t sim_now_ms(const bh_tel_server_t *srv) {
    if (srv && srv->sim.backend.clock_ms) {
        return srv->sim.backend.clock_ms(srv->sim.backend.clock_ctx);
    }
    return 0ULL;
}

static void expire_sms_sessions(bh_tel_server_t *srv, uint64_t now_ms) {
    if (!srv || now_ms == 0ULL) {
        return;
    }
    for (uint32_t i = 0U; i < BH_TEL_MAX_SMS_SESSIONS; ++i) {
        if (srv->sms_tx[i].active && srv->sms_tx[i].started_ms > 0ULL &&
            now_ms > srv->sms_tx[i].started_ms &&
            (now_ms - srv->sms_tx[i].started_ms) > BH_TEL_SMS_SESSION_TIMEOUT_MS) {
            memset(&srv->sms_tx[i], 0, sizeof(srv->sms_tx[i]));
        }
    }
}

static bh_tel_sms_assembly_t *find_or_alloc_sms_session(bh_tel_server_t *srv,
                                                        uint64_t sender_pid,
                                                        uint64_t process_object_id,
                                                        uint8_t create_new) {
    int free_idx = -1;
    for (uint32_t i = 0U; i < BH_TEL_MAX_SMS_SESSIONS; ++i) {
        if (srv->sms_tx[i].active &&
            srv->sms_tx[i].sender_pid == sender_pid &&
            srv->sms_tx[i].process_object_id == process_object_id) {
            return &srv->sms_tx[i];
        }
        if (!srv->sms_tx[i].active && free_idx < 0) {
            free_idx = (int)i;
        }
    }
    if (create_new && free_idx >= 0) {
        return &srv->sms_tx[free_idx];
    }
    return NULL;
}

static bh_tel_status_t handle_sms_chunk(bh_tel_server_t *srv,
                                        uint64_t sender_pid,
                                        uint64_t process_object_id,
                                        uint32_t derived_caps,
                                        const bh_tel_msg_header_t *req_hdr,
                                        const void *req_payload,
                                        uint32_t req_len,
                                        bh_tel_msg_header_t *resp_hdr,
                                        void *resp_payload,
                                        uint32_t resp_cap,
                                        uint32_t *resp_len) {
    memset(resp_hdr, 0, sizeof(*resp_hdr));
    resp_hdr->abi_version = BH_TELEPHONY_ABI_VERSION;
    resp_hdr->opcode = req_hdr->opcode;
    resp_hdr->seq_id = req_hdr->seq_id;
    *resp_len = 0U;

    if (req_len != sizeof(bh_sms_chunk_t) || !req_payload ||
        resp_cap < sizeof(bh_sms_chunk_t) || !resp_payload) {
        resp_hdr->status = BH_TEL_ERR_INVALID_ARG;
        return BH_TEL_ERR_INVALID_ARG;
    }

    bh_sms_chunk_t in_chunk;
    memcpy(&in_chunk, req_payload, sizeof(in_chunk));

    if (req_hdr->opcode == BH_TEL_OP_SEND_SMS_CHUNK) {
        if ((derived_caps & BH_TEL_CAP_SMS_SEND) == 0U) {
            resp_hdr->status = BH_TEL_ERR_UNAUTHORIZED;
            return BH_TEL_ERR_UNAUTHORIZED;
        }
        if (in_chunk.total_chunks == 0U || in_chunk.total_chunks > 8U ||
            in_chunk.chunk_idx >= in_chunk.total_chunks ||
            in_chunk.chunk_len > sizeof(in_chunk.text_chunk)) {
            resp_hdr->status = BH_TEL_ERR_MALFORMED;
            return BH_TEL_ERR_MALFORMED;
        }

        uint64_t now_ms = sim_now_ms(srv);
        expire_sms_sessions(srv, now_ms);

        bh_tel_sms_assembly_t *sess = find_or_alloc_sms_session(
            srv, sender_pid, process_object_id, (in_chunk.chunk_idx == 0U) ? 1U : 0U);
        if (!sess) {
            resp_hdr->status = (in_chunk.chunk_idx == 0U) ? BH_TEL_ERR_BUSY : BH_TEL_ERR_MALFORMED;
            return (bh_tel_status_t)resp_hdr->status;
        }

        if (in_chunk.chunk_idx == 0U) {
            memset(sess, 0, sizeof(*sess));
            sess->active = 1U;
            sess->sender_pid = sender_pid;
            sess->process_object_id = process_object_id;
            sess->started_ms = now_ms;
            sess->expected_chunks = in_chunk.total_chunks;
            sess->next_chunk = 0U;
            memcpy(sess->peer_number, in_chunk.peer_number, BH_TEL_MAX_NUMBER_LEN);
            sess->peer_number[BH_TEL_MAX_NUMBER_LEN - 1U] = '\0';
        } else if (sess->expected_chunks != in_chunk.total_chunks ||
                   sess->next_chunk != in_chunk.chunk_idx) {
            /* Reject out-of-order or replayed chunks */
            resp_hdr->status = BH_TEL_ERR_MALFORMED;
            return BH_TEL_ERR_MALFORMED;
        }

        uint32_t offset = sess->text_len;
        if (offset + in_chunk.chunk_len >= BH_TEL_MAX_SMS_LEN) {
            memset(sess, 0, sizeof(*sess));
            resp_hdr->status = BH_TEL_ERR_INVALID_ARG;
            return BH_TEL_ERR_INVALID_ARG;
        }
        if (in_chunk.chunk_len > 0U) {
            memcpy(&sess->text[offset], in_chunk.text_chunk, in_chunk.chunk_len);
            sess->text_len = (uint16_t)(offset + in_chunk.chunk_len);
            sess->text[sess->text_len] = '\0';
        }
        sess->next_chunk++;

        bh_sms_chunk_t out_chunk;
        memset(&out_chunk, 0, sizeof(out_chunk));
        out_chunk.chunk_idx = in_chunk.chunk_idx;
        out_chunk.total_chunks = in_chunk.total_chunks;
        out_chunk.is_simulated = 1U;
        memcpy(out_chunk.peer_number, sess->peer_number, BH_TEL_MAX_NUMBER_LEN);

        if (sess->next_chunk == sess->expected_chunks) {
            bh_sms_message_t full_req;
            memset(&full_req, 0, sizeof(full_req));
            memcpy(full_req.peer_number, sess->peer_number, BH_TEL_MAX_NUMBER_LEN);
            memcpy(full_req.text, sess->text, sess->text_len);
            full_req.text_len = sess->text_len;
            memset(sess, 0, sizeof(*sess));

            bh_tel_msg_header_t sub_req = *req_hdr;
            sub_req.opcode = BH_TEL_OP_SEND_SMS;
            sub_req.payload_bytes = sizeof(full_req);
            bh_tel_msg_header_t sub_resp;
            bh_sms_message_t full_resp;
            uint32_t sub_out_len = 0U;
            bh_tel_status_t st = bh_tel_ipc_dispatch(
                &srv->sim, derived_caps, &sub_req, &full_req, sizeof(full_req),
                &sub_resp, &full_resp, &sub_out_len);
            resp_hdr->status = sub_resp.status;
            if (st != BH_TEL_OK) {
                return st;
            }
            out_chunk.msg_id = full_resp.msg_id;
            out_chunk.state = full_resp.state;
            out_chunk.is_simulated = full_resp.is_simulated;
        } else {
            out_chunk.state = BH_SMS_STATE_QUEUED;
            resp_hdr->status = BH_TEL_OK;
        }
        memcpy(resp_payload, &out_chunk, sizeof(out_chunk));
        resp_hdr->payload_bytes = sizeof(out_chunk);
        *resp_len = sizeof(out_chunk);
        return BH_TEL_OK;
    }

    /* BH_TEL_OP_RECV_SMS_CHUNK */
    if ((derived_caps & BH_TEL_CAP_SMS_READ) == 0U) {
        resp_hdr->status = BH_TEL_ERR_UNAUTHORIZED;
        return BH_TEL_ERR_UNAUTHORIZED;
    }
    if (in_chunk.chunk_idx == 0U || !srv->sms_rx_cached) {
        bh_tel_msg_header_t sub_req = *req_hdr;
        sub_req.opcode = BH_TEL_OP_RECV_SMS;
        sub_req.payload_bytes = 0U;
        bh_tel_msg_header_t sub_resp;
        uint32_t sub_out_len = 0U;
        bh_tel_status_t st = bh_tel_ipc_dispatch(
            &srv->sim, derived_caps, &sub_req, NULL, 0U,
            &sub_resp, &srv->sms_rx_cache, &sub_out_len);
        resp_hdr->status = sub_resp.status;
        if (st != BH_TEL_OK) {
            srv->sms_rx_cached = 0U;
            return st;
        }
        srv->sms_rx_cached = 1U;
    }

    uint16_t tlen = srv->sms_rx_cache.text_len;
    if (tlen >= BH_TEL_MAX_SMS_LEN) {
        tlen = BH_TEL_MAX_SMS_LEN - 1U;
    }
    uint8_t total_chunks = (uint8_t)((tlen + 19U) / 20U);
    if (total_chunks == 0U) {
        total_chunks = 1U;
    }
    if (in_chunk.chunk_idx >= total_chunks) {
        resp_hdr->status = BH_TEL_ERR_INVALID_ARG;
        return BH_TEL_ERR_INVALID_ARG;
    }

    bh_sms_chunk_t out_chunk;
    memset(&out_chunk, 0, sizeof(out_chunk));
    out_chunk.msg_id = srv->sms_rx_cache.msg_id;
    out_chunk.state = srv->sms_rx_cache.state;
    out_chunk.chunk_idx = in_chunk.chunk_idx;
    out_chunk.total_chunks = total_chunks;
    out_chunk.is_simulated = srv->sms_rx_cache.is_simulated;
    memcpy(out_chunk.peer_number, srv->sms_rx_cache.peer_number, BH_TEL_MAX_NUMBER_LEN);

    uint16_t off = (uint16_t)(in_chunk.chunk_idx * 20U);
    uint16_t rem = (tlen > off) ? (uint16_t)(tlen - off) : 0U;
    uint8_t clen = (rem > 20U) ? 20U : (uint8_t)rem;
    out_chunk.chunk_len = clen;
    if (clen > 0U) {
        memcpy(out_chunk.text_chunk, &srv->sms_rx_cache.text[off], clen);
    }
    if (in_chunk.chunk_idx + 1U >= total_chunks) {
        srv->sms_rx_cached = 0U;
    }

    memcpy(resp_payload, &out_chunk, sizeof(out_chunk));
    resp_hdr->payload_bytes = sizeof(out_chunk);
    resp_hdr->status = BH_TEL_OK;
    *resp_len = sizeof(out_chunk);
    return BH_TEL_OK;
}

bh_tel_status_t bh_tel_server_handle_request_id(bh_tel_server_t *srv,
                                                uint64_t kernel_sender_pid,
                                                uint64_t process_object_id,
                                                uint64_t boot_session_id,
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

    /* Deny by default: derive capabilities strictly from kernel-verified ACL */
    const uint32_t derived_caps = lookup_and_validate_caps(
        srv, kernel_sender_pid, process_object_id, boot_session_id);

    if (req_hdr->opcode == BH_TEL_OP_SEND_SMS_CHUNK || req_hdr->opcode == BH_TEL_OP_RECV_SMS_CHUNK) {
        return handle_sms_chunk(srv, kernel_sender_pid, process_object_id, derived_caps,
                                req_hdr, req_payload, req_len,
                                resp_hdr, resp_payload, resp_cap, resp_len);
    }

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

bh_tel_status_t bh_tel_server_handle_request(bh_tel_server_t *srv,
                                             uint64_t kernel_sender_pid,
                                             const bh_tel_msg_header_t *req_hdr,
                                             const void *req_payload,
                                             uint32_t req_len,
                                             bh_tel_msg_header_t *resp_hdr,
                                             void *resp_payload,
                                             uint32_t resp_cap,
                                             uint32_t *resp_len) {
    return bh_tel_server_handle_request_id(srv, kernel_sender_pid, 0U, 0U,
                                           req_hdr, req_payload, req_len,
                                           resp_hdr, resp_payload, resp_cap, resp_len);
}
