#include "bharat_mobile_native_ipc.h"

#include <bharat/ipc/ipc.h>
#include <bharat/namesvc/client.h>
#include <string.h>

static uint64_t ms_to_sched_ticks(uint32_t timeout_ms) {
    if (timeout_ms == 0U) {
        return 0ULL;
    }
    if (timeout_ms == UINT32_MAX) {
        return UINT64_MAX;
    }
    uint64_t ticks = ((uint64_t)timeout_ms + 9ULL) / 10ULL;
    return ticks > 0ULL ? ticks : 1ULL;
}

static bh_tel_status_t ensure_endpoint(bh_mobile_native_transport_t *tx) {
    if (tx->connected && tx->endpoint_cap != BHARAT_CAP_INVALID_HANDLE && tx->endpoint_cap != 0U) {
        return BH_TEL_OK;
    }
    bharat_service_id_t svc_id = 0U;
    bharat_ipc_endpoint_t ep = BHARAT_CAP_INVALID_HANDLE;
    uint32_t ver = 0U;
    if (namesvc_lookup(BH_TELEPHONY_SERVICE_NAME, &svc_id, &ep, &ver) != NAMESVC_STATUS_OK ||
        svc_id != BHARAT_SERVICE_TELEPHONY_V1 || ver != BH_TELEPHONY_ABI_VERSION ||
        ep == BHARAT_CAP_INVALID_HANDLE || ep == 0U) {
        return BH_TEL_ERR_MODEM_DOWN;
    }
    tx->endpoint_cap = (uint32_t)ep;
    tx->connected = 1U;
    return BH_TEL_OK;
}

static void invalidate_endpoint(bh_mobile_native_transport_t *tx) {
    if (tx->connected && tx->endpoint_cap != 0U && tx->endpoint_cap != BHARAT_CAP_INVALID_HANDLE) {
        (void)bharat_ipc_endpoint_close(tx->endpoint_cap);
    }
    tx->endpoint_cap = 0U;
    tx->connected = 0U;
}

static bh_tel_status_t raw_call(bh_mobile_native_transport_t *tx,
                                uint32_t opcode,
                                uint32_t seq_id,
                                const void *req_payload,
                                uint32_t req_len,
                                void *resp_payload,
                                uint32_t resp_cap,
                                uint32_t *resp_len,
                                int32_t *out_status,
                                uint32_t timeout_ms) {
    if (!tx || !resp_len || !out_status || req_len > BHARAT_IPC_CONTRACT_PAYLOAD_MAX ||
        (req_len > 0U && !req_payload)) {
        return BH_TEL_ERR_INVALID_ARG;
    }

    const uint64_t ticks = ms_to_sched_ticks(timeout_ms);
    uint8_t rep_buf[BHARAT_IPC_CONTRACT_PAYLOAD_MAX];
    bharat_ipc_msg_header_t ipc_rep = {0};
    int32_t rc = BHARAT_IPC_STATUS_ERR_ENDPOINT;

    for (uint32_t attempt = 0U; attempt < 2U; ++attempt) {
        bh_tel_status_t conn_st = ensure_endpoint(tx);
        if (conn_st != BH_TEL_OK) {
            return conn_st;
        }

        bharat_ipc_msg_header_t ipc_req = {
            .header_version = BHARAT_IPC_HEADER_VERSION_V1,
            .service_id = BHARAT_SERVICE_TELEPHONY_V1,
            .interface_version = BH_TELEPHONY_ABI_VERSION,
            .opcode = opcode,
            .payload_size = req_len,
            .message_id = seq_id,
        };
        memset(&ipc_rep, 0, sizeof(ipc_rep));
        memset(rep_buf, 0, sizeof(rep_buf));

        rc = bharat_ipc_call_ex(tx->endpoint_cap, &ipc_req, req_payload,
                                &ipc_rep, rep_buf, sizeof(rep_buf), ticks);
        if (rc == BHARAT_IPC_STATUS_ERR_ENDPOINT || rc == BHARAT_IPC_STATUS_ERR_INVALID ||
            rc == BHARAT_IPC_STATUS_ERR_PERM) {
            invalidate_endpoint(tx);
            continue;
        }
        break;
    }

    if (rc == BHARAT_IPC_STATUS_ERR_TIMEOUT) {
        return BH_TEL_ERR_TIMEOUT;
    }
    if (rc != BHARAT_IPC_STATUS_OK) {
        return BH_TEL_ERR_MODEM_DOWN;
    }
    if (ipc_rep.header_version != BHARAT_IPC_HEADER_VERSION_V1 ||
        ipc_rep.service_id != BHARAT_SERVICE_TELEPHONY_V1 ||
        ipc_rep.interface_version != BH_TELEPHONY_ABI_VERSION ||
        ipc_rep.opcode != opcode ||
        ipc_rep.message_id != seq_id ||
        ipc_rep.payload_size > sizeof(rep_buf) ||
        ipc_rep.payload_size > resp_cap ||
        (ipc_rep.payload_size > 0U && !resp_payload)) {
        return BH_TEL_ERR_MALFORMED;
    }
    if (ipc_rep.payload_size > 0U) {
        memcpy(resp_payload, rep_buf, ipc_rep.payload_size);
    }
    *resp_len = ipc_rep.payload_size;
    *out_status = ipc_rep.status;
    return BH_TEL_OK;
}

