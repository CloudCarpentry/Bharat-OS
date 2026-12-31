#include "init_runtime.h"
#include "init_handoff.h"
#include "init_contract.h"
#include "init_graph.h"
#include "init_profile.h"
#include <bharat/runtime/runtime.h>
#include <errno.h>
#include <stdio.h>
#include <bharat/syscalls.h>
#include <bharat/uapi/syscall/bh_syscall_status.h>

static bool is_required_boot_class(init_boot_class_t cls) {
    return (cls == BOOT_CLASS_CORE || cls == BOOT_CLASS_INFRA);
}

static bool filter_service(const init_service_desc_t *desc, const init_boot_context_t *ctx) {
    if (desc->id == INIT_SVC_DISPLAY_BROKER || desc->id == INIT_SVC_INPUT ||
        desc->id == INIT_SVC_DESKTOP) {
#ifndef BHARAT_INIT_START_DESKTOP
        return false; /* the build has no desktop */
#endif
    } else if (desc->id == INIT_SVC_MOBILE_TELEPHONY || desc->id == INIT_SVC_DEVICE_POWER) {
#ifndef BHARAT_INIT_START_MOBILE_SERVICES
        return false; /* the build has no mobile services */
#endif
    } else if (desc->id == INIT_SVC_NOTES || desc->id == INIT_SVC_UPTIME ||
               desc->id == INIT_SVC_PICTURES || desc->id == INIT_SVC_MONITOR ||
               desc->id == INIT_SVC_TERMINAL) {
#ifndef BHARAT_INIT_START_WINDOW_PROGRAMS
        return false; /* the shell has the whole screen, as on a phone */
#endif
    } else if (desc->id == INIT_SVC_NATIVE_AI_DEMO) {
#ifndef BHARAT_INIT_START_NATIVE_AI_DEMO
        return false; /* only the image of the demo has the program */
#endif
    } else {
#ifdef BHARAT_INIT_CORE_BOOTSTRAP_ONLY
    /* The target declares the P0 package/graph: real bootstrap and core services. */
    if (desc->id != INIT_SVC_NAMESVC && desc->id != INIT_SVC_PROCESS_MANAGER &&
        desc->id != INIT_SVC_VM_MANAGER) return false;
#endif
    }
    if (!(desc->profile_mask & (uint64_t)ctx->profile)) {
        return false;
    }

    if (desc->board_mask != (uint32_t)BHARAT_INIT_BOARD_ANY && !(desc->board_mask & ctx->board_id)) {
        return false;
    }

    if (desc->personality_mask != BHARAT_INIT_PERSONALITY_ANY && !(desc->personality_mask & (1 << ctx->personality_id))) {
        return false;
    }

    if ((desc->required_caps & ctx->capability_mask) != desc->required_caps) {
        return false;
    }

    return true;
}

static init_service_runtime_t* find_runtime_by_id(init_runtime_t *rt, init_service_id_t id) {
    if (id <= INIT_SVC_NONE || id >= INIT_SERVICE_ID_MAX) return NULL;
    return &rt->services[id];
}

static bool deps_ready(init_runtime_t *rt, const init_service_desc_t *desc) {
    if (desc->dep_count == 0 || desc->deps == NULL) {
        return true;
    }

    for (uint8_t i = 0; i < desc->dep_count; i++) {
        init_service_id_t dep_id = desc->deps[i];
        if (dep_id == INIT_SVC_NONE) continue;

        init_service_runtime_t *dep_rt = find_runtime_by_id(rt, dep_id);
        if (!dep_rt) {
            return false;
        }

        if (dep_rt->state != INIT_SERVICE_STATE_READY) {
            return false;
        }
    }

    return true;
}

