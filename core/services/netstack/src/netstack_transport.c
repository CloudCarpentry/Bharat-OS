#include "netstack_transport.h"
#include "netstack_transfer.h"
#include <bharat/uapi/services/service_ids.h>
#include <bharat/runtime/freestanding_string.h>
#include <stddef.h>

void netstack_native_init(netstack_native_service_t *svc,
                          const netstack_service_identity_t *identity) {
    if (!svc) {
        return;
    }
    memset(svc, 0, sizeof(*svc));
    if (identity) {
        svc->identity = *identity;
    }
}

static uint32_t required_right_for_opcode(uint32_t opcode) {
    switch (opcode) {
        case NETSTACK_OP_SOCKET_CREATE:
        case NETSTACK_OP_BUFFER_REGISTER:
            return NETSTACK_RIGHT_CREATE;
        case NETSTACK_OP_SOCKET_BIND:
        case NETSTACK_OP_SOCKET_LISTEN:
            return NETSTACK_RIGHT_BIND;
        case NETSTACK_OP_SOCKET_ACCEPT:
        case NETSTACK_OP_SOCKET_CONNECT:
            return NETSTACK_RIGHT_CONNECT;
        case NETSTACK_OP_SOCKET_SEND:
            return NETSTACK_RIGHT_SEND;
        case NETSTACK_OP_SOCKET_RECV:
            return NETSTACK_RIGHT_RECV;
        case NETSTACK_OP_SOCKET_CLOSE:
        case NETSTACK_OP_BUFFER_RELEASE:
            return NETSTACK_RIGHT_CLOSE;
        default:
            return 0u;
    }
}

static int32_t fail_resp(netstack_compact_resp_t *cresp, int32_t status) {
    if (cresp) {
        memset(cresp, 0, sizeof(*cresp));
        cresp->status = status;
        cresp->sock_id = -1;
    }
    return status;
}

