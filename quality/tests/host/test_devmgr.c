#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <bharat/cap/cap_validate.h>
#include <bharat/ipc/ipc.h>
#include <bharat/service/service_runtime.h>
#include <bharat/uapi/capability/rights.h>
#include <bharat/uapi/devmgr/contract.h>
#include <bharat/uapi/ipc/status.h>
#include <bharat/uapi/syscall/bh_syscall_status.h>
#include <bharat/uapi/syscall_args.h>
#include <ipc_user.h>

#include "devmgr_core.h"

/*
 * Native IPC wire-path test harness:
 * Links the real core/lib/ipc/src/ipc.c + core/lib/cap/src/cap_validate.c +
 * core/services/devmgr/devmgr_core.c and routes bharat_ipc_call_cap_ex()
 * through an in-process kernel endpoint simulator directly into
 * devmgr_poll_once(), verifying real wire framing, envelope delivery,
 * capability validation, reply delivery, and handle closure.
 */

#define SIM_DEVMGR_SEND_EP  10U
#define SIM_DEVMGR_RECV_EP  11U

typedef struct {
    bool in_use;
    uint32_t handle;
    uint64_t owner_principal;
    bharat_cap_object_type_t obj_type;
    uint64_t object_id;
    bharat_cap_scope_kind_t scope_kind;
    uint64_t rights;
    bool revoked;
} sim_cap_t;

static sim_cap_t g_caps[16];
static uint32_t g_next_reply_cap = 500U;

/* Simulated kernel-delivered sender identity for the active client */
static uint64_t g_active_sender_principal = 0U;

/* Pending request queued onto SIM_DEVMGR_RECV_EP */
static bool g_has_req = false;
static uint8_t g_req_wire[BHARAT_IPC_ENDPOINT_PAYLOAD_MAX];
static uint32_t g_req_wire_len = 0U;
static bh_ipc_receive_envelope_v1_t g_req_env;

/* Pending reply queued onto client's ephemeral reply endpoint */
static bool g_has_rep = false;
static uint32_t g_rep_target_cap = 0U;
static uint8_t g_rep_wire[BHARAT_IPC_ENDPOINT_PAYLOAD_MAX];
static uint32_t g_rep_wire_len = 0U;

/* Capability close tracking */
static uint32_t g_closed_handles[128];
static uint32_t g_closed_count = 0U;
static uint32_t g_busy_close_once_cap = 0U;

static void reset_sim_ipc(void) {
    memset(g_caps, 0, sizeof(g_caps));
    g_next_reply_cap = 500U;
    g_active_sender_principal = 0U;
    g_has_req = false;
    g_req_wire_len = 0U;
    memset(&g_req_env, 0, sizeof(g_req_env));
    g_has_rep = false;
    g_rep_target_cap = 0U;
    g_rep_wire_len = 0U;
    g_closed_count = 0U;
    g_busy_close_once_cap = 0U;
}

static void register_cap(uint32_t handle,
                         uint64_t owner_principal,
                         bharat_cap_object_type_t obj_type,
                         uint64_t object_id,
                         bharat_cap_scope_kind_t scope_kind,
                         uint64_t rights) {
    for (size_t i = 0; i < 16; i++) {
        if (!g_caps[i].in_use || g_caps[i].handle == handle) {
            g_caps[i].in_use = true;
            g_caps[i].handle = handle;
            g_caps[i].owner_principal = owner_principal;
            g_caps[i].obj_type = obj_type;
            g_caps[i].object_id = object_id;
            g_caps[i].scope_kind = scope_kind;
            g_caps[i].rights = rights;
            g_caps[i].revoked = false;
            return;
        }
    }
    assert(false && "sim cap table full");
}

static sim_cap_t *find_cap(uint32_t handle) {
    for (size_t i = 0; i < 16; i++) {
        if (g_caps[i].in_use && g_caps[i].handle == handle) {
            return &g_caps[i];
        }
    }
    return NULL;
}

static void revoke_cap(uint32_t handle) {
    sim_cap_t *c = find_cap(handle);
    if (c) {
        c->revoked = true;
    }
}

