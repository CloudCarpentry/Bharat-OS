#include "process_manager.h"
#include "system_info.h"
#include <stddef.h>
#include <bharat/cap/cap_validate.h>
#include <bharat/cap/cap_authz.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/ipc/status.h>

// Handle library includes
#include <handle_table.h>

// Custom basic mem/string implementations to ensure freestanding compilation
static void *local_memset(void *s, int c, size_t n) {
    unsigned char *p = (unsigned char *)s;
    while (n--) {
        *p++ = (unsigned char)c;
    }
    return s;
}

static char *local_strncpy(char *dest, const char *src, size_t n) {
    size_t i;
    for (i = 0; i < n && src[i] != '\0'; i++) {
        dest[i] = src[i];
    }
    for (; i < n; i++) {
        dest[i] = '\0';
    }
    return dest;
}

static process_entry_t process_table[MAX_PROCESSES];
static uint32_t next_pid = 1;

// v1 Handle table and arrays
static bh_user_handle_table_t g_pm_handle_table;
static bh_user_handle_slot_t g_pm_handle_slots[MAX_PROCESSES];
static bh_pm_process_v1_t g_pm_processes[MAX_PROCESSES];

static bh_pm_executable_image_t g_executables[MAX_EXECUTABLES];
static int g_fail_stage = 0;

// Fail-closed defaults. Production builds must replace these authority operations.
static bharat_status_t default_create_process(void *ctx, const bh_pm_kernel_create_req_t *req, bh_pm_kernel_process_t *out_proc) {
    (void)ctx; (void)req; (void)out_proc;
    return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
}

static bharat_status_t default_create_vm_space(void *ctx, bh_pm_kernel_process_t *proc, uint32_t memory_profile, bh_vm_kernel_space_t *out_space) {
    (void)ctx; (void)proc; (void)memory_profile;
    (void)out_space;
    return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
}

static bharat_status_t default_realize_image(void *ctx, bh_pm_kernel_process_t *proc, bh_vm_kernel_space_t *space, const bh_user_image_plan_v1_t *plan, bh_pm_kernel_image_result_t *out_res) {
    (void)ctx; (void)proc; (void)space; (void)plan;
    (void)out_res;
    return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
}

static bharat_status_t default_start_process(void *ctx, bh_pm_kernel_process_t *proc) {
    (void)ctx; (void)proc;
    return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
}

static bharat_status_t default_request_terminate(void *ctx, bh_pm_kernel_process_t *proc) {
    (void)ctx; (void)proc;
    return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
}

static bharat_status_t default_reap_process(void *ctx, bh_pm_kernel_process_t *proc) {
    (void)ctx; (void)proc;
    return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
}

static const bh_pm_kernel_ops_t g_default_kernel_ops = {
    .ctx = NULL,
    .create_process = default_create_process,
    .create_vm_space = default_create_vm_space,
    .realize_image = default_realize_image,
    .start_process = default_start_process,
    .request_terminate = default_request_terminate,
    .reap_process = default_reap_process
};

/* Service-local adapter selection; configured during single-threaded startup. */
static bh_pm_kernel_ops_t g_kernel_ops;
static bool g_kernel_ops_installed;

bharat_status_t bh_pm_set_kernel_ops(const bh_pm_kernel_ops_t *ops) {
    if (!ops) {
        g_kernel_ops = g_default_kernel_ops;
        g_kernel_ops_installed = false;
        return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
    }
    if (!ops->create_process || !ops->create_vm_space || !ops->realize_image ||
        !ops->start_process || !ops->request_terminate || !ops->reap_process) {
        g_kernel_ops = g_default_kernel_ops;
        g_kernel_ops_installed = false;
        return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
    }
    g_kernel_ops = *ops;
    g_kernel_ops_installed = true;
    return BHARAT_IPC_STATUS_OK;
}

bool bh_pm_kernel_ops_installed(void) {
    return g_kernel_ops_installed;
}

void bh_pm_set_failure_injection(int fail_stage) {
    g_fail_stage = fail_stage;
}

bharat_status_t bh_pm_register_executable(uint64_t handle, const uint8_t *bytes, size_t size) {
    if (handle == 0 || !bytes || size == 0) {
        return BHARAT_STATUS_ERR_INVALID_ARG;
    }

    for (int i = 0; i < MAX_EXECUTABLES; i++) {
        if (g_executables[i].in_use && g_executables[i].handle == handle) {
            return BHARAT_STATUS_ERR_ALREADY_EXISTS;
        }
    }

    for (int i = 0; i < MAX_EXECUTABLES; i++) {
        if (!g_executables[i].in_use) {
            g_executables[i].in_use = true;
            g_executables[i].handle = handle;
            g_executables[i].bytes = bytes;
            g_executables[i].size = size;
            return BHARAT_STATUS_OK;
        }
    }
    return BHARAT_STATUS_ERR_NO_MEMORY;
}

int bh_pm_get_active_count(void) {
    return (int)g_pm_handle_table.count;
}

static const bharat_service_authz_desc_t process_manager_authz_descs[] = {
    {
        .opcode = PM_OP_CREATE,
        .object_type = BHARAT_CAP_OBJ_PROCESS,
        .required_rights = BHARAT_CAP_RIGHT_WRITE,
    },
    {
        .opcode = PM_OP_QUERY,
        .object_type = BHARAT_CAP_OBJ_PROCESS,
        .required_rights = BHARAT_CAP_RIGHT_READ,
    },
    {
        .opcode = PM_OP_START,
        .object_type = BHARAT_CAP_OBJ_PROCESS,
        .required_rights = BHARAT_CAP_RIGHT_EXECUTE,
    },
    {
        .opcode = PM_OP_STOP,
        .object_type = BHARAT_CAP_OBJ_PROCESS,
        .required_rights = BHARAT_CAP_RIGHT_EXECUTE,
    }
};