int32_t netstack_native_dispatch(const netstack_native_service_t *svc,
                                 const bh_ipc_receive_envelope_v1_t *env,
                                 const bharat_ipc_contract_header_t *hdr,
                                 const netstack_compact_req_t *creq,
                                 netstack_compact_resp_t *cresp) {
    if (!cresp) {
        return NETSTACK_IPC_ERR_INVALID;
    }
    memset(cresp, 0, sizeof(*cresp));
    cresp->sock_id = -1;

    if (!svc || !env || !hdr || !creq) {
        return fail_resp(cresp, NETSTACK_IPC_ERR_INVALID);
    }
    if (hdr->header_version != BHARAT_IPC_HEADER_VERSION_V1 ||
        hdr->service_id != BHARAT_SERVICE_NETSTACK ||
        hdr->interface_version != NETSTACK_COMPACT_ABI_DRAFT ||
        hdr->payload_size != (uint32_t)sizeof(netstack_compact_req_t)) {
        return fail_resp(cresp, NETSTACK_IPC_ERR_INVALID);
    }

    uint32_t required_right = required_right_for_opcode(hdr->opcode);
    if (required_right == 0u) {
        return fail_resp(cresp, NETSTACK_IPC_ERR_INVALID);
    }

    uint64_t caller_id = 0ULL;
    uint32_t mapped_rights = 0u;
    int32_t auth = netstack_auth_verify_envelope(&svc->identity, env, hdr->opcode,
                                                 required_right, 1,
                                                 &caller_id, &mapped_rights);
    if (auth != NETSTACK_IPC_OK) {
        return fail_resp(cresp, auth);
    }

    if (hdr->opcode == NETSTACK_OP_BUFFER_REGISTER) {
        if (creq->sock_id != 0u || creq->generation != 0u ||
            creq->transfer_id != 0u || creq->offset != 0u ||
            creq->addr != 0u || creq->port != 0u ||
            creq->buffer_cap == 0u || creq->data_len == 0u || creq->flags == 0u ||
            (creq->flags & ~(uint16_t)(NETSTACK_TRANSFER_READ | NETSTACK_TRANSFER_WRITE)) != 0u) {
            return fail_resp(cresp, NETSTACK_IPC_ERR_INVALID);
        }
        uint32_t token = netstack_transfer_register(caller_id, creq->buffer_cap,
                                                    creq->data_len, creq->flags);
        if (token == 0u) {
            return fail_resp(cresp, NETSTACK_IPC_ERR_DENIED);
        }
        cresp->status = NETSTACK_IPC_OK;
        cresp->transfer_id = token;
        return NETSTACK_IPC_OK;
    }

    if (hdr->opcode == NETSTACK_OP_BUFFER_RELEASE) {
        if (creq->transfer_id == 0u || creq->sock_id != 0u ||
            creq->generation != 0u || creq->buffer_cap != 0u) {
            return fail_resp(cresp, NETSTACK_IPC_ERR_INVALID);
        }
        int32_t rc = netstack_transfer_release(caller_id, creq->transfer_id);
        if (rc != NETSTACK_IPC_OK) {
            return fail_resp(cresp, rc);
        }
        cresp->status = NETSTACK_IPC_OK;
        cresp->transfer_id = creq->transfer_id;
        return NETSTACK_IPC_OK;
    }

    /* No other operation carries a buffer capability handle. */
    if (creq->buffer_cap != 0u) {
        return fail_resp(cresp, NETSTACK_IPC_ERR_INVALID);
    }

    netstack_ipc_req_t req;
    memset(&req, 0, sizeof(req));
    req.opcode = hdr->opcode;
    req.sock_id = (int32_t)creq->sock_id;
    req.cap_generation = creq->generation;
    req.addr = creq->addr;
    req.port = creq->port;

    uint16_t out_len = 0u;
    uint32_t used_transfer = 0u;
    uint16_t transfer_offset = (uint16_t)creq->offset;

    switch (hdr->opcode) {
        case NETSTACK_OP_SOCKET_CREATE:
            req.proto = creq->flags;
            break;
        case NETSTACK_OP_SOCKET_BIND:
            break;
        case NETSTACK_OP_SOCKET_LISTEN:
            req.proto = (uint32_t)(creq->flags & 0xFFu);
            break;
        case NETSTACK_OP_SOCKET_ACCEPT:
        case NETSTACK_OP_SOCKET_CONNECT:
            break;
        case NETSTACK_OP_SOCKET_CLOSE:
            break;
        case NETSTACK_OP_SOCKET_SEND: {
            uint16_t send_len = creq->data_len;
            if (send_len > NETSTACK_IPC_MAX_PAYLOAD) {
                send_len = NETSTACK_IPC_MAX_PAYLOAD; /* partial send accepted */
            }
            if (creq->offset > UINT16_MAX) {
                return fail_resp(cresp, NETSTACK_IPC_ERR_INVALID);
            }
            if (send_len > 0u) {
                if (creq->transfer_id == 0u) {
                    return fail_resp(cresp, NETSTACK_IPC_ERR_INVALID);
                }
                int32_t vst = netstack_transfer_service_read(caller_id, creq->transfer_id,
                                                             transfer_offset, req.data, send_len);
                if (vst != NETSTACK_IPC_OK) {
                    return fail_resp(cresp, vst);
                }
            }
            req.data_len = send_len;
            used_transfer = creq->transfer_id;
            break;
        }
        case NETSTACK_OP_SOCKET_RECV: {
            uint16_t max_out = creq->data_len;
            if (max_out == 0u || max_out > NETSTACK_IPC_MAX_PAYLOAD) {
                max_out = NETSTACK_IPC_MAX_PAYLOAD;
            }
            if (creq->offset > UINT16_MAX) {
                return fail_resp(cresp, NETSTACK_IPC_ERR_INVALID);
            }
            if (creq->transfer_id == 0u) {
                return fail_resp(cresp, NETSTACK_IPC_ERR_INVALID);
            }
            /* Validate the destination buffer before consuming stream bytes. */
            int32_t vst = netstack_transfer_validate(caller_id, creq->transfer_id,
                                                     transfer_offset, max_out,
                                                     NETSTACK_TRANSFER_WRITE);
            if (vst != NETSTACK_IPC_OK) {
                return fail_resp(cresp, vst);
            }
            req.data_len = max_out;
            used_transfer = creq->transfer_id;
            break;
        }
        default:
            return fail_resp(cresp, NETSTACK_IPC_ERR_INVALID);
    }

    netstack_ipc_caller_t caller = {
        .caller_id = caller_id,
        .cap_rights = mapped_rights,
    };
    netstack_ipc_resp_t resp;
    int32_t status = netstack_ipc_handle(&caller, &req, &resp);

    if (hdr->opcode == NETSTACK_OP_SOCKET_RECV && status == NETSTACK_IPC_OK &&
        resp.data_len > 0u) {
        int32_t wst = netstack_transfer_service_write(caller_id, creq->transfer_id,
                                                      transfer_offset, resp.data,
                                                      resp.data_len);
        if (wst != NETSTACK_IPC_OK) {
            /* Pre-validation makes this unreachable unless the capability was
             * revoked between validation and copy. Report failure and do not
             * claim bytes were delivered. */
            return fail_resp(cresp, wst);
        }
        out_len = resp.data_len;
    } else if (hdr->opcode == NETSTACK_OP_SOCKET_SEND && status == NETSTACK_IPC_OK) {
        out_len = resp.data_len;
    }

    cresp->status = status;
    cresp->sock_id = resp.sock_id;
    cresp->generation = resp.cap_generation;
    cresp->peer_addr = resp.peer_addr;
    cresp->peer_port = resp.peer_port;
    cresp->data_len = out_len;
    cresp->transfer_id = used_transfer;
    return status;
}