/* Authority validation backend installed into core/lib/cap/src/cap_validate.c */
static bharat_cap_status_t sim_cap_validate(
    bharat_cap_handle_t handle,
    bharat_cap_object_type_t expected_object_type,
    uint64_t expected_object_id,
    uint64_t required_rights,
    const bharat_cap_scope_t *required_scope,
    bharat_cap_validation_result_t *out_result) {
    (void)required_scope;
    if (!out_result) {
        return BHARAT_CAP_INVALID;
    }
    memset(out_result, 0, sizeof(*out_result));

    sim_cap_t *c = find_cap((uint32_t)handle);
    if (!c) {
        out_result->status = BHARAT_CAP_NOT_FOUND;
        return BHARAT_CAP_NOT_FOUND;
    }
    if (c->revoked) {
        out_result->status = BHARAT_CAP_REVOKED;
        return BHARAT_CAP_REVOKED;
    }
    if (c->obj_type != expected_object_type) {
        out_result->status = BHARAT_CAP_OBJECT_MISMATCH;
        return BHARAT_CAP_OBJECT_MISMATCH;
    }
    if ((c->rights & required_rights) != required_rights) {
        out_result->status = BHARAT_CAP_RIGHTS_DENIED;
        return BHARAT_CAP_RIGHTS_DENIED;
    }
    if (expected_object_id != 0U && c->scope_kind == BHARAT_CAP_SCOPE_OBJECT &&
        c->object_id != expected_object_id) {
        out_result->status = BHARAT_CAP_SCOPE_DENIED;
        return BHARAT_CAP_SCOPE_DENIED;
    }

    out_result->allowed = true;
    out_result->status = BHARAT_CAP_OK;
    out_result->descriptor.handle = handle;
    out_result->descriptor.owner_principal_id = c->owner_principal;
    out_result->descriptor.object_type = c->obj_type;
    out_result->descriptor.object_id = c->object_id;
    out_result->descriptor.rights = c->rights;
    out_result->descriptor.scope.kind = c->scope_kind;
    out_result->descriptor.scope.scope_id = c->object_id;
    return BHARAT_CAP_OK;
}

/* Strong overrides for core/lib/ipc/src/ipc.c weak transport hooks */
long bharat_ipc_transport_create_endpoint(uint32_t *out_send_cap, uint32_t *out_recv_cap) {
    uint32_t send_c = g_next_reply_cap++;
    uint32_t recv_c = g_next_reply_cap++;
    *out_send_cap = send_c;
    *out_recv_cap = recv_c;
    return BH_OK;
}

long bharat_ipc_transport_close_endpoint(uint32_t cap) {
    if (g_busy_close_once_cap != 0U && g_busy_close_once_cap == cap) {
        g_busy_close_once_cap = 0U;
        return BH_ERR_TRY_AGAIN;
    }
    if (g_closed_count < 128U) {
        g_closed_handles[g_closed_count++] = cap;
    }
    return BH_OK;
}

long bharat_ipc_transport_send(uint32_t send_cap, const void *payload, uint32_t len, uint64_t timeout_ticks) {
    (void)timeout_ticks;
    if (len > sizeof(g_rep_wire)) {
        return BH_ERR_OVERFLOW;
    }
    g_has_rep = true;
    g_rep_target_cap = send_cap;
    g_rep_wire_len = len;
    memcpy(g_rep_wire, payload, len);
    return BH_OK;
}

long bharat_ipc_transport_receive_envelope(uint32_t recv_cap,
                                           void *out_payload,
                                           uint32_t out_capacity,
                                           uint32_t *out_len,
                                           uint64_t timeout_ticks,
                                           bh_ipc_receive_envelope_v1_t *out_envelope) {
    (void)timeout_ticks;
    if (recv_cap != SIM_DEVMGR_RECV_EP || !g_has_req) {
        return BH_ERR_TIMEOUT;
    }
    if (g_req_wire_len > out_capacity) {
        return BH_ERR_OVERFLOW;
    }
    memcpy(out_payload, g_req_wire, g_req_wire_len);
    *out_len = g_req_wire_len;
    *out_envelope = g_req_env;
    g_has_req = false;
    return BH_OK;
}