static void try_launch_services(init_runtime_t *rt, init_boot_class_t target_class) {
    for (size_t i = 0; i < rt->manifest_count; i++) {
        init_service_id_t id = rt->service_order[i];
        init_service_runtime_t *sr = &rt->services[id];

        if (sr->desc == NULL) continue;
        if (sr->desc->boot_class != target_class) continue;

        if (sr->state != INIT_SERVICE_STATE_DECLARED && sr->state != INIT_SERVICE_STATE_WAITING_DEPS) {
            continue;
        }

        if (!deps_ready(rt, sr->desc)) {
            sr->state = INIT_SERVICE_STATE_WAITING_DEPS;
            continue;
        }

        bharat_runtime_log("INIT: TRY_LAUNCH ");
        bharat_runtime_log(sr->desc->name ? sr->desc->name : "unnamed");
        bharat_runtime_log("\n");

        sr->state = INIT_SERVICE_STATE_SPAWN_REQUESTED;
        sr->namesvc_cap = sr->desc->id == INIT_SVC_NAMESVC ? 0 :
            rt->services[INIT_SVC_NAMESVC].launch.service_send_cap;
        sr->pm_cap = (sr->desc->id == INIT_SVC_NAMESVC || sr->desc->id == INIT_SVC_PROCESS_MANAGER) ? 0 :
            rt->services[INIT_SVC_PROCESS_MANAGER].launch.service_send_cap;

        int err = -1;
        if (sr->desc->probe_fn) {
            if (!sr->desc->probe_fn(&rt->boot_ctx)) {
                sr->state = INIT_SERVICE_STATE_SKIPPED;
                continue;
            }
        }

        if (sr->desc->bootstrap_hint_fn) {
            init_launch_result_t res = {0};
            err = sr->desc->bootstrap_hint_fn(&rt->boot_ctx, &res);
        } else if (sr->desc->start_fn) {
            err = sr->desc->start_fn((void*)sr);
        } else {
            err = 0;
        }

        sr->last_error = err;

        if (err == 0) {
            if (sr->state == INIT_SERVICE_STATE_SPAWN_REQUESTED) {
                 sr->state = INIT_SERVICE_STATE_SPAWNED;
            }
            if (sr->launch.event_receive_cap) {
                uint64_t now;
                if (bharat_runtime_now_ns(&now) != 0) {
                    bharat_runtime_log("BOOT_FAIL: READINESS_CLOCK\n");
                    sr->state = INIT_SERVICE_STATE_FAILED;
                    sr->last_error = -EIO;
                } else {
                    sr->ready_deadline_ns = now + (uint64_t)sr->desc->ready_deadline_ms * 1000000ULL;
                }
            }
            if (sr->observed_ready) {
                sr->state = INIT_SERVICE_STATE_READY;
            }
            if (sr->desc->rollback_fn &&
                init_rollback_record(&rt->rollback, id,
                                     sr->desc->rollback_fn, sr) != 0) {
                sr->state = INIT_SERVICE_STATE_FAILED;
                sr->last_error = -ENOSPC;
            }
        } else {
            bharat_runtime_log("INIT: LAUNCH_FAILED ");
            bharat_runtime_log(sr->desc->name ? sr->desc->name : "unnamed");
            bharat_runtime_log("\n");
            sr->state = INIT_SERVICE_STATE_FAILED;
        }
    }
}

static bool any_failed_in_class(const init_runtime_t *rt, init_boot_class_t cls) {
    for (size_t i = 0; i < rt->manifest_count; i++) {
        init_service_id_t id = rt->service_order[i];
        const init_service_runtime_t *sr = &rt->services[id];
        if (sr->desc == NULL || sr->desc->boot_class != cls) continue;

        if (sr->state == INIT_SERVICE_STATE_FAILED && sr->required_for_boot) {
            return true;
        }
    }
    return false;
}

static bool any_service_failed_in_class(const init_runtime_t *rt,
                                        init_boot_class_t cls) {
    for (size_t i = 0; i < rt->manifest_count; ++i) {
        const init_service_runtime_t *sr = &rt->services[rt->service_order[i]];
        if (sr->desc && sr->desc->boot_class == cls &&
            sr->state == INIT_SERVICE_STATE_FAILED) return true;
    }
    return false;
}

static bool all_ready_in_class(const init_runtime_t *rt, init_boot_class_t cls) {
    for (size_t i = 0; i < rt->manifest_count; i++) {
        init_service_id_t id = rt->service_order[i];
        const init_service_runtime_t *sr = &rt->services[id];
        if (sr->desc == NULL || sr->desc->boot_class != cls) continue;

        if (sr->state != INIT_SERVICE_STATE_READY && sr->state != INIT_SERVICE_STATE_SKIPPED) {
            if (sr->required_for_boot) return false;
        }
    }
    return true;
}