bharat_status_t process_manager_authorize(
    uint32_t opcode,
    const void *req,
    bharat_cap_handle_t caller_cap)
{
    if (!req || caller_cap == BHARAT_CAP_INVALID_HANDLE) {
        return BHARAT_IPC_STATUS_ERR_PERM;
    }

    uint64_t target_object_id = 0;

    switch (opcode) {
        case PM_OP_CREATE: {
            target_object_id = 0;
            break;
        }
        case PM_OP_QUERY: {
            const pm_req_query_t *typed_req = (const pm_req_query_t *)req;
            target_object_id = typed_req->process_id;
            break;
        }
        case PM_OP_START:
        case PM_OP_STOP: {
            const pm_req_start_t *typed_req = (const pm_req_start_t *)req;
            target_object_id = typed_req->process_id;
            break;
        }
        default:
            return BHARAT_IPC_STATUS_ERR_OPCODE;
    }

    return bharat_service_dispatch_authorize(
        PROCESS_MANAGER_SERVICE_ID,
        opcode,
        process_manager_authz_descs,
        sizeof(process_manager_authz_descs) / sizeof(process_manager_authz_descs[0]),
        caller_cap,
        target_object_id
    );
}

void process_manager_init(void) {
    local_memset(process_table, 0, sizeof(process_table));
    local_memset(g_pm_processes, 0, sizeof(g_pm_processes));
    local_memset(g_executables, 0, sizeof(g_executables));

    bh_user_handle_table_init(&g_pm_handle_table, g_pm_handle_slots, MAX_PROCESSES);
    g_kernel_ops = g_default_kernel_ops;
    g_kernel_ops_installed = false;
    g_fail_stage = 0;
}

bharat_status_t process_manager_handle_create(const pm_req_create_t *req, pm_resp_create_t *resp) {
    if (!req || !resp) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (!process_table[i].in_use) {
            process_table[i].in_use = true;
            process_table[i].process_id = next_pid++;
            process_table[i].executable_id = req->executable_id;
            process_table[i].priority = req->priority;
            process_table[i].state = PM_STATE_CREATED;

            resp->process_id = process_table[i].process_id;
            resp->status = BHARAT_IPC_STATUS_OK;
            return BHARAT_IPC_STATUS_OK;
        }
    }
    resp->status = BHARAT_IPC_STATUS_ERR_INTERNAL;
    return BHARAT_IPC_STATUS_ERR_INTERNAL;
}

bharat_status_t process_manager_handle_start(const pm_req_start_t *req, pm_resp_start_t *resp) {
    if (!req || !resp) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].in_use && process_table[i].process_id == req->process_id) {
            if (process_table[i].state == PM_STATE_CREATED || process_table[i].state == PM_STATE_STOPPING) {
                process_table[i].state = PM_STATE_RUNNING;
                resp->status = BHARAT_IPC_STATUS_OK;
                return BHARAT_IPC_STATUS_OK;
            } else {
                resp->status = BHARAT_IPC_STATUS_ERR_PERM;
                return BHARAT_IPC_STATUS_ERR_PERM;
            }
        }
    }
    resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
}

bharat_status_t process_manager_handle_stop(const pm_req_stop_t *req, pm_resp_stop_t *resp) {
    if (!req || !resp) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].in_use && process_table[i].process_id == req->process_id) {
            if (process_table[i].state == PM_STATE_RUNNING) {
                process_table[i].state = PM_STATE_STOPPING;
                resp->status = BHARAT_IPC_STATUS_OK;
                return BHARAT_IPC_STATUS_OK;
            } else {
                resp->status = BHARAT_IPC_STATUS_ERR_PERM;
                return BHARAT_IPC_STATUS_ERR_PERM;
            }
        }
    }
    resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
}

bharat_status_t process_manager_handle_query(const pm_req_query_t *req, pm_resp_query_t *resp) {
    if (!req || !resp) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].in_use && process_table[i].process_id == req->process_id) {
            resp->process_id = process_table[i].process_id;
            resp->state = process_table[i].state;
            resp->status = BHARAT_IPC_STATUS_OK;
            return BHARAT_IPC_STATUS_OK;
        }
    }
    resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
}

// -----------------------------------------------------------------------------
// v1 APIs Implementation
// -----------------------------------------------------------------------------

static bool valid_v1_request(uint32_t abi_version, uint32_t struct_size,
                             size_t expected_size) {
    return abi_version == BH_PM_INTERFACE_VERSION_V1 &&
            struct_size == expected_size;
}

