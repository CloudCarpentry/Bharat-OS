#include "rt_services.h"
#include "rt_watchdog.h"
#include <bharat/uapi/bootstrap/rt_task.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <stddef.h>

/* A program that reports without a pause must not keep the supervisor from the others */
#define MAX_REPORTS_AT_ONCE 16U

#define NS_PER_MS 1000000ULL
#define CHECK_TICKS 5U
#define CHECK_LIMIT_NS (60000U * NS_PER_MS)

static void hear(rt_service_t *service) {
    uint32_t type = 0;
    for (uint32_t i = 0; i < MAX_REPORTS_AT_ONCE && rt_report(&service->program, 0, &type); ++i) {
        if (type == BH_BOOTSTRAP_EVENT_READY)
            bh_supervision_heartbeat(&service->supervision, rt_now_ns());
        else if (type == BH_BOOTSTRAP_EVENT_FAILED)
            bh_supervision_ended(&service->supervision, rt_now_ns());
    }
    if (!rt_is_running(&service->program))
        bh_supervision_ended(&service->supervision, rt_now_ns());
}

static bool act(rt_service_t *service, bh_supervision_action_t action) {
    switch (action) {
    case BH_SUPERVISE_START:
        service->has_program = rt_launch(service->role, 0U, &service->program);
        bh_supervision_started(&service->supervision, service->has_program, rt_now_ns());
        return true;
    case BH_SUPERVISE_SAFE_STATE:
        if (service->enter_safe_state) service->enter_safe_state();
        return true;
    case BH_SUPERVISE_END:
        /* A program that cannot be ended keeps what it has, so another one must not start */
        if (service->has_program && !rt_end(&service->program)) return false;
        service->has_program = false;
        return true;
    case BH_SUPERVISE_GIVE_UP:
        rt_log("RT_SUPERVISION: a program failed too often and stays off\n");
        return true;
    case BH_SUPERVISE_RESTART_MACHINE:
        return false;
    case BH_SUPERVISE_NOTHING:
        break;
    }
    return true;
}

bool rt_services_poll(rt_service_t *services, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) {
        rt_service_t *service = &services[i];
        if (service->has_program) hear(service);
        bh_supervision_action_t action;
        while ((action = bh_supervision_next(&service->supervision, rt_now_ns())) != BH_SUPERVISE_NOTHING) {
            if (!act(service, action)) return false;
        }
    }
    return true;
}

static uint32_t g_safe_states;

static void count_safe_state(void) { ++g_safe_states; }

bool rt_check_supervision(void) {
    static const bh_service_policy_t steady = {
        .service_class = BH_SERVICE_NON_CRITICAL, .escalation = BH_ESCALATE_STOP_SERVICE,
        .start_ns = 10000U * NS_PER_MS, .heartbeat_ns = 1000U * NS_PER_MS, .allowed_misses = 9U};
    static const bh_service_policy_t silent = {
        .service_class = BH_SERVICE_NON_CRITICAL, .escalation = BH_ESCALATE_STOP_SERVICE,
        .start_ns = 10000U * NS_PER_MS, .heartbeat_ns = 50U * NS_PER_MS, .allowed_misses = 3U,
        .max_restarts = 2U, .window_ns = CHECK_LIMIT_NS,
        .first_backoff_ns = 10U * NS_PER_MS, .max_backoff_ns = 40U * NS_PER_MS};
    static const bh_service_policy_t critical = {
        .service_class = BH_SERVICE_CRITICAL, .escalation = BH_ESCALATE_SAFE_STATE,
        .start_ns = 10000U * NS_PER_MS, .heartbeat_ns = 50U * NS_PER_MS, .allowed_misses = 3U,
        .max_restarts = 1U, .window_ns = CHECK_LIMIT_NS,
        .first_backoff_ns = 10U * NS_PER_MS, .max_backoff_ns = 10U * NS_PER_MS};
    rt_service_t services[] = {{.role = BH_RT_TASK_ROLE_HEARTBEAT},
                               {.role = BH_RT_TASK_ROLE_SILENT},
                               {.role = BH_RT_TASK_ROLE_INTRUDER, .enter_safe_state = count_safe_state}};
    const uint32_t count = sizeof(services) / sizeof(services[0]);
    if (!bh_supervision_init(&services[0].supervision, 0U, &steady) ||
        !bh_supervision_init(&services[1].supervision, 1U, &silent) ||
        !bh_supervision_init(&services[2].supervision, 2U, &critical)) return false;

    g_safe_states = 0U;
    const uint64_t start = rt_now_ns();
    while (services[1].supervision.state != BH_SERVICE_GIVEN_UP ||
           services[2].supervision.state != BH_SERVICE_GIVEN_UP) {
        if (!rt_services_poll(services, count) || rt_now_ns() - start > CHECK_LIMIT_NS) return false;
        rt_watchdog_kick();
        rt_sleep(CHECK_TICKS);
    }

    const bh_supervised_service_t *failed = &services[1].supervision;
    if (failed->last_failure != BH_SERVICE_FAILURE_SILENT || failed->failures != 3U) return false;
    char text[] = "RT_SUPERVISION: SILENT_PROGRAM_FOUND after 0000 ms\n";
    rt_log_number(text, rt_ns_to_ms(failed->silent_ns));
    rt_log("RT_SUPERVISION: RESTART_LIMIT\n");

    failed = &services[2].supervision;
    if (failed->last_failure != BH_SERVICE_FAILURE_ENDED || failed->failures != 2U ||
        g_safe_states != 2U) return false;
    rt_log("RT_SUPERVISION: SAFE_STATE\n");

    /* None of this touched the program that is well */
    return services[0].supervision.state == BH_SERVICE_RUNNING &&
           services[0].supervision.failures == 0U && rt_end(&services[0].program);
}