int init_service_apply_event(init_service_runtime_t *sr, const bh_bootstrap_service_event_t *event) {
    if (!sr || !sr->desc || !event || event->version != BH_BOOTSTRAP_SERVICE_ABI ||
        event->service_id != (uint32_t)sr->desc->id ||
        (sr->state != INIT_SERVICE_STATE_SPAWNED && sr->state != INIT_SERVICE_STATE_ENDPOINT_BOUND))
        return -EINVAL;
    if (event->type == BH_BOOTSTRAP_EVENT_FAILED || event->status != 0) {
        sr->state = INIT_SERVICE_STATE_FAILED;
        sr->last_error = event->status ? event->status : -EIO;
        return 0;
    }
    if (event->type == BH_BOOTSTRAP_EVENT_BOUND && sr->state == INIT_SERVICE_STATE_SPAWNED) {
        sr->state = INIT_SERVICE_STATE_ENDPOINT_BOUND;
        sr->observed_registered = true;
        return 0;
    }
    if (event->type == BH_BOOTSTRAP_EVENT_READY && sr->state == INIT_SERVICE_STATE_ENDPOINT_BOUND) {
        sr->state = INIT_SERVICE_STATE_READY;
        sr->observed_ready = true;
        return 0;
    }
    return -EINVAL;
}

static void report_readiness_failure(const init_service_runtime_t *sr, const char *reason) {
    /* Only a required service can fail the boot */
    bharat_runtime_log(sr->required_for_boot ? "BOOT_FAIL: " : "INIT: OPTIONAL_SERVICE_FAILED: ");
    bharat_runtime_log(reason);
    bharat_runtime_log("\n");
}

/* Takes one event from each service of the class that is starting. False if none is. */
static bool take_events(init_runtime_t *rt, init_boot_class_t cls) {
    bool pending = false;
    for (size_t i = 0; i < rt->manifest_count; ++i) {
        init_service_runtime_t *sr = &rt->services[rt->service_order[i]];
        if (!sr->desc || sr->desc->boot_class != cls ||
            (sr->state != INIT_SERVICE_STATE_SPAWNED && sr->state != INIT_SERVICE_STATE_ENDPOINT_BOUND)) continue;
        if (!sr->launch.event_receive_cap) {
            sr->state = INIT_SERVICE_STATE_FAILED;
            sr->last_error = -ENOSYS;
            continue;
        }
        pending = true;
        bh_bootstrap_service_event_t event = {0};
        int err = bharat_bootstrap_poll(sr->launch.event_receive_cap, &event);
        if (err == 0) {
            if (init_service_apply_event(sr, &event) != 0) {
                report_readiness_failure(sr, "INVALID_SERVICE_EVENT");
                sr->state = INIT_SERVICE_STATE_FAILED;
                sr->last_error = -EINVAL;
            }
            /* Reevaluate dependencies after each validated event. */
            try_launch_services(rt, cls);
        } else if (err != BH_ERR_TRY_AGAIN) {
            report_readiness_failure(sr, "READINESS_TRANSPORT");
            sr->state = INIT_SERVICE_STATE_FAILED;
            sr->last_error = err;
        }
        uint64_t now;
        if (sr->state != INIT_SERVICE_STATE_READY && sr->state != INIT_SERVICE_STATE_FAILED &&
            (bharat_runtime_now_ns(&now) != 0 || now >= sr->ready_deadline_ns)) {
            sr->state = INIT_SERVICE_STATE_FAILED;
            sr->last_error = BH_ERR_TIMEOUT;
            report_readiness_failure(sr, "SERVICE_READY_TIMEOUT");
        }
    }
    return pending;
}

/* Returns when every service of the class is ready, skipped or failed, or when a
 * required one failed. Optional services are waited for as well: their events would
 * otherwise stay unread, and a service blocks until its event is taken. */
static void converge_class(init_runtime_t *rt, init_boot_class_t cls) {
    for (;;) {
        try_launch_services(rt, cls);
        if (any_failed_in_class(rt, cls)) {
            return;
        }
        if (!take_events(rt, cls)) return; /* unresolved dependencies cannot make progress */
        bharat_sched_yield();
    }
}

static bool g_vm_manager_ready;
static uint32_t g_namesvc_cap;

bool init_runtime_vm_manager_ready(void) {
    return g_vm_manager_ready;
}

uint32_t init_runtime_namesvc_cap(void) {
    return g_namesvc_cap;
}

