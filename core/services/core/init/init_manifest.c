#include "init_manifest.h"
#include <bharat/program_priority.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>


#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/process_manager/contract.h>
#include <bharat/uapi/process_manager/contract_v1.h>
#include <bharat/ipc/ipc.h>
#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/display/bharat_display_broker_v2_types.h>
#include <bharat/uapi/input/input_service.h>
#include <bharat/vm/memory.h>
#include <ipc_user.h>

#ifdef BHARAT_INIT_START_MOBILE_SERVICES
#include <bharat/syscalls.h>
#include <bharat/uapi/syscall/bh_syscall_numbers.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#include <bharat_telephony_v1.h>
#include <bharat_battery_v1.h>
#endif

/* The CPU after init's own, so that not all system calls and IPC are made on one CPU. */
static uint32_t process_manager_cpu(const bharat_user_startup_t *startup) {
    if (!startup) return 0U;
    const uint32_t own = (uint32_t)startup->bootstrap.home_core_id;
    for (uint32_t i = 1; i < 32U; ++i) {
        const uint32_t cpu = (own + i) % 32U;
        if ((startup->bootstrap.online_core_mask & (1ULL << cpu)) != 0U) {
            return BH_BOOTSTRAP_ON_CPU(cpu);
        }
    }
    return 0U;
}

static int spawn_service(void *ctx) {
    init_service_runtime_t *sr = (init_service_runtime_t *)ctx;
    if (!sr || !sr->desc) return -1;

    bharat_runtime_log("INIT: SPAWN_SERVICE_START ");
    bharat_runtime_log(sr->desc->name ? sr->desc->name : "unnamed");
    bharat_runtime_log("\n");

    if (sr->desc->id == INIT_SVC_NAMESVC || sr->desc->id == INIT_SVC_PROCESS_MANAGER) {
        const bool is_namesvc = sr->desc->id == INIT_SVC_NAMESVC;
        const bharat_user_startup_t *startup = bharat_runtime_get_startup();
        int status = bharat_bootstrap_launch(
            is_namesvc ? "services/namesvc" : "services/process_manager", sr->desc->id,
            sr->namesvc_cap, !is_namesvc, is_namesvc ? 0U : process_manager_cpu(startup),
            &sr->launch);
        if (status == 0 && startup && bh_bootstrap_launch_home_cpu(&sr->launch) != startup->bootstrap.home_core_id) {
            bharat_runtime_log("USER_INIT: PROGRAM_ON_ANOTHER_CPU\n");
        }
        return status;
    }

    bharat_service_id_t pm_svc_id = 0;
    bharat_ipc_endpoint_t pm_ep = sr->pm_cap;
    uint32_t pm_version = 0;

    if (pm_ep == 0 || pm_ep == BHARAT_CAP_INVALID_HANDLE) {
        int lookup_ret = namesvc_lookup("bharat.process_manager", &pm_svc_id, &pm_ep, &pm_version);
        if (lookup_ret != NAMESVC_STATUS_OK || pm_ep == BHARAT_CAP_INVALID_HANDLE) {
            bharat_runtime_log("SPAWN_FAIL: NO_PM_EP\n");
            return -1;
        }
    }

    uint64_t exec_handle = sr->desc->executable_desc.executable_handle;
    const char *module_name = sr->desc->executable_desc.module_name;
    if (exec_handle != 0 && module_name != NULL) {
        // Step 1: Register executable with Process Manager
        bh_pm_register_executable_request_v1_t reg_req = {
            .abi_version = BH_PM_INTERFACE_VERSION_V1,
            .struct_size = sizeof(bh_pm_register_executable_request_v1_t),
            .executable_handle = exec_handle,
        };
        __builtin_strncpy(reg_req.module_name, module_name, sizeof(reg_req.module_name) - 1);

        bharat_ipc_msg_header_t reg_req_hdr = {
            .header_version = BHARAT_IPC_HEADER_VERSION_V1,
            .service_id = PROCESS_MANAGER_SERVICE_ID,
            .interface_version = BH_PM_INTERFACE_VERSION_V1,
            .opcode = BH_PM_OP_REGISTER_EXECUTABLE_V1,
            .payload_size = sizeof(bh_pm_register_executable_request_v1_t),
            .reply_endpoint = 0,
        };

        int32_t reg_status = bharat_ipc_send(pm_ep, &reg_req_hdr, &reg_req);
        if (reg_status != BHARAT_IPC_STATUS_OK) {
            bharat_runtime_log("SPAWN_FAIL: REG_FAILED\n");
            return -1;
        }
    } else if (sr->desc->name != NULL) {
        exec_handle = (uint64_t)sr->desc->id;
        module_name = sr->desc->name;
    } else {
        bharat_runtime_log("SPAWN_FAIL: NO_EXEC_DESC\n");
        return -1;
    }

    // Step 2: Create readiness event endpoint pair
    uint32_t event_send = 0;
    uint32_t event_recv = 0;
    if (ipc_endpoint_create(&event_send, &event_recv) != 0) {
        bharat_runtime_log("SPAWN_FAIL: EP_CREATE_FAILED\n");
        return -1;
    }
    sr->launch.event_receive_cap = event_recv;

    // Step 3: Send spawn request with valid executable_handle via authenticated RPC
    bh_pm_spawn_request_v1_t req = {
        .abi_version = BH_PM_INTERFACE_VERSION_V1,
        .struct_size = sizeof(bh_pm_spawn_request_v1_t),
        .executable_handle = exec_handle,
        .priority = BH_PROGRAM_PRIORITY,
        .affinity_mask = 0xFFFFFFFF,
        .memory_profile = 0,
        .reserved = (uint32_t)sr->desc->id,
    };
    __builtin_strncpy(req.process_name, sr->desc->name, sizeof(req.process_name) - 1);

    bharat_ipc_msg_header_t req_hdr = {
        .header_version = BHARAT_IPC_HEADER_VERSION_V1,
        .service_id = PROCESS_MANAGER_SERVICE_ID,
        .interface_version = BH_PM_INTERFACE_VERSION_V1,
        .opcode = BH_PM_OP_SPAWN_V1,
        .payload_size = sizeof(bh_pm_spawn_request_v1_t),
        /* The process manager hands the endpoint to the new service */
        .flags = BHARAT_IPC_FLAG_CAP_DELEGATE,
        .capability_transfer = event_send,
        .reply_endpoint = 0,
    };
    bharat_ipc_msg_header_t rep_hdr = {0};
    bh_pm_spawn_response_v1_t rep = {0};

    int32_t call_status = bharat_ipc_call_ex(pm_ep, &req_hdr, &req, &rep_hdr, &rep, sizeof(rep), 1000);
    if (call_status != BHARAT_IPC_STATUS_OK || rep.status != 0) {
        (void)ipc_endpoint_close(event_send);
        (void)ipc_endpoint_close(event_recv);
        sr->launch.event_receive_cap = 0;
        bharat_runtime_log("SPAWN_FAIL: SPAWN_CALL_FAILED\n");
        return -1;
    }
    sr->launch.process_id = rep.kernel_process_id;
    sr->process_handle = rep.process_handle;
    sr->event_send_cap = event_send;

    bharat_sched_yield();
    return 0;
}

