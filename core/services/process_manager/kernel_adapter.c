#include "process_manager.h"
#include "system_info.h"
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#include <bharat/uapi/syscall_args.h>

static int invoke(uint32_t cap, uint32_t op, const void *req, void *out) {
    bharat_sys_cap_invoke_args_t args = {.cap_id = cap, .opcode = op,
        .arg0 = (uintptr_t)req, .arg1 = (uintptr_t)out};
    int status = bharat_syscall(BH_SYS_CAPABILITY_INVOKE, (uintptr_t)&args, 0, 0, 0, 0, 0);
    return status == 0 ? BHARAT_IPC_STATUS_OK : BHARAT_IPC_STATUS_ERR_INTERNAL;
}

bool bh_pm_query_kernel(uint32_t operation, uint32_t number, void *out) {
    return invoke(bharat_runtime_get_bootstrap_cap(), operation, (const void *)(uintptr_t)number, out) ==
           BHARAT_IPC_STATUS_OK;
}

bool bh_pm_query_memory(uint32_t process_cap, uint64_t *out_used) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    bh_process_memory_t memory = {0};
    if (process_cap == 0U && startup) process_cap = (uint32_t)startup->bootstrap.self_process_cap;
    if (invoke(process_cap, BH_PROCESS_OP_QUERY_MEMORY, NULL, &memory) != BHARAT_IPC_STATUS_OK) return false;
    *out_used = memory.used;
    return true;
}

static bharat_status_t native_create(void *ctx, const bh_pm_kernel_create_req_t *req,
                                     bh_pm_kernel_process_t *out) {
    (void)ctx;
    if (!req || !out || !req->image_bytes || !req->image_size) return BHARAT_IPC_STATUS_ERR_INVALID;
    bh_process_image_request_t request = {.version = BH_BOOTSTRAP_SERVICE_ABI,
        .priority = req->priority, .image_address = (uintptr_t)req->image_bytes,
        .image_size = req->image_size};
    for (size_t i = 0; i < sizeof(request.name) - 1; ++i) request.name[i] = req->name[i];
    bh_process_image_result_t result = {0};
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    if (!startup) return BHARAT_IPC_STATUS_ERR_INTERNAL;
    static uint32_t last_cpu = UINT32_MAX;
    if (last_cpu == UINT32_MAX) last_cpu = (uint32_t)startup->bootstrap.home_core_id;
    /* At home on a CPU that does not run it, a program would travel for its system calls */
    const uint32_t cpus = bharat_bootstrap_cpus_that_run(
        (uint32_t)startup->bootstrap.online_core_mask, req->priority);
    const uint32_t cpu = bh_pm_choose_home_cpu(req->affinity_mask, cpus, last_cpu);
    if (cpu == UINT32_MAX) return BHARAT_IPC_STATUS_ERR_INVALID;
    int status = invoke(bharat_runtime_get_bootstrap_cap(),
                        BH_BOOTSTRAP_OP_CREATE_IMAGE | BH_BOOTSTRAP_ON_CPU(cpu), &request, &result);
    if (status == 0) {
        last_cpu = cpu;
        if (bh_process_image_home_cpu(&result) != startup->bootstrap.home_core_id) {
            bharat_runtime_log("PROCESS_MANAGER: PROGRAM_ON_ANOTHER_CPU\n");
        }
        out->pid = result.process_id;
        out->cap = result.process_cap;
        out->event_send_cap = req->event_send_cap;
        out->service_id = req->service_id;
    }
    return status;
}

static bharat_status_t native_space(void *ctx, bh_pm_kernel_process_t *proc,
                                    uint32_t profile, bh_vm_kernel_space_t *out) {
    (void)ctx;
    if (profile != 0) return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
    bh_process_image_result_t result = {0};
    int status = invoke(proc->cap, BH_PROCESS_OP_QUERY, NULL, &result);
    if (status == 0 && result.process_id == proc->pid) out->space_id = result.process_id;
    else return BHARAT_IPC_STATUS_ERR_INTERNAL;
    return status;
}