static init_runtime_t rt;

uint32_t init_runtime_process_manager_cap(void) {
    return rt.services[INIT_SVC_PROCESS_MANAGER].launch.service_send_cap;
}

int init_runtime_run(init_boot_context_t *ctx) {
    __builtin_memset(&rt, 0, sizeof(rt));
    rt.boot_ctx = *ctx;

    init_event_queue_init(&rt.event_queue);

    rt.phase = INIT_PHASE_CONTEXT_READY;

    // Validate Kernel Health
    rt.phase = INIT_PHASE_KERNEL_HEALTH_VALIDATED;
    if (ctx->kernel_health.level == INIT_KERNEL_HEALTH_UNSAFE) {
        rt.outcome = INIT_BOOT_OUTCOME_SAFE_MODE;
        rt.failure_class = INIT_FAIL_PROFILE;
        ctx->safe_mode_requested = true;
        goto finish;
    }

    rt.phase = INIT_PHASE_PROFILE_SELECTED;
    rt.phase = INIT_PHASE_PERSONALITY_SELECTED;

    // 1. Filter manifest
    rt.phase = INIT_PHASE_MANIFEST_SELECTED;
    init_service_desc_t filtered_manifest[INIT_SERVICE_ID_MAX];
    size_t filtered_count = 0;

    for (size_t i = 0; i < g_init_manifest_count; i++) {
        init_service_id_t id = g_init_manifest[i].id;

        if (id <= 0 || id >= INIT_SERVICE_ID_MAX) {
            rt.failure_class = INIT_FAIL_PROFILE;
            rt.outcome = INIT_BOOT_OUTCOME_SAFE_MODE;
            ctx->safe_mode_requested = true;
            goto finish;
        }

        if (filter_service(&g_init_manifest[i], ctx)) {
            if (filtered_count >= INIT_SERVICE_ID_MAX) {
                rt.failure_class = INIT_FAIL_PROFILE;
                rt.outcome = INIT_BOOT_OUTCOME_SAFE_MODE;
                ctx->safe_mode_requested = true;
                goto finish;
            }

            if (rt.services[id].desc != NULL) {
                rt.failure_class = INIT_FAIL_PROFILE;
                rt.outcome = INIT_BOOT_OUTCOME_SAFE_MODE;
                ctx->safe_mode_requested = true;
                goto finish;
            }

            filtered_manifest[filtered_count] = g_init_manifest[i];

            rt.service_order[rt.manifest_count] = id;
            rt.services[id].desc = &g_init_manifest[i];
            rt.services[id].state = g_init_manifest[i].boot_class == BOOT_CLASS_ON_REQUEST
                                        ? INIT_SERVICE_STATE_ON_REQUEST : INIT_SERVICE_STATE_DECLARED;
            rt.services[id].attempts = 0;
            rt.services[id].last_error = 0;

            if (g_init_manifest[i].policy == INIT_SERVICE_REQUIRED) {
                rt.services[id].required_for_boot = true;
            } else if (g_init_manifest[i].policy == INIT_SERVICE_OPTIONAL) {
                rt.services[id].required_for_boot = false;
            } else if (is_required_boot_class(g_init_manifest[i].boot_class)) {
                rt.services[id].required_for_boot = true;
            }
            rt.manifest_count++;
            filtered_count++;
        }
    }

    init_graph_result_t graph_rc = init_graph_validate(filtered_manifest, filtered_count, ctx);
    if (graph_rc != INIT_GRAPH_OK) {
        rt.failure_class = init_graph_failure_to_init_failure(graph_rc);
        rt.outcome = INIT_BOOT_OUTCOME_SAFE_MODE;
        ctx->safe_mode_requested = true;
        goto finish;
    }

    rt.phase = INIT_PHASE_GRAPH_VALIDATED;

    // 2. CORE Class
    rt.phase = INIT_PHASE_CORE_STARTING;
    converge_class(&rt, BOOT_CLASS_CORE);
    if (any_failed_in_class(&rt, BOOT_CLASS_CORE)) {
        rt.failure_class = INIT_FAIL_LAUNCH;
        rt.outcome = INIT_BOOT_OUTCOME_SAFE_MODE;
        ctx->safe_mode_requested = true;
        (void)init_rollback_run(&rt.rollback, rt.services);
        goto finish;
    }
    if (!all_ready_in_class(&rt, BOOT_CLASS_CORE)) {
        rt.failure_class = INIT_FAIL_TIMEOUT;
        rt.outcome = INIT_BOOT_OUTCOME_SAFE_MODE;
        ctx->safe_mode_requested = true;
        (void)init_rollback_run(&rt.rollback, rt.services);
        goto finish;
    }
    if (any_service_failed_in_class(&rt, BOOT_CLASS_CORE)) {
        rt.outcome = INIT_BOOT_OUTCOME_DEGRADED;
    }
    rt.phase = INIT_PHASE_CORE_READY;
    bharat_runtime_log("BOOT_CLASS_CORE_READY\n");

    // 3. INFRA Class
    rt.phase = INIT_PHASE_INFRA_STARTING;
    try_launch_services(&rt, BOOT_CLASS_INFRA);
    if (any_failed_in_class(&rt, BOOT_CLASS_INFRA)) {
        rt.failure_class = INIT_FAIL_LAUNCH;
        rt.outcome = INIT_BOOT_OUTCOME_SAFE_MODE;
        ctx->safe_mode_requested = true;
        (void)init_rollback_run(&rt.rollback, rt.services);
        goto finish;
    }
    if (any_service_failed_in_class(&rt, BOOT_CLASS_INFRA)) {
        rt.outcome = INIT_BOOT_OUTCOME_DEGRADED;
    }
    rt.phase = INIT_PHASE_INFRA_READY;

    // 4. OPTIONAL / LATE / DIAGNOSTIC (best effort)
    rt.phase = INIT_PHASE_OPTIONAL_STARTING;
    try_launch_services(&rt, BOOT_CLASS_OPTIONAL);
    try_launch_services(&rt, BOOT_CLASS_LATE);
    if (any_service_failed_in_class(&rt, BOOT_CLASS_OPTIONAL) ||
        any_service_failed_in_class(&rt, BOOT_CLASS_LATE)) {
        rt.outcome = INIT_BOOT_OUTCOME_DEGRADED;
    }
    if (ctx->diagnostics_requested || ctx->safe_mode_requested) {
        try_launch_services(&rt, BOOT_CLASS_DIAGNOSTIC);
    }

    rt.outcome = (rt.outcome == INIT_BOOT_OUTCOME_DEGRADED) ? INIT_BOOT_OUTCOME_DEGRADED : INIT_BOOT_OUTCOME_STABLE;

finish:
    g_namesvc_cap = rt.services[INIT_SVC_NAMESVC].launch.service_send_cap;
    g_vm_manager_ready = rt.services[INIT_SVC_VM_MANAGER].state == INIT_SERVICE_STATE_READY;

    // Status Report
    init_status_report(rt.services, INIT_SERVICE_ID_MAX);

    /* A failed required graph cannot become healthy through supervisor handoff.
     * Preserve the failure even when the supervisor accepts or is absent. */
    if (rt.outcome == INIT_BOOT_OUTCOME_SAFE_MODE) {
        return -EFAULT;
    }

    // Handoff is a property of the resolved service graph, not the hardware profile.
    init_service_runtime_t *supervisor = &rt.services[INIT_SVC_SERVICEMGR];
    if (supervisor->desc == NULL || supervisor->state == INIT_SERVICE_STATE_SKIPPED) {
        bharat_runtime_log("services/init: no supervisor selected; retaining lifecycle authority.\n");
        rt.phase = INIT_PHASE_QUIESCENT;
        return rt.outcome == INIT_BOOT_OUTCOME_STABLE ? INIT_RUNTIME_RETAINED : INIT_RUNTIME_QUIESCENT;
    }

    rt.phase = INIT_PHASE_HANDOFF_PREPARED;
    const init_profile_policy_t *policy = init_profile_get_policy(ctx->profile);
    int handoff_res = -EIO;
    for (uint8_t attempt = 0; attempt <= policy->handoff_retry_count; ++attempt) {
        handoff_res = init_handoff_to_supervisor(ctx, &rt);
        if (handoff_res == 0 || handoff_res == -EPERM) break;
    }
    if (handoff_res == 0) {
        rt.phase = INIT_PHASE_HANDOFF_COMPLETE;
    } else if (handoff_res == -ENOENT) {
        /*
         * Development and standalone target profiles may intentionally package no
         * separate servicemgr image. The service graph is already stable, so
         * quiesce as a degraded bootstrap authority rather than spinning in a
         * false timeout.
         */
        bharat_runtime_log("services/init: HANDOFF_DEFERRED (supervisor unavailable).\n");
        rt.phase = INIT_PHASE_QUIESCENT;
        rt.outcome = INIT_BOOT_OUTCOME_DEGRADED;
    } else {
        rt.outcome = INIT_BOOT_OUTCOME_HANDOFF_FAILED;
    }

    if (rt.phase == INIT_PHASE_QUIESCENT) {
        return INIT_RUNTIME_QUIESCENT;
    }
    return (rt.outcome == INIT_BOOT_OUTCOME_STABLE) ?
        INIT_RUNTIME_HANDOFF_COMPLETE : -EFAULT;
}