long bharat_ipc_transport_call(bharat_sys_endpoint_call_args_t *args) {
    if (!args || args->send_cap != SIM_DEVMGR_SEND_EP) {
        return BH_ERR_NOT_FOUND;
    }
    if (args->payload_len > sizeof(g_req_wire)) {
        return BH_ERR_OVERFLOW;
    }

    /* Queue request into devmgr's receive endpoint with kernel-authenticated envelope */
    memcpy(g_req_wire, (const void *)(uintptr_t)args->payload_ptr, args->payload_len);
    g_req_wire_len = args->payload_len;
    memset(&g_req_env, 0, sizeof(g_req_env));
    g_req_env.version = BH_IPC_RECEIVE_ENVELOPE_VERSION_V1;
    g_req_env.struct_size = sizeof(g_req_env);
    g_req_env.valid_fields = BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT |
                             BH_IPC_ENVELOPE_F_REPLY_SEND_CAP;
    g_req_env.sender_process_object_id = g_active_sender_principal;
    g_req_env.reply_send_cap = args->reply_cap_to_send;
    if (args->cap_to_send != 0U) {
        sim_cap_t *c = find_cap(args->cap_to_send);
        if (!c || c->revoked) {
            return BH_ERR_BAD_CAPABILITY;
        }
        g_req_env.valid_fields |= BH_IPC_ENVELOPE_F_AUTHORITY_CAP;
        g_req_env.authority_cap = args->cap_to_send;
        /* Kernel attenuates transferred rights to cap's actual rights & requested send rights */
        g_req_env.authority_rights = c->rights & args->cap_send_rights;
    }
    g_has_req = true;
    g_has_rep = false;

    /* Run one devmgr service poll to serve the queued message */
    (void)devmgr_poll_once(SIM_DEVMGR_RECV_EP);

    if (!g_has_rep || g_rep_target_cap != args->reply_cap_to_send) {
        return BH_ERR_TIMEOUT;
    }
    if (g_rep_wire_len > args->out_payload_capacity) {
        return BH_ERR_OVERFLOW;
    }

    memcpy((void *)(uintptr_t)args->out_payload_ptr, g_rep_wire, g_rep_wire_len);
    *(uint32_t *)(uintptr_t)args->out_len_ptr = g_rep_wire_len;
    bh_ipc_receive_envelope_v1_t *rep_env = (bh_ipc_receive_envelope_v1_t *)(uintptr_t)args->out_envelope_ptr;
    memset(rep_env, 0, sizeof(*rep_env));
    rep_env->version = BH_IPC_RECEIVE_ENVELOPE_VERSION_V1;
    rep_env->struct_size = sizeof(*rep_env);
    g_has_rep = false;
    return BH_OK;
}

/* Unused low-level syscall fallback required when linking ipc.c on host */
long bh_syscall(long sysno, long arg1, long arg2, long arg3, long arg4, long arg5, long arg6) {
    (void)sysno; (void)arg1; (void)arg2; (void)arg3; (void)arg4; (void)arg5; (void)arg6;
    return BH_ERR_NOT_SUPPORTED;
}

/* Mock driver backend for controlled bind/unbind/reset/suspend/resume verification */
typedef struct {
    uint32_t bind_calls;
    uint32_t unbind_calls;
    uint32_t reset_calls;
    uint32_t suspend_calls;
    uint32_t resume_calls;
    uint32_t revoke_calls;
    uint32_t last_revoked_id;
    uint32_t last_revoked_gen;
    bharat_status_t next_bind_rc;
    bharat_status_t next_unbind_rc;
    bharat_status_t next_reset_rc;
    bharat_status_t next_suspend_rc;
    bharat_status_t next_resume_rc;
} mock_backend_state_t;

static mock_backend_state_t g_backend;

static bharat_status_t mock_bind(void *ctx, const devmgr_device_view_t *dev, const char *driver_name) {
    mock_backend_state_t *st = (mock_backend_state_t *)ctx;
    (void)dev;
    (void)driver_name;
    st->bind_calls++;
    return st->next_bind_rc;
}

static bharat_status_t mock_unbind(void *ctx, const devmgr_device_view_t *dev, const char *driver_name) {
    mock_backend_state_t *st = (mock_backend_state_t *)ctx;
    (void)dev;
    (void)driver_name;
    st->unbind_calls++;
    return st->next_unbind_rc;
}

static bharat_status_t mock_reset(void *ctx, const devmgr_device_view_t *dev) {
    mock_backend_state_t *st = (mock_backend_state_t *)ctx;
    (void)dev;
    st->reset_calls++;
    return st->next_reset_rc;
}

static bharat_status_t mock_suspend(void *ctx, const devmgr_device_view_t *dev) {
    mock_backend_state_t *st = (mock_backend_state_t *)ctx;
    (void)dev;
    st->suspend_calls++;
    return st->next_suspend_rc;
}

static bharat_status_t mock_resume(void *ctx, const devmgr_device_view_t *dev) {
    mock_backend_state_t *st = (mock_backend_state_t *)ctx;
    (void)dev;
    st->resume_calls++;
    return st->next_resume_rc;
}

