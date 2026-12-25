#include "vm_manager.h"
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#include <bharat/uapi/syscall/bh_syscall_status.h>
#include <bharat/uapi/syscall_args.h>
#include <bharat/uapi/system/vmm.h>

/* A kernel space reference is the capability to that address space, or to the process that
 * runs in it. Then the operations are the BH_VM_OP_PROCESS_* ones. */

static long invoke_capability(uint32_t cap, uint32_t op, const void *req, void *result) {
    bharat_sys_cap_invoke_args_t args = {.cap_id = cap, .opcode = op,
        .arg0 = (uintptr_t)req, .arg1 = (uintptr_t)result};
    return bharat_syscall(BH_SYS_CAPABILITY_INVOKE, (uintptr_t)&args, 0, 0, 0, 0, 0);
}

static bharat_status_t status_from_kernel(long status) {
    switch (status) {
    case BH_OK: return BHARAT_IPC_STATUS_OK;
    case BH_ERR_NOT_FOUND: return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    case BH_ERR_NOT_SUPPORTED: return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
    case BH_ERR_INVALID_ARGUMENT:
    case BH_ERR_OVERFLOW: return BHARAT_IPC_STATUS_ERR_INVALID;
    case BH_ERR_NO_MEMORY:
    case BH_ERR_RESOURCE_EXHAUSTED: return BHARAT_STATUS_ERR_NO_MEMORY;
    case BH_ERR_BAD_CAPABILITY:
    case BH_ERR_STALE_CAPABILITY:
    case BH_ERR_WRONG_TYPE:
    case BH_ERR_INSUFFICIENT_RIGHTS: return BHARAT_IPC_STATUS_ERR_PERM;
    default: return BHARAT_IPC_STATUS_ERR_INTERNAL;
    }
}

static bharat_status_t invoke(uint32_t cap, uint32_t op, bh_vm_request_t *req,
                              bh_vm_result_t *result) {
    req->version = BH_VM_ABI_VERSION;
    req->struct_size = sizeof(*req);
    return status_from_kernel(invoke_capability(cap, op, req, result));
}

/* The kernel answers from the capability alone, so a failure is never a temporary one. */
static bool native_client_alive(void *ctx, uint32_t process_cap, uint64_t process_object_id) {
    (void)ctx;
    return invoke_capability(process_cap, BH_PROCESS_OP_IS,
                             (void *)(uintptr_t)(uint32_t)process_object_id,
                             (void *)(uintptr_t)(uint32_t)(process_object_id >> 32)) == BH_OK;
}

static bharat_status_t native_space_create(void *ctx, const bh_vm_create_space_request_v1_t *req,
                                           bh_vm_kernel_space_ref_t *out_ref) {
    (void)ctx;
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    if (!startup || !req || !out_ref) return BHARAT_IPC_STATUS_ERR_INVALID;
    bh_vm_request_t request = {.profile = req->memory_profile, .timing_class = req->timing_class};
    bh_vm_result_t result = {0};
    bharat_status_t status = invoke((uint32_t)startup->bootstrap.self_process_cap,
                                    BH_VM_OP_CREATE, &request, &result);
    if (status == BHARAT_IPC_STATUS_OK) out_ref->space_id = result.space_cap;
    return status;
}

static bharat_status_t native_space_destroy(void *ctx, bh_vm_kernel_space_ref_t ref) {
    (void)ctx;
    bh_vm_request_t request = {0};
    return invoke((uint32_t)ref.space_id, BH_VM_OP_DESTROY, &request, NULL);
}

static bharat_status_t native_map(void *ctx, bh_vm_kernel_space_ref_t ref,
                                  const bh_vm_map_request_v1_t *req, uint32_t memory_cap) {
    (void)ctx;
    if (req->memory_type != 0U) return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
    bh_vm_request_t request = {.address = req->vaddr, .length = req->size,
        .protection = req->protection, .backing_cap = memory_cap};
    return invoke((uint32_t)ref.space_id, ref.is_process ? BH_VM_OP_PROCESS_MAP : BH_VM_OP_MAP,
                  &request, NULL);
}

