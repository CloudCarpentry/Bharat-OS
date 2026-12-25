#include <stdint.h>
#include "vm_manager.h"
#include <ipc_user.h>
#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/syscalls.h>
#include <bharat/uapi/init/bootstrap.h>

void vm_manager_loop(bharat_ipc_endpoint_t endpoint) {
    while (true) {
        if (bh_vm_manager_poll_once(endpoint) != BHARAT_IPC_STATUS_OK) bharat_sched_yield();
    }
}

int main(int argc, char** argv) {
    bharat_runtime_log("VM_MANAGER_LAUNCH\n");
    (void)argc;
    (void)argv;

    vm_manager_init();

    uint32_t send_cap = 0;
    uint32_t receive_cap = 0;
    if (ipc_endpoint_create(&send_cap, &receive_cap) != 0) {
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_STATUS_ERR_NO_MEMORY);
        return 1;
    }

    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0) != 0) return 1;

    if (bh_vm_install_native_kernel_ops() != BHARAT_IPC_STATUS_OK) {
        bharat_runtime_log("VM_MANAGER_BLOCKED: KERNEL_VM_SPACES_UNAVAILABLE\n");
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_IPC_STATUS_ERR_UNSUPPORTED);
        return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
    }

    /* Before READY, so that whoever waits for that can find the service */
    if (namesvc_register(VM_MANAGER_SERVICE_NAME, BHARAT_SERVICE_VM_MANAGER, send_cap,
                         BH_VM_INTERFACE_VERSION_V1, 0) != NAMESVC_STATUS_OK) {
        bharat_runtime_log("VM_MANAGER_BLOCKED: NAMESVC_REFUSED\n");
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_IPC_STATUS_ERR_ENDPOINT);
        return 1;
    }

    bharat_runtime_log("VM_MANAGER_READY\n");
    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) != 0) return 1;

    vm_manager_loop(receive_cap);

    return 0;
}