static void mock_revoke_device(void *ctx, uint32_t registry_id, uint32_t generation) {
    mock_backend_state_t *st = (mock_backend_state_t *)ctx;
    st->revoke_calls++;
    st->last_revoked_id = registry_id;
    st->last_revoked_gen = generation;
}

static int32_t call_devmgr(uint64_t sender_principal,
                           uint32_t opcode,
                           uint32_t cap_handle,
                           uint64_t cap_rights,
                           const void *req_payload,
                           uint32_t req_size,
                           bharat_ipc_msg_header_t *rep_hdr,
                           void *rep_payload,
                           uint32_t rep_max) {
    static uint64_t s_msg_id = 1U;
    g_active_sender_principal = sender_principal;

    bharat_ipc_msg_header_t req_hdr = {0};
    req_hdr.header_version = BHARAT_IPC_HEADER_VERSION_V1;
    req_hdr.service_id = DEVMGR_SERVICE_ID;
    req_hdr.interface_version = DEVMGR_INTERFACE_VERSION_V1;
    req_hdr.opcode = opcode;
    req_hdr.payload_size = req_size;
    req_hdr.message_id = s_msg_id++;
    req_hdr.capability_transfer = cap_handle;

    return bharat_ipc_call_cap_ex(SIM_DEVMGR_SEND_EP,
                                  &req_hdr,
                                  req_payload,
                                  cap_rights,
                                  rep_hdr,
                                  rep_payload,
                                  rep_max,
                                  100U);
}

