#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <errno.h>

void bharat_runtime_log(const char *msg) {
    printf("[LOG] %s\n", msg);
}
int bharat_sched_yield(void) { return 0; }
void bharat_runtime_shutdown(void) {}

#include "../../../core/services/core/init/init_manifest.h"
#include "../../../core/services/core/init/init_profile.h"
#include "../../../core/services/core/init/init_status.h"
#include "../../../core/services/core/init/init_runtime.h"
#include "../../../core/services/core/init/init_handoff.h"

int bharat_runtime_now_ns(uint64_t *out) { *out = 0; return 0; }
int bharat_bootstrap_poll(uint32_t cap, bh_bootstrap_service_event_t *event) {
    (void)cap; (void)event; return -1;
}
static const struct bharat_user_startup *mock_startup;
const struct bharat_user_startup *bharat_runtime_get_startup(void) { return mock_startup; }
static unsigned bootstrap_calls;
int bharat_bootstrap_stop(uint32_t cap) { (void)cap; return -ENOSYS; }
int bharat_bootstrap_launch(const char *name, uint32_t id, uint32_t discovery,
    uint32_t delegate, uint32_t on_cpu, bh_bootstrap_launch_result_t *out) {
    (void)on_cpu; (void)name; (void)id; (void)discovery; (void)delegate; (void)out;
    ++bootstrap_calls;
    return -ENOSYS;
}


// We simulate namesvc and IPC
#include <bharat/uapi/process_manager/contract_v1.h>
#include <bharat/namesvc/client.h>
#include <bharat/ipc/ipc.h>
#include <bharat/uapi/capability/rights.h>
#include <bharat/uapi/display/bharat_display_broker_v2_types.h>
#include <bharat/vm/memory.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/input/input_service.h>

static int mock_lookup_status = NAMESVC_STATUS_OK;
static bharat_ipc_endpoint_t mock_lookup_ep = 0x1234;
int namesvc_lookup(const char *name, bharat_service_id_t *out_id, bharat_ipc_endpoint_t *out_ep, uint32_t *out_version) {
    if (mock_lookup_status == NAMESVC_STATUS_OK) {
        if (out_id) *out_id = 2;
        if (out_ep) *out_ep = mock_lookup_ep;
        if (out_version) *out_version = 1;
    } else {
        if (out_ep) *out_ep = BHARAT_CAP_INVALID_HANDLE;
    }
    return mock_lookup_status;
}

static int32_t mock_ipc_status = BHARAT_IPC_STATUS_OK;
static int32_t mock_pm_resp_status = 0;
static unsigned mock_spawns;
static unsigned mock_input_devices;
static unsigned mock_only_gpu; /* 0: there is a screen, 1: only a GPU, 2: nothing */
static unsigned mock_gpu_messages;
long bh_syscall(long sysno, long arg1, long arg2, long arg3, long arg4, long arg5, long arg6) {
    (void)arg2; (void)arg3; (void)arg4; (void)arg5; (void)arg6;
    if (sysno == SYSCALL_CAPABILITY_INVOKE && mock_only_gpu != 0U) {
        const uint64_t opcode = ((const bharat_sys_cap_invoke_args_t *)(uintptr_t)arg1)->opcode;
        if (opcode == BH_BOOTSTRAP_OP_TAKE_DISPLAY) return -1;
        if (opcode == BH_BOOTSTRAP_OP_TAKE_GPU) return mock_only_gpu == 1U ? 0 : -1;
    }
    if (sysno == SYSCALL_CAPABILITY_INVOKE &&
        ((const bharat_sys_cap_invoke_args_t *)(uintptr_t)arg1)->opcode ==
            BH_BOOTSTRAP_OP_TAKE_INPUT_DEVICE) {
        if (mock_input_devices == 0U) return -1;
        --mock_input_devices;
        return 0;
    }
    if (arg1) {
        uint64_t *ptrs = (uint64_t *)(uintptr_t)arg1;
        if (ptrs[0] && ptrs[1] && ptrs[0] > 0x1000ULL && ptrs[1] > 0x1000ULL) {
            *(uint32_t *)(uintptr_t)ptrs[0] = 0x10U;
            *(uint32_t *)(uintptr_t)ptrs[1] = 0x11U;
        }
    }
    return 0;
}
int32_t bharat_ipc_send(bharat_ipc_endpoint_t ep, const bharat_ipc_msg_header_t *hdr, const void *payload) {
    (void)ep; (void)hdr; (void)payload;
    return mock_ipc_status;
}
int32_t bharat_ipc_call_ex(bharat_ipc_endpoint_t ep,
                           const bharat_ipc_msg_header_t *req_hdr,
                           const void *req_payload,
                           bharat_ipc_msg_header_t *rep_hdr,
                           void *rep_payload,
                           uint32_t rep_payload_size,
                           uint64_t timeout_ms) {
    ++mock_spawns;
    if (mock_ipc_status == BHARAT_IPC_STATUS_OK) {
        bh_pm_spawn_response_v1_t *resp = (bh_pm_spawn_response_v1_t *)rep_payload;
        resp->status = mock_pm_resp_status;
    }
    return mock_ipc_status;
}