bharat_status_t bh_pm_handle_register_executable_v1(
    const bh_pm_register_executable_request_v1_t *req,
    bh_pm_register_executable_response_v1_t *resp) {
    if (!req || !resp) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    local_memset(resp, 0, sizeof(*resp));
    resp->abi_version = BH_PM_INTERFACE_VERSION_V1;
    resp->struct_size = sizeof(*resp);
    resp->executable_handle = req->executable_handle;

    if (!valid_v1_request(req->abi_version, req->struct_size, sizeof(*req)) ||
        req->executable_handle == 0 ||
        req->module_name[0] == '\0' ||
        req->module_name[sizeof(req->module_name) - 1] != '\0') {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    // Check if already registered
    for (int i = 0; i < MAX_EXECUTABLES; i++) {
        if (g_executables[i].in_use && g_executables[i].handle == req->executable_handle) {
            resp->status = BHARAT_IPC_STATUS_OK;
            resp->image_size = g_executables[i].size;
            return BHARAT_IPC_STATUS_OK;
        }
    }

    if (!g_kernel_ops.acquire_boot_module) {
        resp->status = BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
        return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
    }

    const uint8_t *bytes = NULL;
    size_t size = 0;
    bharat_status_t status = g_kernel_ops.acquire_boot_module(g_kernel_ops.ctx, req->module_name, &bytes, &size);
    if (status != BHARAT_IPC_STATUS_OK || !bytes || size == 0) {
        resp->status = (status != BHARAT_IPC_STATUS_OK) ? status : BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return resp->status;
    }

    status = bh_pm_register_executable(req->executable_handle, bytes, size);
    if (status != BHARAT_STATUS_OK) {
        resp->status = (status == BHARAT_STATUS_ERR_ALREADY_EXISTS) ? BHARAT_IPC_STATUS_OK : BHARAT_STATUS_ERR_NO_MEMORY;
        return resp->status;
    }

    resp->status = BHARAT_IPC_STATUS_OK;
    resp->image_size = size;
    return BHARAT_IPC_STATUS_OK;
}

uint32_t bh_pm_choose_home_cpu(uint32_t affinity_mask, uint32_t fitting_mask, uint32_t last) {
    const uint32_t allowed = fitting_mask & (affinity_mask != 0U ? affinity_mask : UINT32_MAX);
    for (uint32_t i = 1; i <= 32U; ++i) {
        const uint32_t cpu = (last + i) % 32U;
        if ((allowed & (1U << cpu)) != 0U) return cpu;
    }
    return UINT32_MAX;
}

bharat_status_t bh_pm_handle_spawn_with_cap_v1(const bh_pm_spawn_request_v1_t *req, bh_pm_spawn_response_v1_t *resp, uint32_t capability_transfer) {
    if (!req || !resp) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    local_memset(resp, 0, sizeof(bh_pm_spawn_response_v1_t));
    resp->abi_version = BH_PM_INTERFACE_VERSION_V1;
    resp->struct_size = sizeof(bh_pm_spawn_response_v1_t);

    if (!valid_v1_request(req->abi_version, req->struct_size, sizeof(*req)) ||
        req->executable_handle == 0 ||
        (capability_transfer == 0 && req->reserved != 0)) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    // Any client may ask, so none of them gets a system priority for its program
    if (req->priority >= BH_PROCESS_PRIORITY_SYSTEM) {
        resp->status = BHARAT_IPC_STATUS_ERR_PERM;
        return BHARAT_IPC_STATUS_ERR_PERM;
    }

    // Phase 0: Locate ELF executable image
    const uint8_t *img_bytes = NULL;
    size_t img_size = 0;
    for (int i = 0; i < MAX_EXECUTABLES; i++) {
        if (g_executables[i].in_use && g_executables[i].handle == req->executable_handle) {
            img_bytes = g_executables[i].bytes;
            img_size = g_executables[i].size;
            break;
        }
    }

    if (!img_bytes) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    }

    // Phase 1: Reserve slot in handle table
    bh_pm_process_v1_t *proc = NULL;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (g_pm_processes[i].state == BH_PM_STATE_FREE_V1) {
            proc = &g_pm_processes[i];
            break;
        }
    }

    if (!proc) {
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return BHARAT_IPC_STATUS_ERR_LENGTH;
    }

    bh_handle_t proc_handle = 0;
    int h_status = bh_user_handle_alloc(&g_pm_handle_table, proc, BHARAT_CAP_OBJ_PROCESS, BHARAT_CAP_RIGHT_WRITE | BHARAT_CAP_RIGHT_READ | BHARAT_CAP_RIGHT_EXECUTE, &proc_handle);
    if (h_status != BH_HANDLE_TABLE_SUCCESS) {
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return BHARAT_IPC_STATUS_ERR_LENGTH;
    }

    proc->process_handle = proc_handle;
    proc->state = BH_PM_STATE_RESERVED_V1;
    local_strncpy(proc->name, req->process_name, sizeof(proc->name) - 1);
    proc->name[sizeof(proc->name) - 1] = '\0';
    proc->executable_handle = req->executable_handle;
    proc->priority = req->priority;
    proc->affinity_mask = req->affinity_mask;
    proc->memory_profile = req->memory_profile;
    proc->event_send_cap = capability_transfer;
    proc->service_id = req->reserved;

    if (g_fail_stage == 1) {
        // Rollback Phase 1
        bh_user_handle_revoke(&g_pm_handle_table, proc_handle);
        local_memset(proc, 0, sizeof(bh_pm_process_v1_t));
        resp->status = BHARAT_IPC_STATUS_ERR_INTERNAL;
        return BHARAT_IPC_STATUS_ERR_INTERNAL;
    }

    // Phase 2: Generate ELF load plan
    bh_user_image_plan_v1_t load_plan;
#if defined(BHARAT_ARCH_32BIT) || defined(__arm__) || (defined(__riscv) && __riscv_xlen == 32)
    uint64_t user_base = 0x1000;
    uint64_t user_limit = 0xFFFFF000ULL;
#else
    uint64_t user_base = 0x1000;
    uint64_t user_limit = 0x00007FFFFFFFF000ULL;
#endif

#if (defined(BHARAT_ARCH_ARM) && defined(BHARAT_ARCH_32BIT)) || defined(__arm__)
    bh_elf_machine_t expected_machine = BH_ELF_MACHINE_ARM32;
#elif (defined(BHARAT_ARCH_ARM) && defined(BHARAT_ARCH_64BIT)) || defined(__aarch64__)
    bh_elf_machine_t expected_machine = BH_ELF_MACHINE_AARCH64;
#elif (defined(BHARAT_ARCH_RISCV) && defined(BHARAT_ARCH_32BIT)) || (defined(__riscv) && __riscv_xlen == 32)
    bh_elf_machine_t expected_machine = BH_ELF_MACHINE_RISCV32;
#elif (defined(BHARAT_ARCH_RISCV) && defined(BHARAT_ARCH_64BIT)) || (defined(__riscv) && __riscv_xlen == 64)
    bh_elf_machine_t expected_machine = BH_ELF_MACHINE_RISCV64;
#else
    bh_elf_machine_t expected_machine = BH_ELF_MACHINE_X86_64;