static bool ask_process_manager(const init_service_runtime_t *sr, uint32_t opcode, const void *request,
                                uint32_t request_size, void *answer, uint32_t answer_size) {
    const bharat_ipc_msg_header_t header = {
        .header_version = BHARAT_IPC_HEADER_VERSION_V1, .service_id = PROCESS_MANAGER_SERVICE_ID,
        .interface_version = BH_PM_INTERFACE_VERSION_V1, .opcode = opcode,
        .payload_size = request_size};
    bharat_ipc_msg_header_t answer_header = {0};
    return bharat_ipc_call_ex(sr->pm_cap, &header, request, &answer_header, answer, answer_size,
                              1000) == BHARAT_IPC_STATUS_OK;
}

bool init_program_has_ended(init_service_runtime_t *sr) {
    const bh_pm_wait_request_v1_t wait = {
        .abi_version = BH_PM_INTERFACE_VERSION_V1, .struct_size = sizeof(wait),
        .process_handle = sr->process_handle, .wait_flags = BH_PM_WAIT_NONBLOCK};
    bh_pm_wait_response_v1_t ended = {.status = BHARAT_IPC_STATUS_ERR_BUSY};
    if (!ask_process_manager(sr, BH_PM_OP_WAIT_V1, &wait, sizeof(wait), &ended, sizeof(ended)) ||
        ended.status != BHARAT_IPC_STATUS_OK) return false;

    const bh_pm_reap_request_v1_t reap = {
        .abi_version = BH_PM_INTERFACE_VERSION_V1, .struct_size = sizeof(reap),
        .process_handle = sr->process_handle};
    bh_pm_reap_response_v1_t reaped = {0};
    (void)ask_process_manager(sr, BH_PM_OP_REAP_V1, &reap, sizeof(reap), &reaped, sizeof(reaped));
    (void)ipc_endpoint_close(sr->event_send_cap);
    (void)ipc_endpoint_close(sr->launch.event_receive_cap);
    sr->event_send_cap = sr->launch.event_receive_cap = 0;
    sr->process_handle = 0;
    return true;
}

void init_program_stop(const init_service_runtime_t *sr) {
    const bh_pm_terminate_request_v1_t request = {
        .abi_version = BH_PM_INTERFACE_VERSION_V1, .struct_size = sizeof(request),
        .process_handle = sr->process_handle};
    bh_pm_terminate_response_v1_t answer = {0};
    (void)ask_process_manager(sr, BH_PM_OP_REQUEST_TERMINATE_V1, &request, sizeof(request), &answer,
                              sizeof(answer));
}


#define ANSWER_TICKS 1000U

/* Every answer of the broker to these operations is a result and a reserved field */
_Static_assert(sizeof(bharat_display_broker_v2_ProvideGpuResp_t) ==
                       sizeof(bharat_display_broker_v2_ProvideDisplayResp_t) &&
                   sizeof(bharat_display_broker_v2_ProvideGpuMemoryResp_t) ==
                       sizeof(bharat_display_broker_v2_ProvideDisplayResp_t),
               "answers of the display broker");