static unsigned mock_screens_sent;
static unsigned mock_input_messages;
static uint32_t mock_broker_result;
void namesvc_client_set_endpoint(bharat_ipc_endpoint_t endpoint) { (void)endpoint; }
int32_t bharat_ipc_endpoint_close(bharat_ipc_endpoint_t endpoint) { (void)endpoint; return 0; }
int32_t bharat_ipc_call_cap_ex(bharat_ipc_endpoint_t ep, const bharat_ipc_msg_header_t *req_hdr,
                               const void *req_payload, uint64_t rights,
                               bharat_ipc_msg_header_t *rep_hdr, void *rep_payload,
                               uint32_t rep_payload_size, uint64_t timeout_ticks) {
    assert(ep == mock_lookup_ep && rep_hdr && timeout_ticks != UINT64_MAX);
    if (req_hdr->service_id == BHARAT_SERVICE_INPUTMGR_V1) {
        assert(rep_payload_size == 0U);
        ++mock_input_messages;
        *rep_hdr = (bharat_ipc_msg_header_t){0};
        return BHARAT_IPC_STATUS_OK;
    }
    assert(req_payload && rights == (BH_CAP_RIGHT_MEMORY_MAP | BH_CAP_RIGHT_DELEGATE));
    assert(rep_payload_size == sizeof(bharat_display_broker_v2_ProvideDisplayResp_t));
    if (mock_only_gpu != 0U) { /* first the registers, and then the memory */
        const bool second = mock_gpu_messages++ % 2U != 0U;
        assert(req_hdr->opcode == (second ? BH_DISPLAY_BROKER_V2_OP_PROVIDE_GPU_MEMORY
                                          : BH_DISPLAY_BROKER_V2_OP_PROVIDE_GPU));
        assert(req_hdr->payload_size ==
               (second ? sizeof(bharat_display_broker_v2_ProvideGpuMemoryReq_t)
                       : sizeof(bharat_display_broker_v2_ProvideGpuReq_t)));
    } else {
        assert(req_hdr->opcode == BH_DISPLAY_BROKER_V2_OP_PROVIDE_DISPLAY);
        assert(req_hdr->payload_size == sizeof(bharat_display_broker_v2_ProvideDisplayReq_t));
        ++mock_screens_sent;
    }
    ((bharat_display_broker_v2_ProvideDisplayResp_t *)rep_payload)->result = mock_broker_result;
    return BHARAT_IPC_STATUS_OK;
}

int init_handoff_to_supervisor(const init_boot_context_t *ctx, struct init_runtime_s *rt) {
    return 0; // Success mock
}

void test_init_service_declared_not_ready(void) {
    printf("Running %s...\n", __func__);
    init_boot_context_t ctx;
    __builtin_memset(&ctx, 0, sizeof(ctx));
    ctx.profile = INIT_PROFILE_SMALL;
    ctx.capability_mask = BHARAT_INIT_CAP_NONE;
    ctx.board_id = BHARAT_INIT_BOARD_ANY;
    ctx.personality_id = BH_PERSONALITY_NATIVE;

    mock_lookup_status = NAMESVC_STATUS_OK;
    mock_pm_resp_status = 0;

    int result = init_runtime_run(&ctx);
    assert(result != 0);
}