#endif

    int plan_res = bh_elf_generate_load_plan_for_machine(img_bytes, img_size, user_base, user_limit, expected_machine, &load_plan);
    if (plan_res != BH_ELF_PLAN_SUCCESS) {
        // Rollback Phase 1
        bh_user_handle_revoke(&g_pm_handle_table, proc_handle);
        local_memset(proc, 0, sizeof(bh_pm_process_v1_t));
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    proc->state = BH_PM_STATE_PROCESS_CREATED_V1;

    if (g_fail_stage == 2) {
        // Rollback
        bh_user_handle_revoke(&g_pm_handle_table, proc_handle);
        local_memset(proc, 0, sizeof(bh_pm_process_v1_t));
        resp->status = BHARAT_IPC_STATUS_ERR_INTERNAL;
        return BHARAT_IPC_STATUS_ERR_INTERNAL;
    }

    // Phase 3: Create Process in Kernel
    bh_pm_kernel_create_req_t k_req = {0};
    local_strncpy(k_req.name, proc->name, 32);
    k_req.priority = proc->priority;
    k_req.image_bytes = img_bytes;
    k_req.image_size = img_size;
    k_req.event_send_cap = proc->event_send_cap;
    k_req.service_id = proc->service_id;
    k_req.affinity_mask = proc->affinity_mask;

    bh_pm_kernel_process_t k_proc = {0};
    int k_res = g_kernel_ops.create_process(g_kernel_ops.ctx, &k_req, &k_proc);
    if (k_res != BHARAT_IPC_STATUS_OK || k_proc.pid == 0) {
        // Rollback
        bh_user_handle_revoke(&g_pm_handle_table, proc_handle);
        local_memset(proc, 0, sizeof(bh_pm_process_v1_t));
        resp->status = k_res != BHARAT_IPC_STATUS_OK ? k_res : BHARAT_IPC_STATUS_ERR_INTERNAL;
        return resp->status;
    }
    k_proc.event_send_cap = proc->event_send_cap;
    k_proc.service_id = proc->service_id;

    proc->kernel_process_id = k_proc.pid;
    proc->incarnation_id = k_proc.pid; /* what the kernel says about its messages (ADR-056) */
    proc->kernel_process_cap = k_proc.cap;
    proc->state = BH_PM_STATE_SPACE_CREATED_V1;

    if (g_fail_stage == 3) {
        // Rollback (including call to kernel to stop/destroy)
        g_kernel_ops.reap_process(g_kernel_ops.ctx, &k_proc);
        bh_user_handle_revoke(&g_pm_handle_table, proc_handle);
        local_memset(proc, 0, sizeof(bh_pm_process_v1_t));
        resp->status = BHARAT_IPC_STATUS_ERR_INTERNAL;
        return BHARAT_IPC_STATUS_ERR_INTERNAL;
    }

    // Phase 4: Create VM Space
    bh_vm_kernel_space_t k_space = {0};
    k_res = g_kernel_ops.create_vm_space(g_kernel_ops.ctx, &k_proc, proc->memory_profile, &k_space);
    if (k_res != BHARAT_IPC_STATUS_OK || k_space.space_id == 0) {
        // Rollback
        g_kernel_ops.reap_process(g_kernel_ops.ctx, &k_proc);
        bh_user_handle_revoke(&g_pm_handle_table, proc_handle);
        local_memset(proc, 0, sizeof(bh_pm_process_v1_t));
        resp->status = k_res != BHARAT_IPC_STATUS_OK ? k_res : BHARAT_IPC_STATUS_ERR_INTERNAL;
        return resp->status;
    }

    proc->vm_space_handle = k_space.space_id;
    proc->state = BH_PM_STATE_IMAGE_REALIZED_V1;

    if (g_fail_stage == 4) {
        // Rollback
        g_kernel_ops.reap_process(g_kernel_ops.ctx, &k_proc);
        bh_user_handle_revoke(&g_pm_handle_table, proc_handle);
        local_memset(proc, 0, sizeof(bh_pm_process_v1_t));
        resp->status = BHARAT_IPC_STATUS_ERR_INTERNAL;
        return BHARAT_IPC_STATUS_ERR_INTERNAL;
    }

    // Phase 5: Realize image PT_LOAD segments & stack
    bh_pm_kernel_image_result_t k_img_res = {0};
    k_res = g_kernel_ops.realize_image(g_kernel_ops.ctx, &k_proc, &k_space, &load_plan, &k_img_res);
    if (k_res != BHARAT_IPC_STATUS_OK || k_img_res.main_thread_id == 0 ||
        k_img_res.entry_point != load_plan.entry_point) {
        // Rollback
        g_kernel_ops.reap_process(g_kernel_ops.ctx, &k_proc);
        bh_user_handle_revoke(&g_pm_handle_table, proc_handle);
        local_memset(proc, 0, sizeof(bh_pm_process_v1_t));
        resp->status = k_res != BHARAT_IPC_STATUS_OK ? k_res : BHARAT_IPC_STATUS_ERR_INTERNAL;
        return resp->status;
    }

    proc->main_thread_id = k_img_res.main_thread_id;
    proc->state = BH_PM_STATE_THREAD_CREATED_V1;

    if (g_fail_stage == 5) {
        // Rollback
        g_kernel_ops.reap_process(g_kernel_ops.ctx, &k_proc);
        bh_user_handle_revoke(&g_pm_handle_table, proc_handle);
        local_memset(proc, 0, sizeof(bh_pm_process_v1_t));
        resp->status = BHARAT_IPC_STATUS_ERR_INTERNAL;
        return BHARAT_IPC_STATUS_ERR_INTERNAL;
    }

    // Phase 6: Resume/start initial user thread
    k_res = g_kernel_ops.start_process(g_kernel_ops.ctx, &k_proc);
    if (k_res != 0) {
        // Rollback
        g_kernel_ops.reap_process(g_kernel_ops.ctx, &k_proc);
        bh_user_handle_revoke(&g_pm_handle_table, proc_handle);
        local_memset(proc, 0, sizeof(bh_pm_process_v1_t));
        resp->status = k_res;
        return k_res;
    }

    proc->state = BH_PM_STATE_RUNNING_V1;

    // Set response values
    resp->status = BHARAT_IPC_STATUS_OK;
    resp->initial_state = proc->state;
    resp->process_handle = proc_handle;
    resp->vm_space_handle = proc->vm_space_handle;
    resp->kernel_process_id = proc->kernel_process_id;
    resp->main_thread_id = proc->main_thread_id;
    resp->incarnation_id = proc->incarnation_id;

    return BHARAT_IPC_STATUS_OK;
}