static bharat_status_t native_image(void *ctx, bh_pm_kernel_process_t *proc,
    bh_vm_kernel_space_t *space, const bh_user_image_plan_v1_t *plan, bh_pm_kernel_image_result_t *out) {
    (void)ctx;
    if (space->space_id != proc->pid) return BHARAT_IPC_STATUS_ERR_INVALID;
    bh_process_image_result_t result = {0};
    int status = invoke(proc->cap, BH_PROCESS_OP_QUERY, NULL, &result);
    if (status == 0 && result.entry_point == plan->entry_point && result.process_id == proc->pid) {
        out->entry_point = result.entry_point;
        out->main_thread_id = result.thread_id;
    } else return BHARAT_IPC_STATUS_ERR_INTERNAL;
    return status;
}

static bharat_status_t native_start(void *ctx, bh_pm_kernel_process_t *proc) {
    (void)ctx;
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    if (startup && startup->bootstrap.namesvc_endpoint != 0) {
        int status = invoke(proc->cap, BH_PROCESS_OP_BIND_NAMESVC,
            (const void *)(uintptr_t)startup->bootstrap.namesvc_endpoint, NULL);
        if (status != BHARAT_IPC_STATUS_OK) return status;
    }
    /* process_manager_loop() then looks which program has ended */
    if (startup) {
        int status = invoke(proc->cap, BH_PROCESS_OP_NOTIFY_EXIT,
            (const void *)(uintptr_t)startup->bootstrap.service_receive_endpoint, NULL);
        if (status != BHARAT_IPC_STATUS_OK) return status;
    }
    return invoke(proc->cap, BH_PROCESS_OP_START,
                  (const void *)(uintptr_t)proc->event_send_cap,
                  (void *)(uintptr_t)proc->service_id);
}
static bharat_status_t native_terminate(void *ctx, bh_pm_kernel_process_t *proc) {
    (void)ctx; return invoke(proc->cap, BH_PROCESS_OP_TERMINATE, NULL, NULL);
}
static bharat_status_t native_query_exit(void *ctx, bh_pm_kernel_process_t *proc,
                                         int32_t *out_code, uint32_t *out_reason) {
    (void)ctx;
    bh_process_exit_t ended = {0};
    const bharat_status_t status = invoke(proc->cap, BH_PROCESS_OP_QUERY_EXIT, NULL, &ended);
    if (status != BHARAT_IPC_STATUS_OK) return status;
    if (ended.reason == BH_PROCESS_RUNS) return BHARAT_IPC_STATUS_ERR_BUSY;
    *out_code = ended.status;
    *out_reason = ended.reason;
    return BHARAT_IPC_STATUS_OK;
}
static bharat_status_t native_reap(void *ctx, bh_pm_kernel_process_t *proc) {
    (void)ctx; return invoke(proc->cap, BH_PROCESS_OP_REAP, NULL, NULL);
}

static bharat_status_t native_acquire_boot_module(void *ctx, const char *module_name,
                                                 const uint8_t **out_bytes, size_t *out_size) {
    (void)ctx;
    if (!module_name || !out_bytes || !out_size) return BHARAT_IPC_STATUS_ERR_INVALID;
    bh_bootstrap_module_request_t req = {.version = BH_BOOTSTRAP_SERVICE_ABI};
    size_t i = 0;
    for (; i < sizeof(req.module_name) - 1 && module_name[i]; ++i) {
        req.module_name[i] = module_name[i];
    }
    req.module_name[i] = '\0';
    bh_bootstrap_module_result_t res = {0};
    int status = invoke(bharat_runtime_get_bootstrap_cap(), BH_BOOTSTRAP_OP_GET_MODULE, &req, &res);
    if (status != 0 || res.image_address == 0 || res.image_size == 0) {
        return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    }
    *out_bytes = (const uint8_t *)(uintptr_t)res.image_address;
    *out_size = (size_t)res.image_size;
    return BHARAT_IPC_STATUS_OK;
}

bharat_status_t bh_pm_install_native_kernel_ops(void) {
    if (bharat_bootstrap_probe() != 0) return BHARAT_IPC_STATUS_ERR_PERM;
    const bh_pm_kernel_ops_t ops = {.create_process = native_create, .create_vm_space = native_space,
        .realize_image = native_image, .start_process = native_start,
        .request_terminate = native_terminate, .query_exit = native_query_exit,
        .reap_process = native_reap,
        .acquire_boot_module = native_acquire_boot_module};
    return bh_pm_set_kernel_ops(&ops);
}
