#include "../vm_manager.h"
#include <assert.h>
#include <stdio.h>
#include <bharat/cap/cap_validate.h>
#include <bharat/uapi/ipc/status.h>

int32_t bharat_ipc_recv_envelope_ex(bharat_ipc_endpoint_t endpoint, bharat_ipc_msg_header_t *header,
                                    void *payload_buf, uint32_t max_size, uint64_t timeout_ticks,
                                    bh_ipc_receive_envelope_v1_t *out_envelope) {
    (void)endpoint; (void)header; (void)payload_buf; (void)max_size; (void)timeout_ticks;
    (void)out_envelope;
    return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
}

int32_t bharat_ipc_send_ex(bharat_ipc_endpoint_t endpoint, const bharat_ipc_msg_header_t *header,
                           const void *payload, uint64_t timeout_ticks) {
    (void)endpoint; (void)header; (void)payload; (void)timeout_ticks;
    return 0;
}

int32_t bharat_ipc_endpoint_close(bharat_ipc_endpoint_t endpoint) {
    (void)endpoint;
    return 0;
}

static bharat_cap_status_t fake_backend(
    bharat_cap_handle_t handle,
    bharat_cap_object_type_t expected_object_type,
    uint64_t expected_object_id,
    uint64_t required_rights,
    const bharat_cap_scope_t *required_scope,
    bharat_cap_validation_result_t *out_result)
{
    (void)required_rights;
    if (!out_result) return BHARAT_CAP_INVALID;
    out_result->allowed = false;
    out_result->status = BHARAT_CAP_INVALID;

    if (handle == 21 && expected_object_type == BHARAT_CAP_OBJ_VM_SPACE && expected_object_id == 9) {
        out_result->allowed = true;
        out_result->status = BHARAT_CAP_OK;
        return BHARAT_CAP_OK;
    }
    if (handle == 22) {
        out_result->status = BHARAT_CAP_STALE;
        return BHARAT_CAP_STALE;
    }
    if (handle == 23 && required_scope && required_scope->kind == BHARAT_CAP_SCOPE_OBJECT && required_scope->scope_id != expected_object_id) {
        out_result->status = BHARAT_CAP_SCOPE_DENIED;
        return BHARAT_CAP_SCOPE_DENIED;
    }
    return BHARAT_CAP_INVALID;
}

int main(void) {
    bharat_cap_set_validate_backend_for_tests(fake_backend);
    vm_manager_init();

    vm_req_map_t map_req = {.aspace_id = 9, .vaddr = 0x1000, .size = 0x1000, .flags = 0};
    vm_resp_map_t map_resp = {0};
    assert(vm_manager_authorize(VM_OP_MAP, &map_req, BHARAT_CAP_INVALID_HANDLE) == BHARAT_IPC_STATUS_ERR_PERM);
    assert(vm_manager_authorize(VM_OP_MAP, &map_req, 22) == BHARAT_IPC_STATUS_ERR_PERM);
    assert(vm_manager_authorize(VM_OP_MAP, &map_req, 21) == BHARAT_IPC_STATUS_OK);
    assert(vm_manager_handle_map(&map_req, &map_resp) == BHARAT_IPC_STATUS_OK);

    vm_req_unmap_t unmap_req = {.region_id = map_resp.region_id};
    assert(vm_manager_authorize(VM_OP_UNMAP, &unmap_req, 23) == BHARAT_IPC_STATUS_ERR_PERM);

    // V1 adapter failure/fallback testing
    assert(bh_vm_authority_ops_installed() == false);
    assert(bh_vm_set_authority_ops(NULL) == BHARAT_IPC_STATUS_ERR_UNSUPPORTED);
    assert(bh_vm_authority_ops_installed() == false);

    bh_vm_create_space_request_v1_t create_req = {
        .abi_version = BH_VM_INTERFACE_VERSION_V1,
        .struct_size = sizeof(bh_vm_create_space_request_v1_t),
        .memory_profile = 0,
        .timing_class = 0
    };
    assert(vm_manager_authorize(BH_VM_OP_CREATE_SPACE_V1, &create_req, BHARAT_CAP_INVALID_HANDLE) == BHARAT_IPC_STATUS_ERR_PERM);
    assert(vm_manager_authorize(BH_VM_OP_CREATE_SPACE_V1, &create_req, 22) == BHARAT_IPC_STATUS_ERR_PERM);
    // Note: CREATE_SPACE_V1 target object ID is 0, so it bypasses scope check in fake backend

    bh_vm_map_request_v1_t map_req_v1 = {
        .abi_version = BH_VM_INTERFACE_VERSION_V1,
        .struct_size = sizeof(bh_vm_map_request_v1_t),
        .vm_space_handle = 9,
        .vaddr = 0x1000,
        .size = 0x1000,
        .protection = 0,
        .memory_type = 0
    };
    assert(vm_manager_authorize(BH_VM_OP_MAP_V1, &map_req_v1, BHARAT_CAP_INVALID_HANDLE) == BHARAT_IPC_STATUS_ERR_PERM);
    assert(vm_manager_authorize(BH_VM_OP_MAP_V1, &map_req_v1, 22) == BHARAT_IPC_STATUS_ERR_PERM);
    assert(vm_manager_authorize(BH_VM_OP_MAP_V1, &map_req_v1, 21) == BHARAT_IPC_STATUS_OK);

    bh_vm_unmap_request_v1_t unmap_req_v1 = {
        .abi_version = BH_VM_INTERFACE_VERSION_V1,
        .struct_size = sizeof(bh_vm_unmap_request_v1_t),
        .vm_space_handle = 9,
        .region_handle = 0
    };
    assert(vm_manager_authorize(BH_VM_OP_UNMAP_V1, &unmap_req_v1, BHARAT_CAP_INVALID_HANDLE) == BHARAT_IPC_STATUS_ERR_PERM);
    assert(vm_manager_authorize(BH_VM_OP_UNMAP_V1, &unmap_req_v1, 22) == BHARAT_IPC_STATUS_ERR_PERM);
    assert(vm_manager_authorize(BH_VM_OP_UNMAP_V1, &unmap_req_v1, 23) == BHARAT_IPC_STATUS_ERR_PERM);

    bh_vm_create_space_response_v1_t create_resp = {0};
    // Should fail closed with unsupported when ops are not valid
    assert(bh_vm_handle_create_space_v1(&create_req, &create_resp) == BHARAT_IPC_STATUS_ERR_UNSUPPORTED);
    assert(bh_vm_get_active_spaces_count() == 0);

    // Test incomplete backend registration is rejected
    bh_vm_authority_ops_t bad_ops = {0};
    assert(bh_vm_set_authority_ops(&bad_ops) == BHARAT_IPC_STATUS_ERR_UNSUPPORTED);
    assert(bh_vm_authority_ops_installed() == false);

    // Test missing kernel authority fails gracefully for mapping operations
    bh_vm_map_response_v1_t map_resp_v1 = {0};
    // Need to create a fake space to test map rollback, but we can't because create_space fails closed!
    // So map_v1 will fail with NOT_FOUND for the space handle first
    assert(bh_vm_handle_map_v1(&map_req_v1, &map_resp_v1) == BHARAT_IPC_STATUS_ERR_NOT_FOUND);

    puts("vm_manager capability negative tests passed");
    return 0;
}