static void test_authorization_and_spoofing_via_native_ipc(void) {
    reset_sim_ipc();
    devmgr_registry_init();
    bharat_cap_set_validate_backend_for_tests(sim_cap_validate);

    /* Cap 1: Valid admin device cap owned by principal 1001 */
    register_cap(1U, 1001U, BHARAT_CAP_OBJ_DEVICE, 0U, BHARAT_CAP_SCOPE_SERVICE,
                 BH_CAP_RIGHT_WRITE | BH_CAP_RIGHT_QUERY);
    /* Cap 2: Query-only device cap owned by principal 1002 */
    register_cap(2U, 1002U, BHARAT_CAP_OBJ_DEVICE, 0U, BHARAT_CAP_SCOPE_SERVICE,
                 BH_CAP_RIGHT_QUERY);
    /* Cap 3: Wrong object type (PROCESS instead of DEVICE) */
    register_cap(3U, 1001U, BHARAT_CAP_OBJ_PROCESS, 0U, BHARAT_CAP_SCOPE_SERVICE,
                 BH_CAP_RIGHT_WRITE | BH_CAP_RIGHT_QUERY);

    devmgr_req_hotplug_t hp = {
        .bus = 1U, .device_id = 0x10U, .vendor_id = 0x1AF4U, .class_id = 0x02U,
        .origin = DEVMGR_ORIGIN_SIMULATED, .flags = 0x01U,
        .name = "virtio-net0", .compatible = "virtio,mmio-net",
    };
    bharat_ipc_msg_header_t rep_hdr = {0};
    devmgr_resp_hotplug_t hp_resp = {0};

    /* 1. Missing authority capability -> ERR_PERM */
    assert(call_devmgr(1001U, DEVMGR_OP_HOTPLUG_DEVICE, 0U, 0U, &hp, sizeof(hp),
                       &rep_hdr, &hp_resp, sizeof(hp_resp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_IPC_STATUS_ERR_PERM);
    assert(devmgr_get_active_device_count() == 0U);

    /* 2. Query-only cap attempting write registration -> ERR_PERM */
    assert(call_devmgr(1002U, DEVMGR_OP_HOTPLUG_DEVICE, 2U, BH_CAP_RIGHT_QUERY, &hp, sizeof(hp),
                       &rep_hdr, &hp_resp, sizeof(hp_resp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_IPC_STATUS_ERR_PERM);

    /* 3. Wrong capability object type -> ERR_PERM */
    assert(call_devmgr(1001U, DEVMGR_OP_HOTPLUG_DEVICE, 3U, BH_CAP_RIGHT_WRITE, &hp, sizeof(hp),
                       &rep_hdr, &hp_resp, sizeof(hp_resp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_IPC_STATUS_ERR_PERM);

    /* 4. Spoofed sender identity (principal 9999 presenting cap owned by 1001) -> ERR_PERM */
    assert(call_devmgr(9999U, DEVMGR_OP_HOTPLUG_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &hp, sizeof(hp),
                       &rep_hdr, &hp_resp, sizeof(hp_resp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_IPC_STATUS_ERR_PERM);

    /* 5. Zero sender principal -> ERR_PERM */
    assert(call_devmgr(0U, DEVMGR_OP_HOTPLUG_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &hp, sizeof(hp),
                       &rep_hdr, &hp_resp, sizeof(hp_resp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_IPC_STATUS_ERR_PERM);

    /* 6. Valid authority, but UNKNOWN origin rejected */
    hp.origin = DEVMGR_ORIGIN_UNKNOWN;
    assert(call_devmgr(1001U, DEVMGR_OP_HOTPLUG_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &hp, sizeof(hp),
                       &rep_hdr, &hp_resp, sizeof(hp_resp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_IPC_STATUS_ERR_INVALID);

    /* 7. Valid registration succeeds */
    hp.origin = DEVMGR_ORIGIN_SIMULATED;
    assert(call_devmgr(1001U, DEVMGR_OP_HOTPLUG_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &hp, sizeof(hp),
                       &rep_hdr, &hp_resp, sizeof(hp_resp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_OK);
    assert(hp_resp.status == BHARAT_STATUS_OK);
    assert(hp_resp.device_registry_id == 1U);
    assert(hp_resp.generation >= 1U);
    assert(hp_resp.state == DEVMGR_STATE_AVAILABLE);
    assert(devmgr_get_active_device_count() == 1U);

    /* 8. Duplicate registration rejected */
    assert(call_devmgr(1001U, DEVMGR_OP_HOTPLUG_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &hp, sizeof(hp),
                       &rep_hdr, &hp_resp, sizeof(hp_resp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_ERR_ALREADY_EXISTS);

    /* 9. Query-only client CAN query device inventory */
    devmgr_req_device_op_t qreq = {.device_registry_id = 1U, .expected_generation = hp_resp.generation};
    devmgr_resp_query_t qresp = {0};
    assert(call_devmgr(1002U, DEVMGR_OP_QUERY_DEVICE, 2U, BH_CAP_RIGHT_QUERY, &qreq, sizeof(qreq),
                       &rep_hdr, &qresp, sizeof(qresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_OK);
    assert(qresp.bus == 1U);
    assert(qresp.device_id == 0x10U);
    assert(qresp.vendor_id == 0x1AF4U);
    assert(qresp.origin == DEVMGR_ORIGIN_SIMULATED);
    assert(qresp.state == DEVMGR_STATE_AVAILABLE);

    /* 10. Revoked cap rejected at transport / validation boundary */
    revoke_cap(2U);
    assert(call_devmgr(1002U, DEVMGR_OP_QUERY_DEVICE, 2U, BH_CAP_RIGHT_QUERY, &qreq, sizeof(qreq),
                       &rep_hdr, &qresp, sizeof(qresp)) == BHARAT_IPC_STATUS_ERR_PERM);

    /* 11. Object-scoped cap for device 2 CANNOT bind or remove device 1 */
    register_cap(4U, 1003U, BHARAT_CAP_OBJ_DEVICE, 2U, BHARAT_CAP_SCOPE_OBJECT,
                 BH_CAP_RIGHT_WRITE | BH_CAP_RIGHT_QUERY);
    devmgr_req_remove_t rreq = {.device_registry_id = 1U, .expected_generation = hp_resp.generation};
    devmgr_resp_status_t sresp = {0};
    assert(call_devmgr(1003U, DEVMGR_OP_REMOVE_DEVICE, 4U, BH_CAP_RIGHT_WRITE, &rreq, sizeof(rreq),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_IPC_STATUS_ERR_PERM);
    assert(devmgr_get_active_device_count() == 1U);

    /* 12. No default capability resolver installed -> fail closed */
    bharat_cap_set_validate_backend_for_tests(NULL);
    assert(call_devmgr(1001U, DEVMGR_OP_REMOVE_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &rreq, sizeof(rreq),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_IPC_STATUS_ERR_PERM);
}

static void test_full_lifecycle_power_fault_and_rollback(void) {
    reset_sim_ipc();
    devmgr_registry_init();
    bharat_cap_set_validate_backend_for_tests(sim_cap_validate);
    memset(&g_backend, 0, sizeof(g_backend));

    register_cap(1U, 2001U, BHARAT_CAP_OBJ_DEVICE, 0U, BHARAT_CAP_SCOPE_SERVICE,
                 BH_CAP_RIGHT_WRITE | BH_CAP_RIGHT_QUERY);

    devmgr_authority_ops_t auth_ops = {
        .ctx = &g_backend,
        .revoke_device = mock_revoke_device,
    };
    devmgr_set_authority_ops(&auth_ops);

    devmgr_req_hotplug_t hp = {
        .bus = 2U, .device_id = 0x20U, .vendor_id = 0x8086U, .class_id = 0x05U,
        .origin = DEVMGR_ORIGIN_PHYSICAL, .flags = 0x03U,
        .name = "pl011-uart0", .compatible = "arm,pl011",
    };
    bharat_ipc_msg_header_t rep_hdr = {0};
    devmgr_resp_hotplug_t hp_resp = {0};
    assert(call_devmgr(2001U, DEVMGR_OP_HOTPLUG_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &hp, sizeof(hp),
                       &rep_hdr, &hp_resp, sizeof(hp_resp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_OK);
    uint32_t id = hp_resp.device_registry_id;
    uint32_t gen = hp_resp.generation;

    /* 1. Without driver backend: bind, reset, suspend MUST fail closed */
    devmgr_req_bind_t bind_req = {
        .device_registry_id = id, .expected_generation = gen, .driver_name = "pl011_drv",
    };
    devmgr_resp_status_t sresp = {0};
    assert(call_devmgr(2001U, DEVMGR_OP_BIND_DRIVER, 1U, BH_CAP_RIGHT_WRITE, &bind_req, sizeof(bind_req),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_IPC_STATUS_ERR_UNSUPPORTED);
    assert(sresp.state == DEVMGR_STATE_AVAILABLE);

    /* 2. Install backend returning ERR_UNSUPPORTED -> rolls back cleanly to AVAILABLE */
    devmgr_driver_backend_ops_t ops = {
        .ctx = &g_backend,
        .bind = mock_bind,
        .unbind = mock_unbind,
        .reset = mock_reset,
        .suspend = NULL,
        .resume = NULL,
    };
    devmgr_set_driver_backend_ops(&ops);
    g_backend.next_bind_rc = BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
    assert(call_devmgr(2001U, DEVMGR_OP_BIND_DRIVER, 1U, BH_CAP_RIGHT_WRITE, &bind_req, sizeof(bind_req),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_IPC_STATUS_ERR_UNSUPPORTED);
    assert(sresp.state == DEVMGR_STATE_AVAILABLE);

    /* 3. Backend returns hard bind error -> rolls back driver & transitions to FAILED */
    g_backend.next_bind_rc = BHARAT_STATUS_ERR_INTERNAL;
    assert(call_devmgr(2001U, DEVMGR_OP_BIND_DRIVER, 1U, BH_CAP_RIGHT_WRITE, &bind_req, sizeof(bind_req),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_ERR_INTERNAL);
    assert(sresp.state == DEVMGR_STATE_FAILED);

    /* Cannot bind directly while FAILED */
    g_backend.next_bind_rc = BHARAT_STATUS_OK;
    assert(call_devmgr(2001U, DEVMGR_OP_BIND_DRIVER, 1U, BH_CAP_RIGHT_WRITE, &bind_req, sizeof(bind_req),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_ERR_BAD_STATE);

    /* 4. Recover FAILED -> AVAILABLE (with HW reset confirmation) */
    g_backend.next_reset_rc = BHARAT_STATUS_OK;
    devmgr_req_device_op_t op = {
        .device_registry_id = id, .expected_generation = gen, .op_flags = DEVMGR_OP_FLAG_RESET_HW,
    };
    assert(call_devmgr(2001U, DEVMGR_OP_RECOVER_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &op, sizeof(op),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_OK);
    assert(sresp.state == DEVMGR_STATE_AVAILABLE);
    assert(g_backend.reset_calls == 1U);

    /* 5. Confirmed bind AVAILABLE -> BINDING -> BOUND */
    assert(call_devmgr(2001U, DEVMGR_OP_BIND_DRIVER, 1U, BH_CAP_RIGHT_WRITE, &bind_req, sizeof(bind_req),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_OK);
    assert(sresp.state == DEVMGR_STATE_BOUND);

    /* 6. Unsupported suspend fails closed while keeping BOUND state */
    op.op_flags = 0U;
    assert(call_devmgr(2001U, DEVMGR_OP_SUSPEND_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &op, sizeof(op),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_IPC_STATUS_ERR_UNSUPPORTED);
    assert(sresp.state == DEVMGR_STATE_BOUND);

    /* 7. Enable power ops -> BOUND -> SUSPENDING -> SUSPENDED -> RESUMING -> BOUND */
    ops.suspend = mock_suspend;
    ops.resume = mock_resume;
    devmgr_set_driver_backend_ops(&ops);
    g_backend.next_suspend_rc = BHARAT_STATUS_OK;
    g_backend.next_resume_rc = BHARAT_STATUS_OK;

    assert(call_devmgr(2001U, DEVMGR_OP_SUSPEND_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &op, sizeof(op),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_OK);
    assert(sresp.state == DEVMGR_STATE_SUSPENDED);

    assert(call_devmgr(2001U, DEVMGR_OP_RESUME_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &op, sizeof(op),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_OK);
    assert(sresp.state == DEVMGR_STATE_BOUND);

    /* 8. Fault injection BOUND -> FAILED and recovery FAILED -> AVAILABLE -> rebind */
    op.fault_code = -42;
    assert(call_devmgr(2001U, DEVMGR_OP_REPORT_FAULT, 1U, BH_CAP_RIGHT_WRITE, &op, sizeof(op),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_OK);
    assert(sresp.state == DEVMGR_STATE_FAILED);

    devmgr_resp_query_t qresp = {0};
    assert(call_devmgr(2001U, DEVMGR_OP_QUERY_DEVICE, 1U, BH_CAP_RIGHT_QUERY, &op, sizeof(op),
                       &rep_hdr, &qresp, sizeof(qresp)) == BHARAT_IPC_STATUS_OK);
    assert(qresp.last_fault_code == -42);
    assert(qresp.fault_count == 2U);

    op.fault_code = 0;
    assert(call_devmgr(2001U, DEVMGR_OP_RECOVER_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &op, sizeof(op),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(sresp.state == DEVMGR_STATE_AVAILABLE);
    assert(call_devmgr(2001U, DEVMGR_OP_BIND_DRIVER, 1U, BH_CAP_RIGHT_WRITE, &bind_req, sizeof(bind_req),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(sresp.state == DEVMGR_STATE_BOUND);

    /* 9. Stale generation check rejected */
    devmgr_req_remove_t stale_rem = {.device_registry_id = id, .expected_generation = gen + 99U};
    assert(call_devmgr(2001U, DEVMGR_OP_REMOVE_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &stale_rem, sizeof(stale_rem),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_ERR_BAD_STATE);

    /* 10. Removal of BOUND device unbinds backend, revokes authority, and rejects repeats */
    devmgr_req_remove_t rem = {.device_registry_id = id, .expected_generation = gen};
    g_backend.next_unbind_rc = BHARAT_STATUS_OK;
    assert(call_devmgr(2001U, DEVMGR_OP_REMOVE_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &rem, sizeof(rem),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_OK);
    assert(sresp.state == DEVMGR_STATE_REMOVED);
    assert(g_backend.unbind_calls == 1U);
    assert(g_backend.revoke_calls == 1U);
    assert(g_backend.last_revoked_id == id);
    assert(g_backend.last_revoked_gen == gen);

    /* Repeated removal fails safely */
    assert(call_devmgr(2001U, DEVMGR_OP_REMOVE_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &rem, sizeof(rem),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_IPC_STATUS_ERR_NOT_FOUND);

    bharat_cap_set_validate_backend_for_tests(NULL);
}

static void test_exhaustion_malformed_retry_and_restart(void) {
    reset_sim_ipc();
    devmgr_registry_init();
    bharat_cap_set_validate_backend_for_tests(sim_cap_validate);

    register_cap(1U, 3001U, BHARAT_CAP_OBJ_DEVICE, 0U, BHARAT_CAP_SCOPE_SERVICE,
                 BH_CAP_RIGHT_WRITE | BH_CAP_RIGHT_QUERY);

    bharat_ipc_msg_header_t rep_hdr = {0};
    devmgr_resp_hotplug_t hp_resp = {0};

    /* 1. Fill all 64 registry slots */
    uint32_t first_id = 0U;
    uint32_t first_gen = 0U;
    for (uint32_t i = 0U; i < DEVMGR_MAX_DEVICES; i++) {
        devmgr_req_hotplug_t hp = {
            .bus = 3U, .device_id = i + 1U, .vendor_id = 0x1000U, .class_id = 1U,
            .origin = DEVMGR_ORIGIN_SIMULATED,
        };
        snprintf(hp.name, sizeof(hp.name), "dev-%u", i);
        snprintf(hp.compatible, sizeof(hp.compatible), "sim,dev");
        assert(call_devmgr(3001U, DEVMGR_OP_HOTPLUG_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &hp, sizeof(hp),
                           &rep_hdr, &hp_resp, sizeof(hp_resp)) == BHARAT_IPC_STATUS_OK);
        assert(rep_hdr.status == BHARAT_STATUS_OK);
        if (i == 0U) {
            first_id = hp_resp.device_registry_id;
            first_gen = hp_resp.generation;
        }
    }
    assert(devmgr_get_active_device_count() == DEVMGR_MAX_DEVICES);

    /* 65th device fails with NO_MEMORY */
    devmgr_req_hotplug_t overflow_hp = {
        .bus = 3U, .device_id = 999U, .vendor_id = 0x1000U, .class_id = 1U,
        .origin = DEVMGR_ORIGIN_SIMULATED, .name = "overflow", .compatible = "sim,dev",
    };
    assert(call_devmgr(3001U, DEVMGR_OP_HOTPLUG_DEVICE, 1U, BH_CAP_RIGHT_WRITE,
                       &overflow_hp, sizeof(overflow_hp),
                       &rep_hdr, &hp_resp, sizeof(hp_resp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_ERR_NO_MEMORY);

    /* 2. Capability close retry tracking (BUSY on first close, released on sweep) */
    g_busy_close_once_cap = 1U;
    devmgr_req_remove_t rem = {.device_registry_id = first_id, .expected_generation = first_gen};
    devmgr_resp_status_t sresp = {0};
    assert(call_devmgr(3001U, DEVMGR_OP_REMOVE_DEVICE, 1U, BH_CAP_RIGHT_WRITE, &rem, sizeof(rem),
                       &rep_hdr, &sresp, sizeof(sresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_OK);
    assert(devmgr_get_unreleased_caps_count() == 1U);
    devmgr_sweep_unreleased_caps();
    assert(devmgr_get_unreleased_caps_count() == 0U);

    /* 3. Malformed IPC payloads: truncated payload, bad control char string, unterminated string */
    uint8_t tiny[4] = {0};
    assert(call_devmgr(3001U, DEVMGR_OP_HOTPLUG_DEVICE, 1U, BH_CAP_RIGHT_WRITE, tiny, sizeof(tiny),
                       &rep_hdr, &hp_resp, sizeof(hp_resp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_IPC_STATUS_ERR_LENGTH);

    devmgr_req_hotplug_t bad_str = overflow_hp;
    bad_str.name[2] = '\n';
    assert(call_devmgr(3001U, DEVMGR_OP_HOTPLUG_DEVICE, 1U, BH_CAP_RIGHT_WRITE,
                       &bad_str, sizeof(bad_str),
                       &rep_hdr, &hp_resp, sizeof(hp_resp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_IPC_STATUS_ERR_INVALID);

    memset(bad_str.name, 'A', sizeof(bad_str.name)); /* No NUL terminator */
    assert(call_devmgr(3001U, DEVMGR_OP_HOTPLUG_DEVICE, 1U, BH_CAP_RIGHT_WRITE,
                       &bad_str, sizeof(bad_str),
                       &rep_hdr, &hp_resp, sizeof(hp_resp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_IPC_STATUS_ERR_INVALID);

    /* 4. Clean restart clears registry and bumps slot generations so old handles stay stale */
    devmgr_registry_init();
    assert(devmgr_get_active_device_count() == 0U);
    assert(call_devmgr(3001U, DEVMGR_OP_HOTPLUG_DEVICE, 1U, BH_CAP_RIGHT_WRITE,
                       &overflow_hp, sizeof(overflow_hp),
                       &rep_hdr, &hp_resp, sizeof(hp_resp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_OK);
    assert(hp_resp.generation > first_gen);

    /* Old pre-restart generation is rejected as stale */
    devmgr_req_device_op_t old_q = {.device_registry_id = hp_resp.device_registry_id, .expected_generation = first_gen};
    devmgr_resp_query_t qresp = {0};
    assert(call_devmgr(3001U, DEVMGR_OP_QUERY_DEVICE, 1U, BH_CAP_RIGHT_QUERY,
                       &old_q, sizeof(old_q), &rep_hdr, &qresp, sizeof(qresp)) == BHARAT_IPC_STATUS_OK);
    assert(rep_hdr.status == BHARAT_STATUS_ERR_BAD_STATE);

    bharat_cap_set_validate_backend_for_tests(NULL);
}

int main(void) {
    test_authorization_and_spoofing_via_native_ipc();
    test_full_lifecycle_power_fault_and_rollback();
    test_exhaustion_malformed_retry_and_restart();
    printf("host_test_devmgr: all native IPC authority and lifecycle tests passed.\n");
    return 0;
}