/* ---- programs that the desktop starts ---- */

#define SERVE_MS 100U
#define IDLE_MS 1000U
#define CHECK_NS UINT64_C(500000000)
/* A program whose window was closed ends by itself. If it does not, a new one replaces it. */
#define OLD_ONE_ENDS_NS UINT64_C(3000000000)

static void log_program(const char *what, const init_service_runtime_t *sr) {
    bharat_runtime_log(what);
    bharat_runtime_log(sr->desc->name);
    bharat_runtime_log("\n");
}

static void take_start_request(const init_service_runtime_t *desktop, uint64_t now) {
    bh_bootstrap_service_event_t event = {0};
    if (bharat_bootstrap_poll(desktop->launch.event_receive_cap, &event) != 0) return;
    init_service_runtime_t *sr =
        event.version == BH_BOOTSTRAP_SERVICE_ABI && event.type == BH_BOOTSTRAP_EVENT_START_PROGRAM &&
                event.service_id == (uint32_t)INIT_SVC_DESKTOP
            ? find_runtime_by_id(&rt, (init_service_id_t)event.status) : NULL;
    if (!sr || !sr->desc || sr->desc->boot_class != BOOT_CLASS_ON_REQUEST) {
        bharat_runtime_log("INIT: START_REFUSED\n");
        return;
    }
    if (sr->start_asked || (sr->state != INIT_SERVICE_STATE_ON_REQUEST &&
                            sr->state != INIT_SERVICE_STATE_READY)) return; /* it is starting */
    sr->start_asked = true;
    sr->stop_at_ns = now + OLD_ONE_ENDS_NS;
    sr->check_at_ns = now;
}

