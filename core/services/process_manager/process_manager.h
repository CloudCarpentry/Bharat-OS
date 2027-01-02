#ifndef PROCESS_MANAGER_H
#define PROCESS_MANAGER_H

#include <stdint.h>
#include <stdbool.h>
#include <bharat/uapi/process_manager/contract.h>
#include <bharat/ipc/ipc.h>
#include <bharat/elf/elf_load_plan.h>
#include <handle_table.h>
#include <bharat/uapi/service_status.h>

#define MAX_PROCESSES 128
#define MAX_EXECUTABLES 16

/* Answers what a system monitor asks. Only builds with a GUI have a program that does. */
#ifndef BH_PM_SERVES_SYSTEM_INFO
#define BH_PM_SERVES_SYSTEM_INFO 0
#endif

// Legacy Process Entry
typedef struct {
    uint32_t process_id;
    uint32_t executable_id;
    uint32_t priority;
    pm_process_state_t state;
    bool in_use;
} process_entry_t;

// v1 Kernel/VM adapter types
typedef struct {
    char name[32];
    uint32_t priority;
    const uint8_t *image_bytes; /* Service-local adapter input, never an IPC field. */
    size_t image_size;
    uint32_t event_send_cap;
    uint32_t service_id;
    uint32_t affinity_mask; /* CPUs that may be the program's home; 0 is any */
} bh_pm_kernel_create_req_t;

typedef struct {
    uint64_t pid;
    uint32_t cap;
    uint32_t event_send_cap;
    uint32_t service_id;
} bh_pm_kernel_process_t;

typedef struct {
    uint64_t space_id;
} bh_vm_kernel_space_t;

typedef struct {
    uint64_t main_thread_id;
    uint64_t entry_point;
} bh_pm_kernel_image_result_t;

typedef struct {
    void *ctx;

    bharat_status_t (*create_process)(void *ctx, const bh_pm_kernel_create_req_t *req,
                              bh_pm_kernel_process_t *out_proc);

    bharat_status_t (*create_vm_space)(void *ctx, bh_pm_kernel_process_t *proc,
                               uint32_t memory_profile,
                               bh_vm_kernel_space_t *out_space);

    bharat_status_t (*realize_image)(void *ctx, bh_pm_kernel_process_t *proc,
                             bh_vm_kernel_space_t *space,
                             const bh_user_image_plan_v1_t *plan,
                             bh_pm_kernel_image_result_t *out_res);

    bharat_status_t (*start_process)(void *ctx, bh_pm_kernel_process_t *proc);

    bharat_status_t (*request_terminate)(void *ctx, bh_pm_kernel_process_t *proc);

    bharat_status_t (*reap_process)(void *ctx, bh_pm_kernel_process_t *proc);

    /* Optional. BUSY as long as the program runs. out_reason is BH_PROCESS_EXITED and so on. */
    bharat_status_t (*query_exit)(void *ctx, bh_pm_kernel_process_t *proc,
                                  int32_t *out_code, uint32_t *out_reason);

    bharat_status_t (*acquire_boot_module)(void *ctx, const char *module_name,
                                           const uint8_t **out_bytes, size_t *out_size);
} bh_pm_kernel_ops_t;

// v1 Process Entry
typedef struct {
    bh_pm_handle_t process_handle;
    bh_vm_space_handle_t vm_space_handle;
    uint64_t kernel_process_id;
    uint32_t kernel_process_cap;
    uint64_t main_thread_id;
    uint64_t incarnation_id;

    uint32_t state; // bh_pm_state_v1_t
    int32_t exit_code;
    uint32_t exit_reason;
    char name[32];

    uint64_t executable_handle;
    uint32_t priority;
    uint32_t affinity_mask;
    uint32_t memory_profile;
    uint32_t event_send_cap;
    uint32_t service_id;
    uint64_t owner; /* process object that asked for it, as the kernel says. Only it may use the handle */
    bool kernel_reaped; /* only this record is left, for whoever asks how it ended */

} bh_pm_process_v1_t;

// Executable image registration
typedef struct {
    uint64_t handle;
    const uint8_t *bytes;
    size_t size;
    bool in_use;
} bh_pm_executable_image_t;

// Process Manager Global Interface
void process_manager_init(void);
void process_manager_loop(bharat_ipc_endpoint_t endpoint);
bharat_status_t process_manager_handle_create(const pm_req_create_t *req, pm_resp_create_t *resp);
bharat_status_t process_manager_handle_start(const pm_req_start_t *req, pm_resp_start_t *resp);
bharat_status_t process_manager_handle_stop(const pm_req_stop_t *req, pm_resp_stop_t *resp);
bharat_status_t process_manager_handle_query(const pm_req_query_t *req, pm_resp_query_t *resp);
bharat_status_t process_manager_authorize(uint32_t opcode, const void *req, bharat_cap_handle_t caller_cap);

// v1 Process Manager Interfaces
/* Installs one complete adapter. NULL restores fail-closed and returns unsupported. */
bharat_status_t bh_pm_set_kernel_ops(const bh_pm_kernel_ops_t *ops);
bool bh_pm_kernel_ops_installed(void);
/* Takes the allowed of the CPUs that can run the program in turn, starting after last.
 * UINT32_MAX if none is allowed. */
uint32_t bh_pm_choose_home_cpu(uint32_t affinity_mask, uint32_t fitting_mask, uint32_t last);
bharat_status_t bh_pm_install_native_kernel_ops(void);
void bh_pm_set_failure_injection(int fail_stage); // 0 = none, 1-5 represent spawn phases
bharat_status_t bh_pm_register_executable(uint64_t handle, const uint8_t *bytes, size_t size);
int bh_pm_get_active_count(void);

// Event receivers/handlers for v1 (exposed for direct transaction host testing)
bharat_status_t bh_pm_handle_register_executable_v1(const bh_pm_register_executable_request_v1_t *req, bh_pm_register_executable_response_v1_t *resp);
bharat_status_t bh_pm_handle_spawn_v1(const bh_pm_spawn_request_v1_t *req, bh_pm_spawn_response_v1_t *resp);
bharat_status_t bh_pm_handle_spawn_with_cap_v1(const bh_pm_spawn_request_v1_t *req, bh_pm_spawn_response_v1_t *resp, uint32_t capability_transfer);
bharat_status_t bh_pm_handle_query_v1(const bh_pm_query_request_v1_t *req, bh_pm_query_response_v1_t *resp);
bharat_status_t bh_pm_handle_terminate_v1(const bh_pm_terminate_request_v1_t *req, bh_pm_terminate_response_v1_t *resp);
bharat_status_t bh_pm_handle_wait_v1(const bh_pm_wait_request_v1_t *req, bh_pm_wait_response_v1_t *resp);
bharat_status_t bh_pm_handle_reap_v1(const bh_pm_reap_request_v1_t *req, bh_pm_reap_response_v1_t *resp);

// Async kernel notifier
/* Finds the programs that have ended, also by a fault, and gives back what they held: memory,
 * endpoints and capabilities. Their records stay until somebody reaps them. Returns true if the
 * kernel could not finish one yet, so that it is worth another try soon. */
bool bh_pm_collect_ended(void);
void bh_pm_notify_exit_v1(uint64_t kernel_process_id, int32_t exit_code, uint32_t exit_reason);

#endif // PROCESS_MANAGER_H