static bharat_status_t native_unmap(void *ctx, bh_vm_kernel_space_ref_t ref,
                                    uint64_t vaddr, uint64_t length) {
    (void)ctx;
    bh_vm_request_t request = {.address = vaddr, .length = length};
    bharat_status_t status = invoke((uint32_t)ref.space_id,
                                    ref.is_process ? BH_VM_OP_PROCESS_UNMAP : BH_VM_OP_UNMAP,
                                    &request, NULL);
    /* The kernel ended the mapping already if the client took its memory back, or if the
     * process ended */
    if (status == BHARAT_IPC_STATUS_ERR_NOT_FOUND ||
        (ref.is_process &&
         invoke_capability((uint32_t)ref.space_id, BH_ENDPOINT_OP_PROBE, NULL, NULL) != BH_OK))
        return BHARAT_IPC_STATUS_OK;
    return status;
}

static bharat_status_t native_protect(void *ctx, bh_vm_kernel_space_ref_t ref,
                                      uint64_t vaddr, uint64_t length,
                                      uint64_t protection, uint64_t memory_type) {
    (void)ctx;
    if (memory_type != 0U) return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
    bh_vm_request_t request = {.address = vaddr, .length = length, .protection = protection};
    return invoke((uint32_t)ref.space_id,
                  ref.is_process ? BH_VM_OP_PROCESS_PROTECT : BH_VM_OP_PROTECT, &request, NULL);
}

static bharat_status_t native_query(void *ctx, bh_vm_kernel_space_ref_t ref,
                                    uint64_t vaddr, bh_vm_kernel_query_result_t *out_res) {
    (void)ctx;
    if (!out_res) return BHARAT_IPC_STATUS_ERR_INVALID;
    bh_vm_request_t request = {.address = vaddr, .length = 1U};
    bh_vm_result_t result = {0};
    bharat_status_t status = invoke((uint32_t)ref.space_id,
                                    ref.is_process ? BH_VM_OP_PROCESS_QUERY : BH_VM_OP_QUERY,
                                    &request, &result);
    if (status != BHARAT_IPC_STATUS_OK) return status;
    *out_res = (bh_vm_kernel_query_result_t){.state = BH_VM_REGION_STATE_MAPPED_V1,
        .vaddr = result.address, .size = result.length, .protection = result.protection};
    return BHARAT_IPC_STATUS_OK;
}

static bh_vm_release_t native_release_cap(void *ctx, uint32_t cap) {
    (void)ctx;
    switch (invoke_capability(cap, BH_CAP_OP_CLOSE, NULL, NULL)) {
    case BH_OK:
    /* The client took the capability back first */
    case BH_ERR_NOT_FOUND:
    case BH_ERR_STALE_CAPABILITY:
        return BH_VM_RELEASE_DONE;
    case BH_ERR_TIMEOUT:
    case BH_ERR_TRY_AGAIN:
        return BH_VM_RELEASE_RETRY;
    default:
        return BH_VM_RELEASE_FAILED;
    }
}

/* Two spaces must be separate objects, and an ended one must stay unusable. */
static bool kernel_spaces_work(void) {
    const bh_vm_create_space_request_v1_t req = {.memory_profile = BH_VM_PROFILE_MMU};
    bh_vm_kernel_space_ref_t first = {0};
    bh_vm_kernel_space_ref_t second = {0};
    if (native_space_create(NULL, &req, &first) != BHARAT_IPC_STATUS_OK) return false;
    if (native_space_create(NULL, &req, &second) != BHARAT_IPC_STATUS_OK) {
        (void)native_space_destroy(NULL, first);
        return false;
    }
    bool separate = first.space_id != second.space_id;
    bool ended = native_space_destroy(NULL, first) == BHARAT_IPC_STATUS_OK &&
                 native_space_destroy(NULL, first) != BHARAT_IPC_STATUS_OK;
    return native_space_destroy(NULL, second) == BHARAT_IPC_STATUS_OK && separate && ended;
}

bharat_status_t bh_vm_install_native_kernel_ops(void) {
    if (!kernel_spaces_work()) return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
    const bh_vm_authority_ops_t ops = {.space_create = native_space_create,
        .space_destroy = native_space_destroy, .map = native_map, .unmap = native_unmap,
        .protect = native_protect, .query = native_query,
        .client_alive = native_client_alive, .release_cap = native_release_cap};
    return bh_vm_set_authority_ops(&ops);
}