static void serve_program(init_service_runtime_t *sr, uint64_t now) {
    if (sr->state == INIT_SERVICE_STATE_ON_REQUEST) {
        if (!sr->start_asked) return;
        sr->start_asked = sr->observed_registered = sr->observed_ready = false;
        sr->state = INIT_SERVICE_STATE_DECLARED;
        try_launch_services(&rt, BOOT_CLASS_ON_REQUEST);
        if (!sr->process_handle) sr->state = INIT_SERVICE_STATE_ON_REQUEST; /* it did not start */
        sr->check_at_ns = now + CHECK_NS;
        return;
    }
    if (now < sr->check_at_ns) return;
    sr->check_at_ns = now + CHECK_NS;
    if (init_program_has_ended(sr)) {
        log_program("INIT: PROGRAM_ENDED ", sr);
        sr->state = INIT_SERVICE_STATE_ON_REQUEST;
    } else if (sr->state == INIT_SERVICE_STATE_FAILED || (sr->start_asked && now >= sr->stop_at_ns)) {
        log_program("INIT: STOP_PROGRAM ", sr);
        init_program_stop(sr);
    }
}

uint32_t init_runtime_serve_desktop(void) {
    const init_service_runtime_t *desktop = &rt.services[INIT_SVC_DESKTOP];
    uint64_t now;
    if (desktop->state != INIT_SERVICE_STATE_READY || bharat_runtime_now_ns(&now) != 0) return IDLE_MS;
    take_start_request(desktop, now);
    (void)take_events(&rt, BOOT_CLASS_ON_REQUEST);
    for (size_t i = 0; i < rt.manifest_count; ++i) {
        init_service_runtime_t *sr = &rt.services[rt.service_order[i]];
        if (sr->desc->boot_class == BOOT_CLASS_ON_REQUEST) serve_program(sr, now);
    }
    return SERVE_MS;
}