void bh_mobile_native_transport_init(bh_mobile_native_transport_t *tx) {
    if (!tx) {
        return;
    }
    memset(tx, 0, sizeof(*tx));
}

void bh_mobile_native_transport_close(bh_mobile_native_transport_t *tx) {
    if (!tx) {
        return;
    }
    invalidate_endpoint(tx);
}

bh_tel_status_t bh_mobile_native_ipc_call(
    void *ctx,
    const bh_tel_msg_header_t *req_hdr,
    const void *req_payload,
    uint32_t req_len,
    bh_tel_msg_header_t *resp_hdr,
    void *resp_payload,
    uint32_t resp_cap,
    uint32_t *resp_len,
    uint32_t timeout_ms
) {
    bh_mobile_native_transport_t *tx = (bh_mobile_native_transport_t *)ctx;
    if (!tx || !req_hdr || !resp_hdr || !resp_len) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    memset(resp_hdr, 0, sizeof(*resp_hdr));
    resp_hdr->abi_version = BH_TELEPHONY_ABI_VERSION;
    resp_hdr->opcode = req_hdr->opcode;
    resp_hdr->seq_id = req_hdr->seq_id;
    *resp_len = 0U;

    /* Transparently chunk SMS over the 72-byte kernel IPC ceiling */
    if (req_hdr->opcode == BH_TEL_OP_SEND_SMS && req_len == sizeof(bh_sms_message_t) &&
        req_payload && resp_cap >= sizeof(bh_sms_message_t) && resp_payload) {
        const bh_sms_message_t *sms = (const bh_sms_message_t *)req_payload;
        uint16_t tlen = sms->text_len;
        if (tlen >= BH_TEL_MAX_SMS_LEN) {
            tlen = BH_TEL_MAX_SMS_LEN - 1U;
        }
        uint8_t total_chunks = (uint8_t)((tlen + 19U) / 20U);
        if (total_chunks == 0U) {
            total_chunks = 1U;
        }

        bh_sms_chunk_t last_ack;
        memset(&last_ack, 0, sizeof(last_ack));
        for (uint8_t idx = 0U; idx < total_chunks; ++idx) {
            bh_sms_chunk_t chunk;
            memset(&chunk, 0, sizeof(chunk));
            chunk.chunk_idx = idx;
            chunk.total_chunks = total_chunks;
            memcpy(chunk.peer_number, sms->peer_number, BH_TEL_MAX_NUMBER_LEN);
            uint16_t off = (uint16_t)(idx * 20U);
            uint16_t rem = (tlen > off) ? (uint16_t)(tlen - off) : 0U;
            uint8_t clen = (rem > 20U) ? 20U : (uint8_t)rem;
            chunk.chunk_len = clen;
            if (clen > 0U) {
                memcpy(chunk.text_chunk, &sms->text[off], clen);
            }
            uint32_t out_len = 0U;
            int32_t st_code = 0;
            bh_tel_status_t cst = raw_call(tx, BH_TEL_OP_SEND_SMS_CHUNK, req_hdr->seq_id + idx,
                                           &chunk, sizeof(chunk), &last_ack, sizeof(last_ack),
                                           &out_len, &st_code, timeout_ms);
            if (cst != BH_TEL_OK) {
                return cst;
            }
            if (st_code != BH_TEL_OK) {
                resp_hdr->status = st_code;
                return BH_TEL_OK;
            }
        }
        bh_sms_message_t *out_sms = (bh_sms_message_t *)resp_payload;
        *out_sms = *sms;
        out_sms->msg_id = last_ack.msg_id;
        out_sms->state = last_ack.state;
        out_sms->is_simulated = last_ack.is_simulated;
        *resp_len = sizeof(*out_sms);
        resp_hdr->payload_bytes = sizeof(*out_sms);
        resp_hdr->status = BH_TEL_OK;
        return BH_TEL_OK;
    }

    if (req_hdr->opcode == BH_TEL_OP_RECV_SMS && resp_cap >= sizeof(bh_sms_message_t) && resp_payload) {
        bh_sms_message_t *out_sms = (bh_sms_message_t *)resp_payload;
        memset(out_sms, 0, sizeof(*out_sms));
        uint8_t total_chunks = 1U;
        uint16_t total_len = 0U;
        for (uint8_t idx = 0U; idx < total_chunks && idx < 8U; ++idx) {
            bh_sms_chunk_t req_c;
            bh_sms_chunk_t rep_c;
            memset(&req_c, 0, sizeof(req_c));
            memset(&rep_c, 0, sizeof(rep_c));
            req_c.chunk_idx = idx;
            uint32_t out_len = 0U;
            int32_t st_code = 0;
            bh_tel_status_t cst = raw_call(tx, BH_TEL_OP_RECV_SMS_CHUNK, req_hdr->seq_id + idx,
                                           &req_c, sizeof(req_c), &rep_c, sizeof(rep_c),
                                           &out_len, &st_code, timeout_ms);
            if (cst != BH_TEL_OK) {
                return cst;
            }
            if (st_code != BH_TEL_OK) {
                resp_hdr->status = st_code;
                return BH_TEL_OK;
            }
            if (idx == 0U) {
                total_chunks = rep_c.total_chunks > 0U ? rep_c.total_chunks : 1U;
                out_sms->msg_id = rep_c.msg_id;
                out_sms->state = rep_c.state;
                out_sms->is_simulated = rep_c.is_simulated;
                memcpy(out_sms->peer_number, rep_c.peer_number, BH_TEL_MAX_NUMBER_LEN);
            }
            if (rep_c.chunk_len > 0U && total_len + rep_c.chunk_len < BH_TEL_MAX_SMS_LEN) {
                memcpy(&out_sms->text[total_len], rep_c.text_chunk, rep_c.chunk_len);
                total_len = (uint16_t)(total_len + rep_c.chunk_len);
            }
        }
        out_sms->text[total_len] = '\0';
        out_sms->text_len = total_len;
        *resp_len = sizeof(*out_sms);
        resp_hdr->payload_bytes = sizeof(*out_sms);
        resp_hdr->status = BH_TEL_OK;
        return BH_TEL_OK;
    }

    uint32_t out_len = 0U;
    int32_t st_code = 0;
    bh_tel_status_t cst = raw_call(tx, req_hdr->opcode, req_hdr->seq_id,
                                   req_payload, req_len, resp_payload, resp_cap,
                                   &out_len, &st_code, timeout_ms);
    if (cst != BH_TEL_OK) {
        return cst;
    }
    resp_hdr->status = st_code;
    resp_hdr->payload_bytes = out_len;
    *resp_len = out_len;
    return BH_TEL_OK;
}
