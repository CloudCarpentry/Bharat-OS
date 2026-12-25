#include <bharat/vm/client.h>
#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/capability/rights.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#include <bharat/uapi/syscall_args.h>
#include <bharat/uapi/system/memory.h>
#include <bharat/uapi/vm_manager/contract.h>
#include <ipc_user.h>

static bharat_status_t call(const bh_vm_client_t *client, uint32_t opcode, const void *request,
                            uint32_t request_size, uint32_t cap, uint64_t cap_rights,
                            void *response, uint32_t response_size) {
    if (!client || client->service == 0U) return BHARAT_IPC_STATUS_ERR_INVALID;
    const bharat_ipc_msg_header_t header = {
        .header_version = BHARAT_IPC_HEADER_VERSION_V1, .service_id = VM_MANAGER_SERVICE_ID,
        .interface_version = BH_VM_INTERFACE_VERSION_V1, .opcode = opcode,
        .payload_size = request_size, .capability_transfer = cap};
    bharat_ipc_msg_header_t reply = {0};
    int32_t status = bharat_ipc_call_cap_ex(client->service, &header, request, cap_rights,
                                            &reply, response, response_size,
                                            BH_VM_CLIENT_TIMEOUT_TICKS);
    if (status != BHARAT_IPC_STATUS_OK) return status;
    if (reply.capability_transfer != 0U) {
        (void)bharat_ipc_endpoint_close(reply.capability_transfer);
        return BHARAT_IPC_STATUS_ERR_DECODE;
    }
    if (reply.status != BHARAT_IPC_STATUS_OK) return reply.status;
    return reply.payload_size == response_size ? BHARAT_IPC_STATUS_OK
                                               : BHARAT_IPC_STATUS_ERR_LENGTH;
}

bharat_status_t bh_vm_client_open(bh_vm_client_t *client) {
    if (!client) return BHARAT_IPC_STATUS_ERR_INVALID;
    *client = (bh_vm_client_t){0};
    int found = namesvc_lookup(VM_MANAGER_SERVICE_NAME, NULL, &client->service, NULL);
    if (found != NAMESVC_STATUS_OK || client->service == 0U) {
        client->service = 0U;
        return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    }
    return BHARAT_IPC_STATUS_OK;
}

void bh_vm_client_close(bh_vm_client_t *client) {
    if (!client) return;
    (void)ipc_endpoint_close((uint32_t)client->service);
    *client = (bh_vm_client_t){0};
}

bharat_status_t bh_vm_space_create(const bh_vm_client_t *client, uint32_t profile,
                                   bh_vm_space_handle_t *out_space) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    if (!client || !out_space || !startup) return BHARAT_IPC_STATUS_ERR_INVALID;
    const bh_vm_create_space_request_v1_t request = {.abi_version = BH_VM_INTERFACE_VERSION_V1,
        .struct_size = sizeof(request), .memory_profile = profile};
    bh_vm_create_space_response_v1_t response = {0};
    bharat_status_t status = call(client, BH_VM_OP_CREATE_SPACE_V1, &request, sizeof(request),
                                  (uint32_t)startup->bootstrap.self_process_cap,
                                  BH_CAP_RIGHT_QUERY,
                                  &response, sizeof(response));
    if (status == BHARAT_IPC_STATUS_OK) *out_space = response.vm_space_handle;
    return status;
}

bharat_status_t bh_vm_space_attach_own(const bh_vm_client_t *client,
                                       bh_vm_space_handle_t *out_space) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    if (!client || !out_space || !startup) return BHARAT_IPC_STATUS_ERR_INVALID;
    const bh_vm_attach_space_request_v1_t request = {.abi_version = BH_VM_INTERFACE_VERSION_V1,
        .struct_size = sizeof(request)};
    bh_vm_create_space_response_v1_t response = {0};
    bharat_status_t status = call(client, BH_VM_OP_ATTACH_SPACE_V1, &request, sizeof(request),
                                  (uint32_t)startup->bootstrap.self_process_cap,
                                  BH_CAP_RIGHT_MEMORY_MAP | BH_CAP_RIGHT_MEMORY_UNMAP |
                                      BH_CAP_RIGHT_QUERY,
                                  &response, sizeof(response));
    if (status == BHARAT_IPC_STATUS_OK) *out_space = response.vm_space_handle;
    return status;
}