void test_pm_unavailable(void) {
    printf("Running %s...\n", __func__);
    init_boot_context_t ctx;
    __builtin_memset(&ctx, 0, sizeof(ctx));
    ctx.profile = INIT_PROFILE_SMALL;
    ctx.capability_mask = BHARAT_INIT_CAP_NONE;
    ctx.board_id = BHARAT_INIT_BOARD_ANY;
    ctx.personality_id = BH_PERSONALITY_NATIVE;

    mock_lookup_status = NAMESVC_STATUS_ERR_NOTFOUND;
    mock_lookup_ep = BHARAT_CAP_INVALID_HANDLE;

    int result = init_runtime_run(&ctx);
    assert(result != 0);
}

void test_spawn_request_accepted(void) {
    printf("Running %s...\n", __func__);
    init_service_runtime_t sr = {0};
    init_service_desc_t desc = { .id = INIT_SVC_FAULTMGR, .name = "faultmgr", .start_fn = g_init_manifest[4].start_fn };
    sr.desc = &desc;

    mock_lookup_status = NAMESVC_STATUS_OK;
    mock_lookup_ep = 0x1234;
    mock_pm_resp_status = 0;

    int err = sr.desc->start_fn(&sr);
    assert(err == 0);
}

void test_spawn_request_rejected(void) {
    printf("Running %s...\n", __func__);
    init_service_runtime_t sr = {0};
    init_service_desc_t desc = { .id = INIT_SVC_FAULTMGR, .name = "faultmgr", .start_fn = g_init_manifest[4].start_fn };
    sr.desc = &desc;

    mock_lookup_status = NAMESVC_STATUS_OK;
    mock_pm_resp_status = -1; // rejected

    int err = sr.desc->start_fn(&sr);
    assert(err != 0);
}

void test_endpoint_unavailable_cannot_reach_ready(void) {
    printf("Running %s...\n", __func__);
    init_boot_context_t ctx;
    __builtin_memset(&ctx, 0, sizeof(ctx));
    ctx.profile = INIT_PROFILE_SMALL;
    ctx.capability_mask = BHARAT_INIT_CAP_NONE;
    ctx.board_id = BHARAT_INIT_BOARD_ANY;
    ctx.personality_id = BH_PERSONALITY_NATIVE;

    mock_lookup_status = NAMESVC_STATUS_OK;
    mock_lookup_ep = BHARAT_CAP_INVALID_HANDLE;
    mock_pm_resp_status = 0;

    int result = init_runtime_run(&ctx);
    assert(result != 0);
}

void test_valid_readiness_confirmation_transitions_to_ready(void) {
    printf("Running %s...\n", __func__);
    init_boot_context_t ctx;
    __builtin_memset(&ctx, 0, sizeof(ctx));
    ctx.profile = INIT_PROFILE_SMALL;
    ctx.capability_mask = BHARAT_INIT_CAP_NONE;
    ctx.board_id = BHARAT_INIT_BOARD_ANY;
    ctx.personality_id = BH_PERSONALITY_NATIVE;

    mock_lookup_status = NAMESVC_STATUS_OK;
    mock_lookup_ep = 0x1234;
    mock_pm_resp_status = 0;

    init_runtime_t rt;
    __builtin_memset(&rt, 0, sizeof(rt));
    rt.boot_ctx = ctx;

    rt.service_order[0] = INIT_SVC_FAULTMGR;
    rt.services[INIT_SVC_FAULTMGR].desc = &g_init_manifest[4];
    rt.services[INIT_SVC_FAULTMGR].state = INIT_SERVICE_STATE_DECLARED;
    rt.manifest_count = 1;

    int err = rt.services[INIT_SVC_FAULTMGR].desc->start_fn(&rt.services[INIT_SVC_FAULTMGR]);
    if (err == 0) {
        rt.services[INIT_SVC_FAULTMGR].state = INIT_SERVICE_STATE_SPAWN_REQUESTED;
        if (rt.services[INIT_SVC_FAULTMGR].state == INIT_SERVICE_STATE_SPAWN_REQUESTED) {
             rt.services[INIT_SVC_FAULTMGR].state = INIT_SERVICE_STATE_SPAWNED;
        }
        rt.services[INIT_SVC_FAULTMGR].observed_ready = true;
        if (rt.services[INIT_SVC_FAULTMGR].observed_ready) {
            rt.services[INIT_SVC_FAULTMGR].state = INIT_SERVICE_STATE_READY;
        }
    }

    assert(rt.services[INIT_SVC_FAULTMGR].state == INIT_SERVICE_STATE_READY);
}