static bool send_to_broker(uint32_t opcode, const void *request, uint32_t size, uint32_t cap) {
    bharat_service_id_t service = 0;
    bharat_ipc_endpoint_t broker = BHARAT_CAP_INVALID_HANDLE;
    uint32_t version = 0;
    if (namesvc_lookup("display_broker", &service, &broker, &version) != NAMESVC_STATUS_OK)
        return false;
    const bharat_ipc_msg_header_t header = {
        .header_version = BHARAT_IPC_HEADER_VERSION_V1, .service_id = service,
        .interface_version = version, .opcode = opcode, .payload_size = size,
        .capability_transfer = cap};
    bharat_display_broker_v2_ProvideDisplayResp_t answer = {0};
    bharat_ipc_msg_header_t answer_header = {0};
    const bool given =
        bharat_ipc_call_cap_ex(broker, &header, request,
                               BH_CAP_RIGHT_MEMORY_MAP | BH_CAP_RIGHT_DELEGATE, &answer_header,
                               &answer, sizeof(answer), ANSWER_TICKS) == BHARAT_IPC_STATUS_OK &&
        answer_header.status == BHARAT_IPC_STATUS_OK && answer.result == 0U;
    (void)bharat_ipc_endpoint_close(broker);
    return given;
}

/* Where no memory is a screen, there can be a GPU. As with the input devices, init keeps its
 * capabilities in every case. */
static int give_gpu_to_broker(uint32_t bootstrap_cap) {
    bh_boot_input_device_t gpu = {0};
    if (bh_shared_invoke(bootstrap_cap, BH_BOOTSTRAP_OP_TAKE_GPU, NULL, &gpu) != 0) {
        bharat_runtime_log("INIT: NO_SCREEN\n");
        return -1;
    }
    const bharat_display_broker_v2_ProvideGpuReq_t request = {
        .registers_length = gpu.registers_length, .dma_address = gpu.dma_address,
        .common_offset = gpu.common_offset, .notify_offset = gpu.notify_offset,
        .notify_multiplier = gpu.notify_multiplier, .dma_length = gpu.dma_length};
    const bharat_display_broker_v2_ProvideGpuMemoryReq_t memory = {0};
    const bool given = send_to_broker(BH_DISPLAY_BROKER_V2_OP_PROVIDE_GPU, &request,
                                      sizeof(request), gpu.registers_cap) &&
                       send_to_broker(BH_DISPLAY_BROKER_V2_OP_PROVIDE_GPU_MEMORY, &memory,
                                      sizeof(memory), gpu.dma_cap);
    bharat_runtime_log(given ? "INIT: GPU_GIVEN_TO_BROKER\n" : "INIT: GPU_REFUSED\n");
    return given ? 0 : -1;
}

/* Passes the memory of the boot screen from the kernel to the display broker. After that the
 * kernel does not draw any more. */
static int give_screen_to_broker(uint32_t namesvc_cap) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    if (!startup) return -1;
    const uint32_t bootstrap_cap = (uint32_t)startup->bootstrap.bootstrap_cap;
    namesvc_client_set_endpoint(namesvc_cap);
    bh_boot_display_t screen = {0};
    if (bh_shared_invoke(bootstrap_cap, BH_BOOTSTRAP_OP_TAKE_DISPLAY, NULL, &screen) != 0)
        return give_gpu_to_broker(bootstrap_cap);

    const bharat_display_broker_v2_ProvideDisplayReq_t request = {
        .width = screen.width, .height = screen.height, .stride_bytes = screen.stride,
        .pixel_format = screen.format, .length = screen.length};
    const bool given = send_to_broker(BH_DISPLAY_BROKER_V2_OP_PROVIDE_DISPLAY, &request,
                                      sizeof(request), screen.memory_cap);
    /* On success init keeps its capability: closing that would end the broker's mapping. */
    if (!given) (void)bh_shared_close(screen.memory_cap);
    bharat_runtime_log(given ? "INIT: SCREEN_GIVEN_TO_BROKER\n" : "INIT: SCREEN_REFUSED\n");
    return given ? 0 : -1;
}

static bool send_to_input(bharat_ipc_endpoint_t input, uint32_t opcode, const void *payload,
                          uint32_t size, uint32_t cap) {
    const bharat_ipc_msg_header_t header = {
        .header_version = BHARAT_IPC_HEADER_VERSION_V1, .service_id = BHARAT_SERVICE_INPUTMGR_V1,
        .interface_version = BH_INPUT_SERVICE_INTERFACE_VERSION, .opcode = opcode,
        .payload_size = size, .capability_transfer = cap};
    bharat_ipc_msg_header_t answer = {0};
    return bharat_ipc_call_cap_ex(input, &header, payload,
                                  BH_CAP_RIGHT_MEMORY_MAP | BH_CAP_RIGHT_DELEGATE, &answer, NULL,
                                  0U, ANSWER_TICKS) == BHARAT_IPC_STATUS_OK &&
           answer.status == BHARAT_IPC_STATUS_OK;
}

/* Passes every input device from the kernel to the input service. init keeps its capabilities:
 * closing them would end the mappings, and a device can write to its queue memory even after
 * the service has ended, so that memory must never be used for anything else. */
