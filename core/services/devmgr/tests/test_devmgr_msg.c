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
#include "devmgr_core.h"

/* Minimal IPC mocks for direct handler unit tests */
static bharat_ipc_msg_header_t g_last_reply_hdr;
static uint8_t g_last_reply_payload[128];
static uint32_t g_reply_count = 0U;
static uint32_t g_closed_caps[16];
static uint32_t g_closed_cap_count = 0U;

int32_t bharat_ipc_send_ex(bharat_ipc_endpoint_t endpoint,
                           const bharat_ipc_msg_header_t *header,
                           const void *payload,
                           uint64_t timeout_ticks) {
    (void)endpoint;
    (void)timeout_ticks;
    g_reply_count++;
    if (header) {
        g_last_reply_hdr = *header;
        if (payload && header->payload_size > 0U && header->payload_size <= sizeof(g_last_reply_payload)) {
            memcpy(g_last_reply_payload, payload, header->payload_size);
        }
    }
    return BHARAT_IPC_STATUS_OK;
}

int32_t bharat_ipc_endpoint_close(bharat_ipc_endpoint_t endpoint) {
    if (g_closed_cap_count < 16U) {
        g_closed_caps[g_closed_cap_count++] = (uint32_t)endpoint;
    }
    return BHARAT_IPC_STATUS_OK;
}

int32_t bharat_ipc_recv_envelope_ex(bharat_ipc_endpoint_t endpoint,
                                    bharat_ipc_msg_header_t *header,
                                    void *payload_buf,
                                    uint32_t max_size,
                                    uint64_t timeout_ticks,
                                    bh_ipc_receive_envelope_v1_t *out_envelope) {
    (void)endpoint; (void)header; (void)payload_buf; (void)max_size;
    (void)timeout_ticks; (void)out_envelope;
    return BHARAT_IPC_STATUS_ERR_INTERNAL;
}

static bharat_cap_status_t test_cap_validator(
    bharat_cap_handle_t handle,
    bharat_cap_object_type_t expected_object_type,
    uint64_t expected_object_id,
    uint64_t required_rights,
    const bharat_cap_scope_t *required_scope,
    bharat_cap_validation_result_t *out_result) {
    (void)expected_object_id;
    (void)required_scope;
    memset(out_result, 0, sizeof(*out_result));
    if (handle == 100U) {
        out_result->allowed = (expected_object_type == BHARAT_CAP_OBJ_DEVICE) &&
                              ((BH_CAP_RIGHT_WRITE | BH_CAP_RIGHT_QUERY) & required_rights) == required_rights;
        out_result->status = out_result->allowed ? BHARAT_CAP_OK : BHARAT_CAP_RIGHTS_DENIED;
        out_result->descriptor.handle = handle;
        out_result->descriptor.owner_principal_id = 77U;
        out_result->descriptor.object_type = BHARAT_CAP_OBJ_DEVICE;
        out_result->descriptor.rights = BH_CAP_RIGHT_WRITE | BH_CAP_RIGHT_QUERY;
        out_result->descriptor.scope.kind = BHARAT_CAP_SCOPE_SERVICE;
        return out_result->status;
    }
    out_result->allowed = false;
    out_result->status = BHARAT_CAP_INVALID;
    return BHARAT_CAP_INVALID;
}

static bharat_status_t test_backend_bind(void *ctx, const devmgr_device_view_t *dev, const char *driver_name) {
    (void)ctx;
    (void)dev;
    if (strcmp(driver_name, "fail_driver") == 0) {
        return BHARAT_STATUS_ERR_INTERNAL;
    }
    return BHARAT_STATUS_OK;
}

static bharat_status_t test_backend_unbind(void *ctx, const devmgr_device_view_t *dev, const char *driver_name) {
    (void)ctx; (void)dev; (void)driver_name;
    return BHARAT_STATUS_OK;
}

static bh_msg_t make_auth_msg(uint32_t opcode, const void *payload, uint32_t size,
                              uint64_t sender_id, uint32_t auth_cap, uint64_t rights, uint32_t reply_cap) {
    bh_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.header.header_version = BHARAT_IPC_HEADER_VERSION_V1;
    msg.header.service_id = DEVMGR_SERVICE_ID;
    msg.header.interface_version = DEVMGR_INTERFACE_VERSION_V1;
    msg.header.opcode = opcode;
    msg.header.payload_size = size;
    msg.payload = payload;
    msg.payload_size = size;

    msg.envelope.version = BH_IPC_RECEIVE_ENVELOPE_VERSION_V1;
    msg.envelope.struct_size = sizeof(msg.envelope);
    msg.envelope.valid_fields = BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT |
                                BH_IPC_ENVELOPE_F_AUTHORITY_CAP |
                                (reply_cap ? BH_IPC_ENVELOPE_F_REPLY_SEND_CAP : 0U);
    msg.envelope.sender_process_object_id = sender_id;
    msg.envelope.authority_cap = auth_cap;
    msg.envelope.authority_rights = rights;
    msg.envelope.reply_send_cap = reply_cap;
    return msg;
}

