#include "bharat_power_native_ipc.h"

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

static bh_pwr_status_t ensure_endpoint(bh_power_native_transport_t *tx) {
    if (tx->connected && tx->endpoint_cap != BHARAT_CAP_INVALID_HANDLE && tx->endpoint_cap != 0U) {
        return BH_PWR_OK;
    }
    bharat_service_id_t svc_id = 0U;
    bharat_ipc_endpoint_t ep = BHARAT_CAP_INVALID_HANDLE;
    uint32_t ver = 0U;
    if (namesvc_lookup(BH_POWER_SERVICE_NAME, &svc_id, &ep, &ver) != NAMESVC_STATUS_OK ||
        svc_id != BHARAT_SERVICE_DEVICE_POWER_V1 || ver != BH_POWER_ABI_VERSION ||
        ep == BHARAT_CAP_INVALID_HANDLE || ep == 0U) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    tx->endpoint_cap = (uint32_t)ep;
    tx->connected = 1U;
    return BH_PWR_OK;
}

static void invalidate_endpoint(bh_power_native_transport_t *tx) {
    if (tx->connected && tx->endpoint_cap != 0U && tx->endpoint_cap != BHARAT_CAP_INVALID_HANDLE) {
        (void)bharat_ipc_endpoint_close(tx->endpoint_cap);
    }
    tx->endpoint_cap = 0U;
    tx->connected = 0U;
}

static bh_pwr_status_t raw_call(bh_power_native_transport_t *tx,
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
        return BH_PWR_ERR_INVALID_ARG;
    }

    const uint64_t ticks = ms_to_sched_ticks(timeout_ms);
    uint8_t rep_buf[BHARAT_IPC_CONTRACT_PAYLOAD_MAX];
    bharat_ipc_msg_header_t ipc_rep = {0};
    int32_t rc = BHARAT_IPC_STATUS_ERR_ENDPOINT;

    for (uint32_t attempt = 0U; attempt < 2U; ++attempt) {
        bh_pwr_status_t conn_st = ensure_endpoint(tx);
        if (conn_st != BH_PWR_OK) {
            return conn_st;
        }

        bharat_ipc_msg_header_t ipc_req = {
            .header_version = BHARAT_IPC_HEADER_VERSION_V1,
            .service_id = BHARAT_SERVICE_DEVICE_POWER_V1,
            .interface_version = BH_POWER_ABI_VERSION,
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
        return BH_PWR_ERR_TIMEOUT;
    }
    if (rc != BHARAT_IPC_STATUS_OK) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    if (ipc_rep.header_version != BHARAT_IPC_HEADER_VERSION_V1 ||
        ipc_rep.service_id != BHARAT_SERVICE_DEVICE_POWER_V1 ||
        ipc_rep.interface_version != BH_POWER_ABI_VERSION ||
        ipc_rep.opcode != opcode ||
        ipc_rep.message_id != seq_id ||
        ipc_rep.payload_size > sizeof(rep_buf) ||
        ipc_rep.payload_size > resp_cap ||
        (ipc_rep.payload_size > 0U && !resp_payload)) {
        return BH_PWR_ERR_MALFORMED;
    }
    if (ipc_rep.payload_size > 0U) {
        memcpy(resp_payload, rep_buf, ipc_rep.payload_size);
    }
    *resp_len = ipc_rep.payload_size;
    *out_status = ipc_rep.status;
    return BH_PWR_OK;
}

void bh_power_native_transport_init(bh_power_native_transport_t *tx) {
    if (!tx) {
        return;
    }
    memset(tx, 0, sizeof(*tx));
}

void bh_power_native_transport_close(bh_power_native_transport_t *tx) {
    if (!tx) {
        return;
    }
    invalidate_endpoint(tx);
}

bh_pwr_status_t bh_power_native_ipc_call(
    void *ctx,
    const bh_pwr_msg_header_t *req_hdr,
    const void *req_payload,
    uint32_t req_len,
    bh_pwr_msg_header_t *resp_hdr,
    void *resp_payload,
    uint32_t resp_cap,
    uint32_t *resp_len,
    uint32_t timeout_ms
) {
    bh_power_native_transport_t *tx = (bh_power_native_transport_t *)ctx;
    if (!tx || !req_hdr || !resp_hdr || !resp_len) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    memset(resp_hdr, 0, sizeof(*resp_hdr));
    resp_hdr->abi_version = BH_POWER_ABI_VERSION;
    resp_hdr->opcode = req_hdr->opcode;
    resp_hdr->seq = req_hdr->seq;
    *resp_len = 0U;

    /* Assemble bh_thermal_info_v1_t (88B) from <=72B summary + per-zone IPC calls */
    if (req_hdr->opcode == BH_PWR_OP_GET_THERMAL_INFO &&
        resp_cap >= sizeof(bh_thermal_info_v1_t) && resp_payload) {
        bh_thermal_summary_v1_t sum;
        memset(&sum, 0, sizeof(sum));
        uint32_t sum_len = 0U;
        int32_t st_code = 0;
        bh_pwr_status_t cst = raw_call(tx, BH_PWR_OP_GET_THERMAL_SUMMARY, req_hdr->seq,
                                       NULL, 0U, &sum, sizeof(sum), &sum_len, &st_code, timeout_ms);
        if (cst != BH_PWR_OK) {
            return cst;
        }
        if (st_code != BH_PWR_OK) {
            resp_hdr->status = st_code;
            return BH_PWR_OK;
        }
        bh_thermal_info_v1_t *out = (bh_thermal_info_v1_t *)resp_payload;
        memset(out, 0, sizeof(*out));
        out->overall_severity = sum.overall_severity;
        out->zone_count = sum.zone_count;
        out->data_source = sum.data_source;
        out->active_mitigations = sum.active_mitigations;
        out->max_freq_pct = sum.max_freq_pct;
        out->charger_cap_pct = sum.charger_cap_pct;
        out->timestamp_ns = sum.timestamp_ns;

        for (uint8_t z = 0U; z < sum.zone_count && z < BH_THERMAL_MAX_ZONES; ++z) {
            bh_thermal_zone_req_v1_t zreq = { .zone_id = z };
            uint32_t zlen = 0U;
            int32_t zst = 0;
            if (raw_call(tx, BH_PWR_OP_GET_THERMAL_ZONE, req_hdr->seq + 1U + z,
                         &zreq, sizeof(zreq), &out->zones[z], sizeof(out->zones[z]),
                         &zlen, &zst, timeout_ms) != BH_PWR_OK) {
                break;
            }
        }
        *resp_len = sizeof(*out);
        resp_hdr->payload_len = sizeof(*out);
        resp_hdr->status = BH_PWR_OK;
        return BH_PWR_OK;
    }

    uint32_t out_len = 0U;
    int32_t st_code = 0;
    bh_pwr_status_t cst = raw_call(tx, req_hdr->opcode, req_hdr->seq,
                                   req_payload, req_len, resp_payload, resp_cap,
                                   &out_len, &st_code, timeout_ms);
    if (cst != BH_PWR_OK) {
        return cst;
    }
    resp_hdr->status = st_code;
    resp_hdr->payload_len = out_len;
    *resp_len = out_len;
    return BH_PWR_OK;
}
