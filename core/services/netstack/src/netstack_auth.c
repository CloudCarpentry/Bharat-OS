#include "netstack_auth.h"
#include <bharat/uapi/services/service_ids.h>
#include <stddef.h>

uint32_t netstack_auth_map_rights(uint64_t authority_rights) {
    uint32_t rights = 0u;
    if (authority_rights & NETSTACK_CAP_RIGHT_CREATE) rights |= NETSTACK_RIGHT_CREATE;
    if (authority_rights & NETSTACK_CAP_RIGHT_BIND) rights |= NETSTACK_RIGHT_BIND;
    if (authority_rights & NETSTACK_CAP_RIGHT_CONNECT) rights |= NETSTACK_RIGHT_CONNECT;
    if (authority_rights & NETSTACK_CAP_RIGHT_SEND) rights |= NETSTACK_RIGHT_SEND;
    if (authority_rights & NETSTACK_CAP_RIGHT_RECV) rights |= NETSTACK_RIGHT_RECV;
    if (authority_rights & NETSTACK_CAP_RIGHT_CLOSE) rights |= NETSTACK_RIGHT_CLOSE;
    if (authority_rights & NETSTACK_CAP_RIGHT_PRIV_PORT) rights |= NETSTACK_RIGHT_PRIV_PORT;
    return rights;
}

uint64_t netstack_auth_cap_rights_for(uint32_t net_rights) {
    uint64_t out = 0ULL;
    if (net_rights & NETSTACK_RIGHT_CREATE) out |= NETSTACK_CAP_RIGHT_CREATE;
    if (net_rights & NETSTACK_RIGHT_BIND) out |= NETSTACK_CAP_RIGHT_BIND;
    if (net_rights & NETSTACK_RIGHT_CONNECT) out |= NETSTACK_CAP_RIGHT_CONNECT;
    if (net_rights & NETSTACK_RIGHT_SEND) out |= NETSTACK_CAP_RIGHT_SEND;
    if (net_rights & NETSTACK_RIGHT_RECV) out |= NETSTACK_CAP_RIGHT_RECV;
    if (net_rights & NETSTACK_RIGHT_CLOSE) out |= NETSTACK_CAP_RIGHT_CLOSE;
    if (net_rights & NETSTACK_RIGHT_PRIV_PORT) out |= NETSTACK_CAP_RIGHT_PRIV_PORT;
    return out;
}

int32_t netstack_auth_verify_envelope(const netstack_service_identity_t *service,
                                      const bh_ipc_receive_envelope_v1_t *env,
                                      uint32_t opcode,
                                      uint32_t required_netstack_rights,
                                      int require_reply,
                                      uint64_t *out_caller_id,
                                      uint32_t *out_rights) {
    (void)opcode;
    if (!service || !env || !out_caller_id || !out_rights) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    if (service->service_id != BHARAT_SERVICE_NETSTACK ||
        service->boot_session_id == 0ULL) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    if (env->version != BH_IPC_RECEIVE_ENVELOPE_VERSION_V1 ||
        env->struct_size != (uint32_t)sizeof(bh_ipc_receive_envelope_v1_t)) {
        return NETSTACK_IPC_ERR_DENIED;
    }

    uint64_t required_fields = BH_IPC_ENVELOPE_F_SENDER_PID |
                               BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT |
                               BH_IPC_ENVELOPE_F_BOOT_SESSION |
                               BH_IPC_ENVELOPE_F_AUTHORITY_CAP;
    if (require_reply) {
        required_fields |= BH_IPC_ENVELOPE_F_REPLY_SEND_CAP;
    }
    if ((env->valid_fields & required_fields) != required_fields) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    if (env->sender_pid == 0ULL || env->sender_process_object_id == 0ULL ||
        env->authority_cap == 0u) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    if (env->boot_session_id != service->boot_session_id) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    if (service->service_incarnation_id != 0ULL) {
        if ((env->valid_fields & BH_IPC_ENVELOPE_F_SERVICE_INCARNATION) == 0ULL ||
            env->service_incarnation_id != service->service_incarnation_id) {
            return NETSTACK_IPC_ERR_DENIED;
        }
    }

    /* The envelope records the transferred authority kind. Netstack service
     * authority is delivered as an endpoint/service capability. */
    if (env->authority_object_type != BH_IPC_AUTHORITY_TYPE_ENDPOINT) {
        return NETSTACK_IPC_ERR_DENIED;
    }

    uint64_t required_cap_rights = netstack_auth_cap_rights_for(required_netstack_rights);
    if (required_cap_rights == 0ULL ||
        (env->authority_rights & required_cap_rights) != required_cap_rights) {
        return NETSTACK_IPC_ERR_DENIED;
    }

    bharat_cap_scope_t service_scope = {
        .kind = BHARAT_CAP_SCOPE_SERVICE,
        .scope_id = (uint64_t)BHARAT_SERVICE_NETSTACK,
    };
    bharat_cap_validation_result_t vr;
    for (size_t i = 0; i < sizeof(vr); i++) {
        ((uint8_t *)&vr)[i] = 0u;
    }
    bharat_cap_status_t cap_st = bharat_cap_validate(
        (bharat_cap_handle_t)env->authority_cap,
        BHARAT_CAP_OBJ_SERVICE,
        (uint64_t)BHARAT_SERVICE_NETSTACK,
        required_cap_rights,
        &service_scope,
        &vr);
    if (cap_st != BHARAT_CAP_OK || !vr.allowed || vr.status != BHARAT_CAP_OK) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    if (vr.descriptor.object_type != BHARAT_CAP_OBJ_SERVICE ||
        vr.descriptor.object_id != (uint64_t)BHARAT_SERVICE_NETSTACK ||
        vr.descriptor.scope.kind != BHARAT_CAP_SCOPE_SERVICE ||
        vr.descriptor.scope.scope_id != (uint64_t)BHARAT_SERVICE_NETSTACK) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    if ((vr.descriptor.rights & required_cap_rights) != required_cap_rights) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    if (vr.descriptor.owner_principal_id != 0ULL &&
        vr.descriptor.owner_principal_id != env->sender_process_object_id) {
        return NETSTACK_IPC_ERR_DENIED;
    }

    if (require_reply) {
        if (env->reply_send_cap == 0u) {
            return NETSTACK_IPC_ERR_DENIED;
        }
        bharat_cap_scope_t reply_scope = {
            .kind = BHARAT_CAP_SCOPE_GLOBAL,
            .scope_id = 0ULL,
        };
        bharat_cap_validation_result_t rvr;
        for (size_t i = 0; i < sizeof(rvr); i++) {
            ((uint8_t *)&rvr)[i] = 0u;
        }
        bharat_cap_status_t r_st = bharat_cap_validate(
            (bharat_cap_handle_t)env->reply_send_cap,
            BHARAT_CAP_OBJ_ENDPOINT,
            0ULL,
            BH_CAP_RIGHT_ENDPOINT_SEND,
            &reply_scope,
            &rvr);
        if (r_st != BHARAT_CAP_OK || !rvr.allowed || rvr.status != BHARAT_CAP_OK ||
            rvr.descriptor.object_type != BHARAT_CAP_OBJ_ENDPOINT ||
            (rvr.descriptor.rights & BH_CAP_RIGHT_ENDPOINT_SEND) == 0ULL) {
            return NETSTACK_IPC_ERR_DENIED;
        }
    }

    *out_caller_id = env->sender_process_object_id;
    *out_rights = netstack_auth_map_rights(vr.descriptor.rights);
    if ((*out_rights & required_netstack_rights) != required_netstack_rights) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    return NETSTACK_IPC_OK;
}