bharat_status_t bh_vm_space_destroy(const bh_vm_client_t *client, bh_vm_space_handle_t space) {
    const bh_vm_destroy_space_request_v1_t request = {.abi_version = BH_VM_INTERFACE_VERSION_V1,
        .struct_size = sizeof(request), .vm_space_handle = space};
    bh_vm_destroy_space_response_v1_t response = {0};
    return call(client, BH_VM_OP_DESTROY_SPACE_V1, &request, sizeof(request), 0U, 0U,
                &response, sizeof(response));
}

bharat_status_t bh_vm_region_map(const bh_vm_client_t *client, bh_vm_space_handle_t space,
                                 uint64_t address, uint64_t length, uint64_t protection,
                                 uint32_t memory_cap, bh_vm_region_handle_t *out_region) {
    if (!out_region || memory_cap == 0U) return BHARAT_IPC_STATUS_ERR_INVALID;
    const bh_vm_map_request_v1_t request = {.abi_version = BH_VM_INTERFACE_VERSION_V1,
        .struct_size = sizeof(request), .vm_space_handle = space, .vaddr = address,
        .size = length, .protection = protection};
    bh_vm_map_response_v1_t response = {0};
    bharat_status_t status = call(client, BH_VM_OP_MAP_V1, &request, sizeof(request),
                                  memory_cap, BH_CAP_RIGHT_MEMORY_MAP | BH_CAP_RIGHT_DELEGATE,
                                  &response, sizeof(response));
    if (status == BHARAT_IPC_STATUS_OK) *out_region = response.region_handle;
    return status;
}

bharat_status_t bh_vm_region_unmap(const bh_vm_client_t *client, bh_vm_space_handle_t space,
                                   bh_vm_region_handle_t region) {
    const bh_vm_unmap_request_v1_t request = {.abi_version = BH_VM_INTERFACE_VERSION_V1,
        .struct_size = sizeof(request), .vm_space_handle = space, .region_handle = region};
    bh_vm_unmap_response_v1_t response = {0};
    return call(client, BH_VM_OP_UNMAP_V1, &request, sizeof(request), 0U, 0U,
                &response, sizeof(response));
}

bharat_status_t bh_vm_region_protect(const bh_vm_client_t *client, bh_vm_space_handle_t space,
                                     bh_vm_region_handle_t region, uint64_t protection) {
    const bh_vm_protect_request_v1_t request = {.abi_version = BH_VM_INTERFACE_VERSION_V1,
        .struct_size = sizeof(request), .vm_space_handle = space, .region_handle = region,
        .new_protection = protection};
    bh_vm_protect_response_v1_t response = {0};
    return call(client, BH_VM_OP_PROTECT_V1, &request, sizeof(request), 0U, 0U,
                &response, sizeof(response));
}

bharat_status_t bh_vm_region_query(const bh_vm_client_t *client, bh_vm_space_handle_t space,
                                   bh_vm_region_handle_t region,
                                   bh_vm_query_response_v1_t *out) {
    if (!out) return BHARAT_IPC_STATUS_ERR_INVALID;
    const bh_vm_query_request_v1_t request = {.abi_version = BH_VM_INTERFACE_VERSION_V1,
        .struct_size = sizeof(request), .vm_space_handle = space, .region_handle = region};
    return call(client, BH_VM_OP_QUERY_V1, &request, sizeof(request), 0U, 0U,
                out, sizeof(*out));
}

bharat_status_t bh_memory_create(uint64_t length, uint32_t *out_memory_cap) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    if (!startup || !out_memory_cap) return BHARAT_IPC_STATUS_ERR_INVALID;
    const bh_memory_request_t request = {.version = BH_MEMORY_ABI_VERSION,
        .struct_size = sizeof(request), .length = length};
    bh_memory_result_t result = {0};
    bharat_sys_cap_invoke_args_t args = {
        .cap_id = (uint32_t)startup->bootstrap.self_process_cap,
        .opcode = BH_MEMORY_OP_CREATE, .arg0 = (uintptr_t)&request,
        .arg1 = (uintptr_t)&result};
    if (bharat_syscall(BH_SYS_CAPABILITY_INVOKE, (uintptr_t)&args, 0, 0, 0, 0, 0) != 0)
        return BHARAT_STATUS_ERR_NO_MEMORY;
    *out_memory_cap = result.memory_cap;
    return BHARAT_IPC_STATUS_OK;
}

bharat_status_t bh_memory_close(uint32_t memory_cap) {
    return bharat_ipc_endpoint_close(memory_cap);
}