static void give_input_devices(uint32_t namesvc_cap) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    bharat_service_id_t service = 0;
    bharat_ipc_endpoint_t input = BHARAT_CAP_INVALID_HANDLE;
    uint32_t version = 0;
    namesvc_client_set_endpoint(namesvc_cap);
    if (!startup || namesvc_lookup(BH_INPUT_SERVICE_NAME, &service, &input, &version) !=
                        NAMESVC_STATUS_OK) {
        bharat_runtime_log("INIT: NO_INPUT_SERVICE\n");
        return;
    }
    bool given = false;
    bh_boot_input_device_t device = {0};
    while (bh_shared_invoke((uint32_t)startup->bootstrap.bootstrap_cap,
                            BH_BOOTSTRAP_OP_TAKE_INPUT_DEVICE, NULL, &device) == 0) {
        const bh_input_service_provide_device_t request = {
            .registers_length = device.registers_length, .dma_address = device.dma_address,
            .common_offset = device.common_offset, .notify_offset = device.notify_offset,
            .notify_multiplier = device.notify_multiplier, .config_offset = device.config_offset,
            .dma_length = device.dma_length, .status_offset = device.status_offset};
        const bool accepted =
            send_to_input(input, BH_INPUT_SERVICE_OP_PROVIDE_DEVICE, &request, sizeof(request),
                          device.registers_cap) &&
            send_to_input(input, BH_INPUT_SERVICE_OP_PROVIDE_QUEUE, NULL, 0U, device.dma_cap);
        if (!accepted) bharat_runtime_log("INIT: INPUT_DEVICE_REFUSED\n");
        given = given || accepted;
    }
    (void)bharat_ipc_endpoint_close(input);
    bharat_runtime_log(given ? "INIT: INPUT_GIVEN_TO_SERVICE\n" : "INIT: NO_INPUT_DEVICE\n");
}

#ifdef BHARAT_INIT_START_MOBILE_SERVICES
static void wait_ipc_ticks(uint64_t ticks) {
    (void)bharat_syscall(BH_SYS_SCHED_SLEEP, ticks, 0, 0, 0, 0, 0);
}