bharat_status_t bh_pm_handle_spawn_v1(const bh_pm_spawn_request_v1_t *req, bh_pm_spawn_response_v1_t *resp) {
    return bh_pm_handle_spawn_with_cap_v1(req, resp, 0);
}

bharat_status_t bh_pm_handle_query_v1(const bh_pm_query_request_v1_t *req, bh_pm_query_response_v1_t *resp) {
    if (!req || !resp) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    local_memset(resp, 0, sizeof(bh_pm_query_response_v1_t));
    resp->abi_version = BH_PM_INTERFACE_VERSION_V1;
    resp->struct_size = sizeof(bh_pm_query_response_v1_t);

    if (!valid_v1_request(req->abi_version, req->struct_size, sizeof(*req))) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return resp->status;
    }

    bh_pm_process_v1_t *proc = NULL;
    int h_res = bh_user_handle_lookup(&g_pm_handle_table, req->process_handle, BHARAT_CAP_OBJ_PROCESS, (void **)&proc, NULL);
    if (h_res != BH_HANDLE_TABLE_SUCCESS || !proc) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    }

    resp->status = BHARAT_IPC_STATUS_OK;
    resp->state = proc->state;
    resp->kernel_process_id = proc->kernel_process_id;
    resp->main_thread_id = proc->main_thread_id;
    resp->exit_code = proc->exit_code;
    resp->exit_reason = proc->exit_reason;

    return BHARAT_IPC_STATUS_OK;
}

bharat_status_t bh_pm_handle_terminate_v1(const bh_pm_terminate_request_v1_t *req, bh_pm_terminate_response_v1_t *resp) {
    if (!req || !resp) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    local_memset(resp, 0, sizeof(bh_pm_terminate_response_v1_t));
    resp->abi_version = BH_PM_INTERFACE_VERSION_V1;
    resp->struct_size = sizeof(bh_pm_terminate_response_v1_t);

    if (!valid_v1_request(req->abi_version, req->struct_size, sizeof(*req))) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return resp->status;
    }

    bh_pm_process_v1_t *proc = NULL;
    int h_res = bh_user_handle_lookup(&g_pm_handle_table, req->process_handle, BHARAT_CAP_OBJ_PROCESS, (void **)&proc, NULL);
    if (h_res != BH_HANDLE_TABLE_SUCCESS || !proc) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    }

    // Retried termination requests must not repeat the authority operation.
    if (proc->state == BH_PM_STATE_TERMINATE_REQUESTED_V1 ||
        proc->state == BH_PM_STATE_EXITED_V1) {
        resp->status = BHARAT_IPC_STATUS_OK;
        return BHARAT_IPC_STATUS_OK;
    }
    if (proc->state != BH_PM_STATE_RUNNING_V1) {
        resp->status = BHARAT_IPC_STATUS_ERR_PERM;
        return resp->status;
    }

    bh_pm_kernel_process_t k_proc = { .pid = proc->kernel_process_id, .cap = proc->kernel_process_cap };
    int32_t status = g_kernel_ops.request_terminate(g_kernel_ops.ctx, &k_proc);
    if (status != BHARAT_IPC_STATUS_OK) {
        resp->status = status;
        return status;
    }
    proc->state = BH_PM_STATE_TERMINATE_REQUESTED_V1;

    resp->status = BHARAT_IPC_STATUS_OK;
    return BHARAT_IPC_STATUS_OK;
}

bharat_status_t bh_pm_handle_wait_v1(const bh_pm_wait_request_v1_t *req, bh_pm_wait_response_v1_t *resp) {
    if (!req || !resp) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    local_memset(resp, 0, sizeof(bh_pm_wait_response_v1_t));
    resp->abi_version = BH_PM_INTERFACE_VERSION_V1;
    resp->struct_size = sizeof(bh_pm_wait_response_v1_t);

    if (!valid_v1_request(req->abi_version, req->struct_size, sizeof(*req)) ||
        (req->wait_flags & ~(BH_PM_WAIT_NONBLOCK | BH_PM_WAIT_UNTIL_DEADLINE)) != 0 ||
        ((req->wait_flags & BH_PM_WAIT_NONBLOCK) != 0 &&
         (req->wait_flags & BH_PM_WAIT_UNTIL_DEADLINE) != 0)) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return resp->status;
    }

    bh_pm_process_v1_t *proc = NULL;
    int h_res = bh_user_handle_lookup(&g_pm_handle_table, req->process_handle, BHARAT_CAP_OBJ_PROCESS, (void **)&proc, NULL);
    if (h_res != BH_HANDLE_TABLE_SUCCESS || !proc) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    }

    if (proc->state == BH_PM_STATE_EXITED_V1) {
        resp->status = BHARAT_IPC_STATUS_OK;
        resp->exit_code = proc->exit_code;
        resp->exit_reason = proc->exit_reason;
        return BHARAT_IPC_STATUS_OK;
    }

    if (req->wait_flags & BH_PM_WAIT_NONBLOCK) {
        resp->status = BHARAT_IPC_STATUS_ERR_BUSY;
        return BHARAT_IPC_STATUS_ERR_BUSY;
    }

    /* A real blocking wait requires timer and reply-continuation primitives. */
    resp->status = BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
    return resp->status;
}