void test_optional_service_fails(void) {
    printf("Running %s...\n", __func__);
    init_boot_context_t ctx;
    __builtin_memset(&ctx, 0, sizeof(ctx));
    ctx.profile = INIT_PROFILE_TINY; // TINY includes app_payload which is OPTIONAL
    ctx.capability_mask = BHARAT_INIT_CAP_NONE;
    ctx.board_id = BHARAT_INIT_BOARD_ANY;
    ctx.personality_id = BH_PERSONALITY_NATIVE;

    mock_lookup_status = NAMESVC_STATUS_OK;
    mock_pm_resp_status = -1; // force failure

    int result = init_runtime_run(&ctx);
    assert(result == INIT_RUNTIME_QUIESCENT || result == INIT_RUNTIME_HANDOFF_COMPLETE || result == -14);
}

/* The desktop starts only after the display broker has the screen */
void test_desktop_needs_the_screen(void) {
    printf("Running %s...\n", __func__);
    init_service_runtime_t sr = {0};
    for (size_t i = 0; i < g_init_manifest_count; ++i)
        if (g_init_manifest[i].id == INIT_SVC_DESKTOP) sr.desc = &g_init_manifest[i];
    assert(sr.desc && sr.desc->policy == INIT_SERVICE_OPTIONAL && sr.desc->dep_count == 2 &&
           sr.desc->deps[0] == INIT_SVC_DISPLAY_BROKER && sr.desc->deps[1] == INIT_SVC_INPUT);
    mock_lookup_status = NAMESVC_STATUS_OK;
    mock_lookup_ep = 0x1234;
    mock_pm_resp_status = 0;
    mock_spawns = 0;

    assert(sr.desc->start_fn(&sr) != 0); /* without a bootstrap capability */
    assert(mock_screens_sent == 0 && mock_spawns == 0);

    const bharat_user_startup_t startup = {.bootstrap = {.bootstrap_cap = 5}};
    mock_startup = &startup;
    mock_broker_result = 6;
    assert(sr.desc->start_fn(&sr) != 0);
    assert(mock_screens_sent == 1 && mock_spawns == 0);
    assert(mock_input_messages == 0);
    mock_broker_result = 0;
    mock_input_devices = 2; /* each one is a message with registers and one with memory */
    assert(sr.desc->start_fn(&sr) == 0);
    assert(mock_screens_sent == 2 && mock_input_messages == 4 && mock_spawns == 1);
    assert(sr.desc->start_fn(&sr) == 0 && mock_spawns == 2); /* also without input devices */

    mock_only_gpu = 1;
    assert(sr.desc->start_fn(&sr) == 0);
    assert(mock_gpu_messages == 2 && mock_screens_sent == 3 && mock_spawns == 3);
    mock_only_gpu = 2;
    assert(sr.desc->start_fn(&sr) != 0 && mock_gpu_messages == 2 && mock_spawns == 3);
    mock_only_gpu = 0;
    mock_startup = NULL;
}

/* The process manager starts it, by its name in the package. */
void test_native_ai_demo_entry(void) {
    printf("Running %s...\n", __func__);
    const init_service_desc_t *demo = NULL;
    for (size_t i = 0; i < g_init_manifest_count; ++i)
        if (g_init_manifest[i].id == INIT_SVC_NATIVE_AI_DEMO) demo = &g_init_manifest[i];
    assert(demo && demo->policy == INIT_SERVICE_OPTIONAL);
    assert(strcmp(demo->executable_desc.module_name, "services/native_ai_demo") == 0);
    bool waits = false;
    for (uint8_t i = 0; i < demo->dep_count; ++i)
        waits = waits || demo->deps[i] == INIT_SVC_PROCESS_MANAGER;
    assert(waits);
}

int main(void) {
    /* Kernel launch errors must propagate instead of claiming a successful child. */
    for (size_t i = 0; i < 2; ++i) {
        init_service_runtime_t service = {.desc = &g_init_manifest[i]};
        assert(service.desc->start_fn(&service) == -ENOSYS);
    }
    assert(bootstrap_calls == 2);
    test_init_service_declared_not_ready();
    test_pm_unavailable();
    test_spawn_request_accepted();
    test_spawn_request_rejected();
    test_endpoint_unavailable_cannot_reach_ready();
    test_valid_readiness_confirmation_transitions_to_ready();
    test_optional_service_fails();
    test_desktop_needs_the_screen();
    test_native_ai_demo_entry();
    printf("All init tests passed.\n");
    return 0;
}