static void grant_mobile_caps_to_pid(uint64_t target_pid, uint32_t proc_cap) {
    if (target_pid == 0ULL) return;
    bharat_service_id_t svc_id = 0;
    bharat_ipc_endpoint_t ep = BHARAT_CAP_INVALID_HANDLE;
    uint32_t ver = 0U;
    if (namesvc_lookup(BH_TELEPHONY_SERVICE_NAME, &svc_id, &ep, &ver) == NAMESVC_STATUS_OK &&
        ep != BHARAT_CAP_INVALID_HANDLE) {
        bh_tel_acl_grant_req_t req = {
            .target_pid = target_pid,
            .target_process_object_id = 0ULL,
            .granted_caps = BH_TEL_CAP_READ_STATE | BH_TEL_CAP_CALL_CONTROL |
                            BH_TEL_CAP_SMS_SEND | BH_TEL_CAP_SMS_READ |
                            BH_TEL_CAP_RADIO_POWER | BH_TEL_CAP_DATA_CONTROL,
            .reserved = 0U,
        };
        bharat_ipc_msg_header_t hdr = {
            .header_version = BHARAT_IPC_HEADER_VERSION_V1,
            .service_id = BHARAT_SERVICE_TELEPHONY_V1,
            .interface_version = BH_TELEPHONY_ABI_VERSION,
            .opcode = BH_TEL_OP_GRANT_CLIENT,
            .payload_size = sizeof(req),
            .flags = (proc_cap != 0U) ? BHARAT_IPC_FLAG_CAP_DELEGATE : 0U,
            .capability_transfer = proc_cap,
        };
        bharat_ipc_msg_header_t resp_hdr = {0};
        uint8_t dummy[8];
        int32_t crc = BHARAT_IPC_STATUS_ERR_BUSY;
        for (uint32_t tries = 0U; tries < 20U; ++tries) {
            crc = (proc_cap != 0U)
                      ? bharat_ipc_call_cap_ex(ep, &hdr, &req, BH_CAP_RIGHT_DELEGATE,
                                               &resp_hdr, dummy, sizeof(dummy), 100U)
                      : bharat_ipc_call_ex(ep, &hdr, &req,
                                           &resp_hdr, dummy, sizeof(dummy), 100U);
            if (crc != BHARAT_IPC_STATUS_ERR_TIMEOUT && crc != BHARAT_IPC_STATUS_ERR_BUSY) {
                break;
            }
            wait_ipc_ticks(10U);
        }
        if (crc == BHARAT_IPC_STATUS_OK && resp_hdr.status == BH_TEL_OK) {
            bharat_runtime_log("INIT: MOBILE_TEL_GRANT_OK\n");
        } else if (crc == BHARAT_IPC_STATUS_ERR_TIMEOUT) {
            bharat_runtime_log("INIT: MOBILE_TEL_IPC_TIMEOUT\n");
        } else if (crc == BHARAT_IPC_STATUS_ERR_ENDPOINT || crc == BHARAT_IPC_STATUS_ERR_INVALID) {
            bharat_runtime_log("INIT: MOBILE_TEL_IPC_EP\n");
        } else if (crc != BHARAT_IPC_STATUS_OK) {
            bharat_runtime_log("INIT: MOBILE_TEL_IPC_ERR\n");
        } else if (resp_hdr.status == BH_TEL_ERR_UNAUTHORIZED) {
            bharat_runtime_log("INIT: MOBILE_TEL_UNAUTH\n");
        } else {
            bharat_runtime_log("INIT: MOBILE_TEL_STAT_ERR\n");
        }
        (void)bharat_ipc_endpoint_close(ep);
    } else {
        bharat_runtime_log("INIT: MOBILE_TEL_LOOKUP_FAIL\n");
    }
    ep = BHARAT_CAP_INVALID_HANDLE;
    if (namesvc_lookup(BH_POWER_SERVICE_NAME, &svc_id, &ep, &ver) == NAMESVC_STATUS_OK &&
        ep != BHARAT_CAP_INVALID_HANDLE) {
        bh_pwr_acl_grant_req_v1_t req = {
            .target_pid = target_pid,
            .target_process_object_id = 0ULL,
            .granted_caps = BH_PWR_CAP_READ_TELEMETRY | BH_PWR_CAP_SET_PROFILE |
                            BH_PWR_CAP_CHARGING_POLICY | BH_PWR_CAP_THERMAL_POLICY,
            .reserved = 0U,
        };
        bharat_ipc_msg_header_t hdr = {
            .header_version = BHARAT_IPC_HEADER_VERSION_V1,
            .service_id = BHARAT_SERVICE_DEVICE_POWER_V1,
            .interface_version = BH_POWER_ABI_VERSION,
            .opcode = BH_PWR_OP_GRANT_CLIENT,
            .payload_size = sizeof(req),
            .flags = (proc_cap != 0U) ? BHARAT_IPC_FLAG_CAP_DELEGATE : 0U,
            .capability_transfer = proc_cap,
        };
        bharat_ipc_msg_header_t resp_hdr = {0};
        uint8_t dummy[8];
        int32_t crc = BHARAT_IPC_STATUS_ERR_BUSY;
        for (uint32_t tries = 0U; tries < 20U; ++tries) {
            crc = (proc_cap != 0U)
                      ? bharat_ipc_call_cap_ex(ep, &hdr, &req, BH_CAP_RIGHT_DELEGATE,
                                               &resp_hdr, dummy, sizeof(dummy), 100U)
                      : bharat_ipc_call_ex(ep, &hdr, &req,
                                           &resp_hdr, dummy, sizeof(dummy), 100U);
            if (crc != BHARAT_IPC_STATUS_ERR_TIMEOUT && crc != BHARAT_IPC_STATUS_ERR_BUSY) {
                break;
            }
            wait_ipc_ticks(10U);
        }
        if (crc == BHARAT_IPC_STATUS_OK && resp_hdr.status == BH_PWR_OK) {
            bharat_runtime_log("INIT: DEVICE_POWER_GRANT_OK\n");
        } else if (crc == BHARAT_IPC_STATUS_ERR_TIMEOUT) {
            bharat_runtime_log("INIT: DEVICE_POWER_IPC_TIMEOUT\n");
        } else if (crc == BHARAT_IPC_STATUS_ERR_ENDPOINT || crc == BHARAT_IPC_STATUS_ERR_INVALID) {
            bharat_runtime_log("INIT: DEVICE_POWER_IPC_EP\n");
        } else if (crc == BHARAT_IPC_STATUS_ERR_DECODE) {
            bharat_runtime_log("INIT: DEVICE_POWER_IPC_DECODE\n");
        } else if (crc == BHARAT_IPC_STATUS_ERR_PERM) {
            bharat_runtime_log("INIT: DEVICE_POWER_IPC_PERM\n");
        } else if (crc == BHARAT_IPC_STATUS_ERR_BUSY) {
            bharat_runtime_log("INIT: DEVICE_POWER_IPC_BUSY\n");
        } else if (crc == BHARAT_IPC_STATUS_ERR_UNSUPPORTED) {
            bharat_runtime_log("INIT: DEVICE_POWER_IPC_UNSUP\n");
        } else if (crc != BHARAT_IPC_STATUS_OK) {
            bharat_runtime_log("INIT: DEVICE_POWER_IPC_ERR\n");
        } else if (resp_hdr.status == BH_PWR_ERR_UNAUTHORIZED) {
            bharat_runtime_log("INIT: DEVICE_POWER_UNAUTH\n");
        } else {
            bharat_runtime_log("INIT: DEVICE_POWER_STAT_ERR\n");
        }
        (void)bharat_ipc_endpoint_close(ep);
    } else {
        bharat_runtime_log("INIT: DEVICE_POWER_LOOKUP_FAIL\n");
    }
}
#endif

#ifdef BHARAT_INIT_START_MOBILE_SERVICES
static uint64_t g_desktop_pid = 0ULL;
#endif

void init_grant_mobile_services_for_desktop(void) {
#ifdef BHARAT_INIT_START_MOBILE_SERVICES
    if (g_desktop_pid != 0ULL) {
        grant_mobile_caps_to_pid(g_desktop_pid, 0U);
    }
#endif
}

static int start_desktop(void *ctx) {
    const init_service_runtime_t *sr = ctx;
    if (!sr) return -1;
    const int status = give_screen_to_broker(sr->namesvc_cap);
    if (status != 0) return status;
    give_input_devices(sr->namesvc_cap); /* the desktop is useful to look at without them */
    const int spawn_st = spawn_service(ctx);
#ifdef BHARAT_INIT_START_MOBILE_SERVICES
    if (spawn_st == 0) {
        g_desktop_pid = sr->launch.process_id;
        grant_mobile_caps_to_pid(g_desktop_pid, 0U);
    }
#endif
    return spawn_st;
}

static int stub_rollback(void *ctx) {
    (void)ctx;
    return 0;
}