bharat_status_t bh_pm_handle_reap_v1(const bh_pm_reap_request_v1_t *req, bh_pm_reap_response_v1_t *resp) {
    if (!req || !resp) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    local_memset(resp, 0, sizeof(bh_pm_reap_response_v1_t));
    resp->abi_version = BH_PM_INTERFACE_VERSION_V1;
    resp->struct_size = sizeof(bh_pm_reap_response_v1_t);

    if (!valid_v1_request(req->abi_version, req->struct_size, sizeof(*req))) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return resp->status;
    }

    bh_pm_process_v1_t *proc = NULL;
    int h_res = bh_user_handle_lookup(&g_pm_handle_table, req->process_handle, BHARAT_CAP_OBJ_PROCESS, (void **)&proc, NULL);
    if (h_res != BH_HANDLE_TABLE_SUCCESS || !proc) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    }

    // Must be in zombie EXITED or FAILED state to reap
    if (proc->state != BH_PM_STATE_EXITED_V1 && proc->state != BH_PM_STATE_FAILED_V1) {
        resp->status = BHARAT_IPC_STATUS_ERR_PERM;
        return BHARAT_IPC_STATUS_ERR_PERM;
    }

    bh_pm_kernel_process_t k_proc = { .pid = proc->kernel_process_id, .cap = proc->kernel_process_cap };
    int32_t status = proc->kernel_reaped ? BHARAT_IPC_STATUS_OK
                                         : g_kernel_ops.reap_process(g_kernel_ops.ctx, &k_proc);
    if (status != BHARAT_IPC_STATUS_OK) {
        resp->status = status;
        return status;
    }

    proc->state = BH_PM_STATE_REAPED_V1;

    // Revoke the handle in user-space handle table
    bh_user_handle_revoke(&g_pm_handle_table, req->process_handle);

    // Completely zero and clean the slot so baseline process counts decrease
    local_memset(proc, 0, sizeof(bh_pm_process_v1_t));

    resp->status = BHARAT_IPC_STATUS_OK;
    return BHARAT_IPC_STATUS_OK;
}

bool bh_pm_collect_ended(void) {
    bool unfinished = false;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        bh_pm_process_v1_t *proc = &g_pm_processes[i];
        if (proc->kernel_reaped || (proc->state != BH_PM_STATE_RUNNING_V1 &&
                                    proc->state != BH_PM_STATE_TERMINATE_REQUESTED_V1 &&
                                    proc->state != BH_PM_STATE_EXITED_V1)) {
            continue;
        }
        bh_pm_kernel_process_t k_proc = { .pid = proc->kernel_process_id, .cap = proc->kernel_process_cap };
        int32_t exit_code = proc->exit_code;
        uint32_t exit_reason = proc->exit_reason;
        /* The kernel forgets how it ended once it is reaped */
        if (g_kernel_ops.query_exit &&
            g_kernel_ops.query_exit(g_kernel_ops.ctx, &k_proc, &exit_code, &exit_reason) !=
                BHARAT_IPC_STATUS_OK) {
            continue;
        }
        /* The kernel refuses it as long as the program runs */
        if (g_kernel_ops.reap_process(g_kernel_ops.ctx, &k_proc) != BHARAT_IPC_STATUS_OK) {
            unfinished = unfinished || g_kernel_ops.query_exit != NULL;
            continue;
        }
        /* The program had its right to report from this one */
        if (proc->event_send_cap != 0U) (void)bharat_ipc_endpoint_close(proc->event_send_cap);
        proc->event_send_cap = 0U;
        proc->kernel_reaped = true;
        proc->exit_code = exit_code;
        proc->exit_reason = exit_reason;
        proc->state = BH_PM_STATE_EXITED_V1;
    }
    return unfinished;
}

bool bh_pm_running_program(uint32_t place, const char **out_name, uint32_t *out_process_cap) {
    if (place >= MAX_PROCESSES || g_pm_processes[place].kernel_reaped ||
        (g_pm_processes[place].state != BH_PM_STATE_RUNNING_V1 &&
         g_pm_processes[place].state != BH_PM_STATE_TERMINATE_REQUESTED_V1)) {
        return false;
    }
    *out_name = g_pm_processes[place].name;
    *out_process_cap = g_pm_processes[place].kernel_process_cap;
    return true;
}

void bh_pm_notify_exit_v1(uint64_t kernel_process_id, int32_t exit_code, uint32_t exit_reason) {
    if (kernel_process_id == 0) {
        return;
    }
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if ((g_pm_processes[i].state == BH_PM_STATE_RUNNING_V1 ||
             g_pm_processes[i].state == BH_PM_STATE_TERMINATE_REQUESTED_V1) &&
            g_pm_processes[i].kernel_process_id == kernel_process_id) {
            g_pm_processes[i].state = BH_PM_STATE_EXITED_V1;
            g_pm_processes[i].exit_code = exit_code;
            g_pm_processes[i].exit_reason = exit_reason;
            break;
        }
    }
}

// -----------------------------------------------------------------------------
// IPC Dispatch Loop for versioned UAPI
// -----------------------------------------------------------------------------

/* Who may ask: init starts this service and is the only one that gets a capability to its endpoint.
 * The kernel checks that for every message. In addition, a program belongs to the process that had
 * it started, and its handle is a number that others could guess. For them it does not exist. */
static void hide_foreign_process(uint32_t opcode, void *request, uint64_t sender) {
    if (opcode != BH_PM_OP_QUERY_V1 && opcode != BH_PM_OP_REQUEST_TERMINATE_V1 &&
        opcode != BH_PM_OP_WAIT_V1 && opcode != BH_PM_OP_REAP_V1) return;
    _Static_assert(offsetof(bh_pm_query_request_v1_t, process_handle) == 8U &&
                   offsetof(bh_pm_terminate_request_v1_t, process_handle) == 8U &&
                   offsetof(bh_pm_wait_request_v1_t, process_handle) == 8U &&
                   offsetof(bh_pm_reap_request_v1_t, process_handle) == 8U, "handle in requests");
    bh_pm_query_request_v1_t *named = request;
    bh_pm_process_v1_t *proc = NULL;
    if (bh_user_handle_lookup(&g_pm_handle_table, named->process_handle, BHARAT_CAP_OBJ_PROCESS,
                              (void **)&proc, NULL) != BH_HANDLE_TABLE_SUCCESS ||
        !proc || proc->owner != sender) {
        named->process_handle = 0U;
    }
}