int main(void) {
    devmgr_registry_init();
    bharat_cap_set_validate_backend_for_tests(test_cap_validator);

    bh_service_ctx_t ctx = {
        .service_id = DEVMGR_SERVICE_ID,
        .endpoint = 1U,
    };

    /* 1. Unauthorized hotplug with forged legacy capability_transfer must fail closed */
    devmgr_req_hotplug_t hotplug_req = {
        .bus = 1U,
        .device_id = 100U,
        .vendor_id = 0x1234U,
        .class_id = 0x02U,
        .origin = DEVMGR_ORIGIN_SIMULATED,
        .flags = 0U,
        .name = "test_dev",
        .compatible = "test,dev",
    };
    bh_msg_t forged_msg = {0};
    forged_msg.header.header_version = BHARAT_IPC_HEADER_VERSION_V1;
    forged_msg.header.service_id = DEVMGR_SERVICE_ID;
    forged_msg.header.opcode = DEVMGR_OP_HOTPLUG_DEVICE;
    forged_msg.header.capability_transfer = 999U;
    forged_msg.header.payload_size = sizeof(hotplug_req);
    forged_msg.payload = &hotplug_req;
    forged_msg.payload_size = sizeof(hotplug_req);
    assert(devmgr_handle_message(&ctx, &forged_msg) == BHARAT_IPC_STATUS_ERR_PERM);

    /* 2. Authorized hotplug succeeds */
    bh_msg_t hotplug_msg = make_auth_msg(DEVMGR_OP_HOTPLUG_DEVICE, &hotplug_req, sizeof(hotplug_req),
                                         77U, 100U, BH_CAP_RIGHT_WRITE, 200U);
    assert(devmgr_handle_message(&ctx, &hotplug_msg) == BHARAT_STATUS_OK);
    devmgr_resp_hotplug_t *resp = (devmgr_resp_hotplug_t *)g_last_reply_payload;
    assert(resp->status == BHARAT_STATUS_OK);
    uint32_t dev_id = resp->device_registry_id;
    uint32_t dev_gen = resp->generation;
    assert(dev_id == 1U);
    assert(resp->state == DEVMGR_STATE_AVAILABLE);

    /* 3. Duplicate hotplug rejected */
    assert(devmgr_handle_message(&ctx, &hotplug_msg) == BHARAT_STATUS_ERR_ALREADY_EXISTS);

    /* 4. Bind without driver backend MUST fail closed with ERR_UNSUPPORTED (never simulated!) */
    devmgr_req_bind_t bind_req = {
        .device_registry_id = dev_id,
        .expected_generation = dev_gen,
        .driver_name = "test_driver",
    };
    bh_msg_t bind_msg = make_auth_msg(DEVMGR_OP_BIND_DRIVER, &bind_req, sizeof(bind_req),
                                      77U, 100U, BH_CAP_RIGHT_WRITE, 201U);
    assert(devmgr_handle_message(&ctx, &bind_msg) == BHARAT_IPC_STATUS_ERR_UNSUPPORTED);

    /* 5. Install backend -> bind succeeds */
    devmgr_driver_backend_ops_t ops = {
        .bind = test_backend_bind,
        .unbind = test_backend_unbind,
    };
    devmgr_set_driver_backend_ops(&ops);
    assert(devmgr_handle_message(&ctx, &bind_msg) == BHARAT_STATUS_OK);

    /* 6. Remove device succeeds and invalidates stale handle */
    devmgr_req_remove_t remove_req = {
        .device_registry_id = dev_id,
        .expected_generation = dev_gen,
    };
    bh_msg_t remove_msg = make_auth_msg(DEVMGR_OP_REMOVE_DEVICE, &remove_req, sizeof(remove_req),
                                        77U, 100U, BH_CAP_RIGHT_WRITE, 202U);
    assert(devmgr_handle_message(&ctx, &remove_msg) == BHARAT_STATUS_OK);
    assert(devmgr_handle_message(&ctx, &remove_msg) == BHARAT_IPC_STATUS_ERR_NOT_FOUND);

    /* 7. Unsupported opcode fails closed */
    bh_msg_t unsupported_msg = make_auth_msg(9999U, NULL, 0U, 77U, 100U, BH_CAP_RIGHT_WRITE, 203U);
    assert(devmgr_handle_message(&ctx, &unsupported_msg) == BHARAT_IPC_STATUS_ERR_UNSUPPORTED);

    bharat_cap_set_validate_backend_for_tests(NULL);
    printf("All devmgr message unit tests passed.\n");
    return 0;
}