static int bootstrap_rollback(void *ctx) {
    init_service_runtime_t *sr = ctx;
    if (!sr || !sr->launch.process_cap) return -EINVAL;
    int status = bharat_bootstrap_stop(sr->launch.process_cap);
    if (status != 0) bharat_runtime_log("BOOT_FAIL: ROLLBACK_QUARANTINED\n");
    return status;
}

static const init_service_id_t deps_namesvc[] = { INIT_SVC_NONE };
static const init_service_id_t deps_devmgr[] = { INIT_SVC_NAMESVC };
static const init_service_id_t deps_process_manager[] = { INIT_SVC_NAMESVC };
static const init_service_id_t deps_vm_manager[] = { INIT_SVC_NAMESVC, INIT_SVC_PROCESS_MANAGER };
static const init_service_id_t deps_native_ai_demo[] = { INIT_SVC_NAMESVC, INIT_SVC_PROCESS_MANAGER };
static const init_service_id_t deps_servicemgr[] = { INIT_SVC_NAMESVC };
static const init_service_id_t deps_faultmgr[] = { INIT_SVC_NAMESVC };
static const init_service_id_t deps_boot_displayd[] = { INIT_SVC_NAMESVC };
static const init_service_id_t deps_telemetrymgr[] = { INIT_SVC_NAMESVC, INIT_SVC_FAULTMGR };
static const init_service_id_t deps_storagemgr[] = { INIT_SVC_NAMESVC, INIT_SVC_DEVMGR };
static const init_service_id_t deps_accelmgr[] = { INIT_SVC_NAMESVC };
static const init_service_id_t deps_display_broker[] = { INIT_SVC_NAMESVC, INIT_SVC_PROCESS_MANAGER };
static const init_service_id_t deps_input[] = { INIT_SVC_NAMESVC, INIT_SVC_PROCESS_MANAGER };
static const init_service_id_t deps_mobile_svc[] = { INIT_SVC_NAMESVC, INIT_SVC_PROCESS_MANAGER };
#ifdef BHARAT_INIT_START_MOBILE_SERVICES
static const init_service_id_t deps_desktop[] = { INIT_SVC_DISPLAY_BROKER, INIT_SVC_INPUT, INIT_SVC_MOBILE_TELEPHONY, INIT_SVC_DEVICE_POWER };
#else
static const init_service_id_t deps_desktop[] = { INIT_SVC_DISPLAY_BROKER, INIT_SVC_INPUT };
#endif
static const init_service_id_t deps_window_program[] = { INIT_SVC_DESKTOP };