static void set_owner(bh_pm_handle_t handle, uint64_t sender) {
    bh_pm_process_v1_t *proc = NULL;
    if (bh_user_handle_lookup(&g_pm_handle_table, handle, BHARAT_CAP_OBJ_PROCESS, (void **)&proc,
                              NULL) == BH_HANDLE_TABLE_SUCCESS && proc) proc->owner = sender;
}

/* The kernel notifies the endpoint when a program has ended, see native_start(). So the loop
 * waits without a limit, and an idle system stays asleep. */
#define RETRY_TICKS 100U /* until it asks again to end a program that it could not end */

void process_manager_loop(bharat_ipc_endpoint_t endpoint) {
    bool unfinished = false;
    if (BH_PM_SERVES_SYSTEM_INFO) bh_pm_table_lock();
    bharat_ipc_msg_header_t req_header;
    bharat_ipc_msg_header_t resp_header;
    bh_ipc_receive_envelope_v1_t env;
    uint8_t payload_buf[512] __attribute__((aligned(8)));
    uint8_t resp_payload_buf[512] __attribute__((aligned(8)));

    while (true) {
        local_memset(&req_header, 0, sizeof(req_header));
        local_memset(&resp_header, 0, sizeof(resp_header));
        local_memset(&env, 0, sizeof(env));
        local_memset(payload_buf, 0, sizeof(payload_buf));
        local_memset(resp_payload_buf, 0, sizeof(resp_payload_buf));
        /* Except while it waits, the loop owns the table */
        if (BH_PM_SERVES_SYSTEM_INFO) bh_pm_table_unlock();
        int32_t recv_status = bharat_ipc_recv_envelope_ex(endpoint, &req_header, payload_buf, sizeof(payload_buf),
                                                          unfinished ? RETRY_TICKS : UINT64_MAX, &env);
        if (BH_PM_SERVES_SYSTEM_INFO) bh_pm_table_lock();
        if (recv_status == BHARAT_IPC_STATUS_NOTIFIED) {
            unfinished = bh_pm_collect_ended();
            continue;
        }
        if (recv_status < 0 && unfinished) {
            unfinished = bh_pm_collect_ended();
        }
        if (recv_status < 0) {
            extern int bharat_sched_yield(void);
            bharat_sched_yield();
            continue;
        }
        const uint64_t sender = (env.valid_fields & BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT) != 0U
                                    ? env.sender_process_object_id : 0U;
        if (req_header.service_id != PROCESS_MANAGER_SERVICE_ID || sender == 0U) {
            if (env.authority_cap != 0U) (void)bharat_ipc_endpoint_close(env.authority_cap);
            if (env.reply_send_cap != 0U) (void)bharat_ipc_endpoint_close(env.reply_send_cap);
            continue;
        }

        resp_header.header_version = BHARAT_IPC_HEADER_VERSION_V1;
        resp_header.service_id = req_header.service_id;
        resp_header.interface_id = req_header.interface_id;
        resp_header.interface_version = req_header.interface_version;
        resp_header.opcode = req_header.opcode;
        resp_header.message_id = req_header.message_id;

        int32_t dispatch_status = BHARAT_IPC_STATUS_ERR_OPCODE;
        uint32_t resp_size = 0;
        bool retained_auth_cap = false;

        // Route between legacy v0 and modern v1 interface versions
        if (req_header.interface_version == BH_PM_INTERFACE_VERSION_V1) {
            hide_foreign_process(req_header.opcode, payload_buf, sender);
            switch (req_header.opcode) {
                case BH_PM_OP_SPAWN_V1: {
                    if (req_header.payload_size == sizeof(bh_pm_spawn_request_v1_t)) {
                        const bh_pm_spawn_request_v1_t *req = (const bh_pm_spawn_request_v1_t *)payload_buf;
                        bh_pm_spawn_response_v1_t *resp = (bh_pm_spawn_response_v1_t *)resp_payload_buf;
                        dispatch_status = bh_pm_handle_spawn_with_cap_v1(req, resp, env.authority_cap);
                        if (dispatch_status == BHARAT_IPC_STATUS_OK) {
                            set_owner(resp->process_handle, sender);
                            retained_auth_cap = env.authority_cap != 0U;
                        }
                        resp_size = sizeof(bh_pm_spawn_response_v1_t);
                    } else {
                        dispatch_status = BHARAT_IPC_STATUS_ERR_LENGTH;
                    }
                    break;
                }
                case BH_PM_OP_QUERY_V1: {
                    if (req_header.payload_size == sizeof(bh_pm_query_request_v1_t)) {
                        const bh_pm_query_request_v1_t *req = (const bh_pm_query_request_v1_t *)payload_buf;
                        bh_pm_query_response_v1_t *resp = (bh_pm_query_response_v1_t *)resp_payload_buf;
                        dispatch_status = bh_pm_handle_query_v1(req, resp);
                        resp_size = sizeof(bh_pm_query_response_v1_t);
                    } else {
                        dispatch_status = BHARAT_IPC_STATUS_ERR_LENGTH;
                    }
                    break;
                }
                case BH_PM_OP_REQUEST_TERMINATE_V1: {
                    if (req_header.payload_size == sizeof(bh_pm_terminate_request_v1_t)) {
                        const bh_pm_terminate_request_v1_t *req = (const bh_pm_terminate_request_v1_t *)payload_buf;
                        bh_pm_terminate_response_v1_t *resp = (bh_pm_terminate_response_v1_t *)resp_payload_buf;
                        dispatch_status = bh_pm_handle_terminate_v1(req, resp);
                        resp_size = sizeof(bh_pm_terminate_response_v1_t);
                    } else {
                        dispatch_status = BHARAT_IPC_STATUS_ERR_LENGTH;
                    }
                    break;
                }
                case BH_PM_OP_WAIT_V1: {
                    if (req_header.payload_size == sizeof(bh_pm_wait_request_v1_t)) {
                        const bh_pm_wait_request_v1_t *req = (const bh_pm_wait_request_v1_t *)payload_buf;
                        bh_pm_wait_response_v1_t *resp = (bh_pm_wait_response_v1_t *)resp_payload_buf;
                        dispatch_status = bh_pm_handle_wait_v1(req, resp);
                        resp_size = sizeof(bh_pm_wait_response_v1_t);
                    } else {
                        dispatch_status = BHARAT_IPC_STATUS_ERR_LENGTH;
                    }
                    break;
                }
                case BH_PM_OP_REAP_V1: {
                    if (req_header.payload_size == sizeof(bh_pm_reap_request_v1_t)) {
                        const bh_pm_reap_request_v1_t *req = (const bh_pm_reap_request_v1_t *)payload_buf;
                        bh_pm_reap_response_v1_t *resp = (bh_pm_reap_response_v1_t *)resp_payload_buf;
                        dispatch_status = bh_pm_handle_reap_v1(req, resp);
                        resp_size = sizeof(bh_pm_reap_response_v1_t);
                    } else {
                        dispatch_status = BHARAT_IPC_STATUS_ERR_LENGTH;
                    }
                    break;
                }
                case BH_PM_OP_REGISTER_EXECUTABLE_V1: {
                    if (req_header.payload_size == sizeof(bh_pm_register_executable_request_v1_t)) {
                        const bh_pm_register_executable_request_v1_t *req =
                            (const bh_pm_register_executable_request_v1_t *)payload_buf;
                        bh_pm_register_executable_response_v1_t *resp =
                            (bh_pm_register_executable_response_v1_t *)resp_payload_buf;
                        dispatch_status = bh_pm_handle_register_executable_v1(req, resp);
                        resp_size = sizeof(bh_pm_register_executable_response_v1_t);
                    } else {
                        dispatch_status = BHARAT_IPC_STATUS_ERR_LENGTH;
                    }
                    break;
                }
                default:
                    break;
            }
        } else {
            /* Legacy v0 interface. Its processes are only records here and no kernel object, so no
             * capability can name one: every request is refused. */
            switch (req_header.opcode) {
                case PM_OP_CREATE: {
                    if (req_header.payload_size >= sizeof(pm_req_create_t)) {
                        pm_req_create_t *req = (pm_req_create_t*)payload_buf;
                        pm_resp_create_t *resp = (pm_resp_create_t*)resp_payload_buf;
                        int32_t auth_status = process_manager_authorize(req_header.opcode, req, env.authority_cap);
                        if (auth_status != BHARAT_IPC_STATUS_OK) {
                            resp->status = auth_status;
                            dispatch_status = auth_status;
                            resp_size = sizeof(pm_resp_create_t);
                            break;
                        }
                        dispatch_status = process_manager_handle_create(req, resp);
                        resp_size = sizeof(pm_resp_create_t);
                    } else {
                        dispatch_status = BHARAT_IPC_STATUS_ERR_LENGTH;
                    }
                    break;
                }
                case PM_OP_START: {
                    if (req_header.payload_size >= sizeof(pm_req_start_t)) {
                        pm_req_start_t *req = (pm_req_start_t*)payload_buf;
                        pm_resp_start_t *resp = (pm_resp_start_t*)resp_payload_buf;
                        int32_t auth_status = process_manager_authorize(req_header.opcode, req, env.authority_cap);
                        if (auth_status != BHARAT_IPC_STATUS_OK) {
                            resp->status = auth_status;
                            dispatch_status = auth_status;
                            resp_size = sizeof(pm_resp_start_t);
                            break;
                        }
                        dispatch_status = process_manager_handle_start(req, resp);
                        resp_size = sizeof(pm_resp_start_t);
                    } else {
                        dispatch_status = BHARAT_IPC_STATUS_ERR_LENGTH;
                    }
                    break;
                }
                case PM_OP_STOP: {
                    if (req_header.payload_size >= sizeof(pm_req_stop_t)) {
                        pm_req_stop_t *req = (pm_req_stop_t*)payload_buf;
                        pm_resp_stop_t *resp = (pm_resp_stop_t*)resp_payload_buf;
                        int32_t auth_status = process_manager_authorize(req_header.opcode, req, env.authority_cap);
                        if (auth_status != BHARAT_IPC_STATUS_OK) {
                            resp->status = auth_status;
                            dispatch_status = auth_status;
                            resp_size = sizeof(pm_resp_stop_t);
                            break;
                        }
                        dispatch_status = process_manager_handle_stop(req, resp);
                        resp_size = sizeof(pm_resp_stop_t);
                    } else {
                        dispatch_status = BHARAT_IPC_STATUS_ERR_LENGTH;
                    }
                    break;
                }
                case PM_OP_QUERY: {
                    if (req_header.payload_size >= sizeof(pm_req_query_t)) {
                        pm_req_query_t *req = (pm_req_query_t*)payload_buf;
                        pm_resp_query_t *resp = (pm_resp_query_t*)resp_payload_buf;
                        int32_t auth_status = process_manager_authorize(req_header.opcode, req, env.authority_cap);
                        if (auth_status != BHARAT_IPC_STATUS_OK) {
                            resp->status = auth_status;
                            dispatch_status = auth_status;
                            resp_size = sizeof(pm_resp_query_t);
                            break;
                        }
                        dispatch_status = process_manager_handle_query(req, resp);
                        resp_size = sizeof(pm_resp_query_t);
                    } else {
                        dispatch_status = BHARAT_IPC_STATUS_ERR_LENGTH;
                    }
                    break;
                }
                default:
                    break;
            }
        }

        if (!retained_auth_cap && env.authority_cap != 0U) {
            (void)bharat_ipc_endpoint_close(env.authority_cap);
        }

        resp_header.payload_size = resp_size;
        resp_header.status = dispatch_status;

        if (env.reply_send_cap != 0U) {
            (void)bharat_ipc_send(env.reply_send_cap, &resp_header, resp_size > 0U ? resp_payload_buf : NULL);
            (void)bharat_ipc_endpoint_close(env.reply_send_cap);
        }
    }
}
