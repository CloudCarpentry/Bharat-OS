#include "vm_manager.h"
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#include <bharat/uapi/syscall_args.h>
#include <bharat/uapi/system/vmm.h>

/* A kernel space reference is the capability to that address space. */

static bharat_status_t invoke(uint32_t cap, uint32_t op, bh_vm_request_t *req,
                              bh_vm_result_t *result) {
    req->version = BH_VM_ABI_VERSION;
    req->struct_size = sizeof(*req);
    bharat_sys_cap_invoke_args_t args = {.cap_id = cap, .opcode = op,
        .arg0 = (uintptr_t)req, .arg1 = (uintptr_t)result};
    int status = bharat_syscall(BH_SYS_CAPABILITY_INVOKE, (uintptr_t)&args, 0, 0, 0, 0, 0);
    return status == 0 ? BHARAT_IPC_STATUS_OK : BHARAT_IPC_STATUS_ERR_INTERNAL;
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

/* The kernel maps only memory that the caller proves it owns with a memory
 * capability, and a v1 request has no field for one. */
static bharat_status_t native_map(void *ctx, bh_vm_kernel_space_ref_t ref,
                                  const bh_vm_map_request_v1_t *req) {
    (void)ctx; (void)ref; (void)req;
    return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
}

static bharat_status_t native_unmap(void *ctx, bh_vm_kernel_space_ref_t ref,
                                    uint64_t vaddr, uint64_t length) {
    (void)ctx;
    bh_vm_request_t request = {.address = vaddr, .length = length};
    return invoke((uint32_t)ref.space_id, BH_VM_OP_UNMAP, &request, NULL);
}

static bharat_status_t native_protect(void *ctx, bh_vm_kernel_space_ref_t ref,
                                      uint64_t vaddr, uint64_t length,
                                      uint64_t protection, uint64_t memory_type) {
    (void)ctx;
    if (memory_type != 0U) return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
    bh_vm_request_t request = {.address = vaddr, .length = length, .protection = protection};
    return invoke((uint32_t)ref.space_id, BH_VM_OP_PROTECT, &request, NULL);
}

static bharat_status_t native_query(void *ctx, bh_vm_kernel_space_ref_t ref,
                                    uint64_t vaddr, bh_vm_kernel_query_result_t *out_res) {
    (void)ctx;
    if (!out_res) return BHARAT_IPC_STATUS_ERR_INVALID;
    bh_vm_request_t request = {.address = vaddr, .length = 1U};
    bh_vm_result_t result = {0};
    bharat_status_t status = invoke((uint32_t)ref.space_id, BH_VM_OP_QUERY, &request, &result);
    if (status != BHARAT_IPC_STATUS_OK) return status;
    *out_res = (bh_vm_kernel_query_result_t){.state = BH_VM_REGION_STATE_MAPPED_V1,
        .vaddr = result.address, .size = result.length, .protection = result.protection};
    return BHARAT_IPC_STATUS_OK;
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
        .protect = native_protect, .query = native_query};
    return bh_vm_set_authority_ops(&ops);
}