const init_service_desc_t g_init_manifest[] = {
    {
        .id = INIT_SVC_NAMESVC,
        .name = "namesvc",
        .boot_class = BOOT_CLASS_CORE,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 5000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = bootstrap_rollback,
        .deps = deps_namesvc,
        .dep_count = 0,
        .retry_limit = 3,
        .policy = INIT_SERVICE_REQUIRED,
        .profile_mask = BHARAT_INIT_PROFILE_SMALL | BHARAT_INIT_PROFILE_EMBEDDED_RICH |
                        BHARAT_INIT_PROFILE_MOBILE | BHARAT_INIT_PROFILE_DESKTOP |
                        BHARAT_INIT_PROFILE_DRONE | BHARAT_INIT_PROFILE_CLOUD |
                        BHARAT_INIT_PROFILE_AUTOMOTIVE | BHARAT_INIT_PROFILE_TV |
                        BHARAT_INIT_PROFILE_APPLIANCE | BHARAT_INIT_PROFILE_WATCH,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x4E530001ULL, .module_name = "services/namesvc" },
    },
    {
        .id = INIT_SVC_PROCESS_MANAGER,
        .name = "process_manager",
        .boot_class = BOOT_CLASS_CORE,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 5000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = bootstrap_rollback,
        .deps = deps_process_manager,
        .dep_count = 1,
        .retry_limit = 3,
        .policy = INIT_SERVICE_REQUIRED,
        .profile_mask = BHARAT_INIT_PROFILE_EMBEDDED_RICH | BHARAT_INIT_PROFILE_MOBILE |
                        BHARAT_INIT_PROFILE_DESKTOP | BHARAT_INIT_PROFILE_AUTOMOTIVE |
                        BHARAT_INIT_PROFILE_CLOUD,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x504D0001ULL, .module_name = "services/process_manager" },
    },
    {
        .id = INIT_SVC_VM_MANAGER,
        .name = "vm_manager",
        .boot_class = BOOT_CLASS_CORE,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 5000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = stub_rollback,
        .deps = deps_vm_manager,
        .dep_count = 2,
        .retry_limit = 3,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_EMBEDDED_RICH | BHARAT_INIT_PROFILE_MOBILE |
                        BHARAT_INIT_PROFILE_DESKTOP | BHARAT_INIT_PROFILE_CLOUD,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_MMU,
        .executable_desc = { .executable_handle = 0x564D0001ULL, .module_name = "services/vm_manager" },
    },
    {
        .id = INIT_SVC_DEVMGR,
        .name = "devmgr",
        .boot_class = BOOT_CLASS_INFRA,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 5000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = stub_rollback,
        .deps = deps_devmgr,
        .dep_count = 1,
        .retry_limit = 2,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_SMALL | BHARAT_INIT_PROFILE_EMBEDDED_RICH |
                        BHARAT_INIT_PROFILE_MOBILE | BHARAT_INIT_PROFILE_DESKTOP |
                        BHARAT_INIT_PROFILE_AUTOMOTIVE | BHARAT_INIT_PROFILE_TV |
                        BHARAT_INIT_PROFILE_APPLIANCE | BHARAT_INIT_PROFILE_WATCH |
                        BHARAT_INIT_PROFILE_CLOUD,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x44455601ULL, .module_name = "services/devmgr" },
    },
    {
        .id = INIT_SVC_FAULTMGR,
        .name = "faultmgr",
        .boot_class = BOOT_CLASS_INFRA,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 5000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = stub_rollback,
        .deps = deps_faultmgr,
        .dep_count = 1,
        .retry_limit = 1,
        .policy = INIT_SERVICE_REQUIRED,
        .profile_mask = BHARAT_INIT_PROFILE_SMALL | BHARAT_INIT_PROFILE_EMBEDDED_RICH |
                        BHARAT_INIT_PROFILE_DRONE | BHARAT_INIT_PROFILE_AUTOMOTIVE |
                        BHARAT_INIT_PROFILE_MOBILE | BHARAT_INIT_PROFILE_DESKTOP |
                        BHARAT_INIT_PROFILE_WATCH | BHARAT_INIT_PROFILE_APPLIANCE |
                        BHARAT_INIT_PROFILE_CLOUD | BHARAT_INIT_PROFILE_TV,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x464C5401ULL, .module_name = "services/faultmgr" },
    },
    {
        .id = INIT_SVC_SERVICEMGR,
        .name = "servicemgr",
        .boot_class = BOOT_CLASS_INFRA,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 5000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = stub_rollback,
        .deps = deps_servicemgr,
        .dep_count = 1,
        .retry_limit = 3,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_EMBEDDED_RICH | BHARAT_INIT_PROFILE_MOBILE |
                        BHARAT_INIT_PROFILE_DESKTOP | BHARAT_INIT_PROFILE_AUTOMOTIVE |
                        BHARAT_INIT_PROFILE_CLOUD | BHARAT_INIT_PROFILE_TV,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x534D0001ULL, .module_name = "services/servicemgr" },
    },
    {
        .id = INIT_SVC_BOOT_DISPLAYD,
        .name = "boot_displayd",
        .boot_class = BOOT_CLASS_LATE,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 5000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = stub_rollback,
        .deps = deps_boot_displayd,
        .dep_count = 1,
        .retry_limit = 2,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_MOBILE | BHARAT_INIT_PROFILE_DESKTOP |
                        BHARAT_INIT_PROFILE_TV | BHARAT_INIT_PROFILE_WATCH,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_DISPLAY,
        .executable_desc = { .executable_handle = 0x44535001ULL, .module_name = "services/boot_displayd" },
    },
    {
        .id = INIT_SVC_TELEMETRYMGR,
        .name = "telemetrymgr",
        .boot_class = BOOT_CLASS_OPTIONAL,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 5000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = stub_rollback,
        .deps = deps_telemetrymgr,
        .dep_count = 2,
        .retry_limit = 2,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_MOBILE | BHARAT_INIT_PROFILE_DESKTOP |
                        BHARAT_INIT_PROFILE_AUTOMOTIVE | BHARAT_INIT_PROFILE_CLOUD |
                        BHARAT_INIT_PROFILE_TV | BHARAT_INIT_PROFILE_WATCH,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NETWORK,
        .executable_desc = { .executable_handle = 0x54454C01ULL, .module_name = "services/telemetrymgr" },
    },
    {
        .id = INIT_SVC_STORAGEMGR,
        .name = "storagemgr",
        .boot_class = BOOT_CLASS_INFRA,
        .start_deadline_ms = 1200,
        .ready_deadline_ms = 5000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = stub_rollback,
        .deps = deps_storagemgr,
        .dep_count = 2,
        .retry_limit = 1,
        .policy = INIT_SERVICE_REQUIRED,
        .profile_mask = BHARAT_INIT_PROFILE_DESKTOP | BHARAT_INIT_PROFILE_MOBILE |
                        BHARAT_INIT_PROFILE_TV | BHARAT_INIT_PROFILE_AUTOMOTIVE |
                        BHARAT_INIT_PROFILE_CLOUD | BHARAT_INIT_PROFILE_APPLIANCE,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_STORAGE,
        .executable_desc = { .executable_handle = 0x53544F01ULL, .module_name = "services/storagemgr" },
    },
    {
        .id = INIT_SVC_ACCELMGR,
        .name = "accelmgr",
        .boot_class = BOOT_CLASS_LATE,
        .start_deadline_ms = 800,
        .ready_deadline_ms = 4000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = stub_rollback,
        .deps = deps_accelmgr,
        .dep_count = 1,
        .retry_limit = 0,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_WATCH | BHARAT_INIT_PROFILE_MOBILE |
                        BHARAT_INIT_PROFILE_TV | BHARAT_INIT_PROFILE_DESKTOP,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_SENSORS,
        .executable_desc = { .executable_handle = 0x41434301ULL, .module_name = "services/accelmgr" },
    },
    {
        .id = INIT_SVC_APP_PAYLOAD,
        .name = "app_payload",
        .boot_class = BOOT_CLASS_LATE,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 5000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = stub_rollback,
        .deps = NULL,
        .dep_count = 0,
        .retry_limit = 0,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_TINY,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x41505001ULL, .module_name = "services/app_payload" },
    },
    {
        .id = INIT_SVC_DISPLAY_BROKER,
        .name = "display_broker",
        /* CORE: init waits for its events, and the desktop needs the broker READY */
        .boot_class = BOOT_CLASS_CORE,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 5000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = stub_rollback,
        .deps = deps_display_broker,
        .dep_count = 2,
        .retry_limit = 0,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_MOBILE | BHARAT_INIT_PROFILE_DESKTOP,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x44420001ULL, .module_name = "services/display_broker" },
    },
    {
        .id = INIT_SVC_INPUT,
        .name = "input_service",
        /* CORE: init waits for its events, and the desktop needs the service READY */
        .boot_class = BOOT_CLASS_CORE,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 5000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = stub_rollback,
        .deps = deps_input,
        .dep_count = 2,
        .retry_limit = 0,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_MOBILE | BHARAT_INIT_PROFILE_DESKTOP,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x494E0001ULL, .module_name = "services/input_service" },
    },
    {
        .id = INIT_SVC_MOBILE_TELEPHONY,
        .name = "mobile_telephony",
        .boot_class = BOOT_CLASS_CORE,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 5000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = stub_rollback,
        .deps = deps_mobile_svc,
        .dep_count = 2,
        .retry_limit = 0,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_MOBILE,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x4D540001ULL, .module_name = "services/mobile_telephony" },
    },
    {
        .id = INIT_SVC_DEVICE_POWER,
        .name = "device_power",
        .boot_class = BOOT_CLASS_CORE,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 5000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = stub_rollback,
        .deps = deps_mobile_svc,
        .dep_count = 2,
        .retry_limit = 0,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_MOBILE,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x44500001ULL, .module_name = "services/device_power" },
    },
    {
        .id = INIT_SVC_DESKTOP,
        .name = "desktop",
        /* CORE: init waits for its events, and the desktop needs the broker READY */
        .boot_class = BOOT_CLASS_CORE,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 10000,
        .start_fn = start_desktop,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = stub_rollback,
        .deps = deps_desktop,
        .dep_count = 2,
        .retry_limit = 0,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_MOBILE | BHARAT_INIT_PROFILE_DESKTOP,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x44540001ULL, .module_name = "services/desktop" },
    },
    {
        .id = INIT_SVC_NOTES,
        .name = "notes",
        .boot_class = BOOT_CLASS_ON_REQUEST,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 10000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = NULL,
        .deps = deps_window_program,
        .dep_count = 1,
        .retry_limit = 0,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_MOBILE | BHARAT_INIT_PROFILE_DESKTOP,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x4E540001ULL, .module_name = "services/notes" },
    },
    {
        .id = INIT_SVC_UPTIME,
        .name = "uptime",
        .boot_class = BOOT_CLASS_ON_REQUEST,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 10000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = NULL,
        .deps = deps_window_program,
        .dep_count = 1,
        .retry_limit = 0,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_MOBILE | BHARAT_INIT_PROFILE_DESKTOP,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x55500001ULL, .module_name = "services/uptime" },
    },
    {
        .id = INIT_SVC_PICTURES,
        .name = "pictures",
        .boot_class = BOOT_CLASS_ON_REQUEST,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 10000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = NULL,
        .deps = deps_window_program,
        .dep_count = 1,
        .retry_limit = 0,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_MOBILE | BHARAT_INIT_PROFILE_DESKTOP,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x50490001ULL, .module_name = "services/pictures" },
    },
    {
        .id = INIT_SVC_MONITOR,
        .name = "monitor",
        .boot_class = BOOT_CLASS_ON_REQUEST,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 10000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = NULL,
        .deps = deps_window_program,
        .dep_count = 1,
        .retry_limit = 0,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_MOBILE | BHARAT_INIT_PROFILE_DESKTOP,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x4D4F0001ULL, .module_name = "services/monitor" },
    },
    {
        .id = INIT_SVC_TERMINAL,
        .name = "terminal",
        .boot_class = BOOT_CLASS_ON_REQUEST,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 10000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = NULL,
        .deps = deps_window_program,
        .dep_count = 1,
        .retry_limit = 0,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_MOBILE | BHARAT_INIT_PROFILE_DESKTOP,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_ANY,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x54450001ULL, .module_name = "services/terminal" },
    },
    {
        .id = INIT_SVC_NATIVE_AI_DEMO,
        .name = "native_ai_demo",
        .boot_class = BOOT_CLASS_CORE,
        .start_deadline_ms = 1000,
        .ready_deadline_ms = 10000,
        .start_fn = spawn_service,
        .probe_fn = NULL,
        .bootstrap_hint_fn = NULL,
        .rollback_fn = NULL,
        .deps = deps_native_ai_demo,
        .dep_count = 2,
        .retry_limit = 0,
        .policy = INIT_SERVICE_OPTIONAL,
        .profile_mask = BHARAT_INIT_PROFILE_DESKTOP,
        .board_mask = BHARAT_INIT_BOARD_ANY,
        .personality_mask = BHARAT_INIT_PERSONALITY_NATIVE,
        .required_caps = BHARAT_INIT_CAP_NONE,
        .executable_desc = { .executable_handle = 0x41490001ULL,
                             .module_name = "services/native_ai_demo" },
    },
};

const size_t g_init_manifest_count = sizeof(g_init_manifest) / sizeof(g_init_manifest[0]);
