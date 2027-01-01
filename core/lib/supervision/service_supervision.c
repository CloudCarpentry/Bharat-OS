#include <stddef.h>
#include <service_supervision.h>

/* Handed out in this order */
#define PENDING_SAFE_STATE (1U << 0)
#define PENDING_END (1U << 1)
#define PENDING_GIVE_UP (1U << 2)
#define PENDING_RESTART_MACHINE (1U << 3)

static uint64_t add(uint64_t a, uint64_t b) { return a > UINT64_MAX - b ? UINT64_MAX : a + b; }

bool bh_supervision_init(bh_supervised_service_t *service, uint32_t id,
                         const bh_service_policy_t *policy) {
    if (service == NULL || policy == NULL) return false;
    const bool critical = policy->service_class == BH_SERVICE_CRITICAL;
    if (policy->service_class != BH_SERVICE_CRITICAL &&
        policy->service_class != BH_SERVICE_NON_CRITICAL) return false;
    if (critical ? policy->escalation != BH_ESCALATE_SAFE_STATE &&
                       policy->escalation != BH_ESCALATE_RESTART_MACHINE
                 : policy->escalation != BH_ESCALATE_STOP_SERVICE) return false;
    if (policy->start_ns == 0U || policy->heartbeat_ns == 0U ||
        policy->max_restarts > BH_SUPERVISION_MAX_RESTARTS ||
        (policy->max_restarts != 0U && policy->window_ns == 0U) ||
        policy->first_backoff_ns > policy->max_backoff_ns) return false;
    *service = (bh_supervised_service_t){.policy = *policy, .state = BH_SERVICE_WAITING};
    service->beat.task_id = id;
    return true;
}

static void forget_old_restarts(bh_supervised_service_t *service, uint64_t now_ns) {
    uint32_t kept = 0;
    for (uint32_t i = 0; i < service->restart_count; ++i) {
        const uint64_t at = service->restarts_ns[i];
        if (now_ns < at || now_ns - at < service->policy.window_ns) service->restarts_ns[kept++] = at;
    }
    service->restart_count = kept;
}

static void fail(bh_supervised_service_t *service, bh_service_failure_t failure, uint64_t now_ns) {
    const bh_service_policy_t *policy = &service->policy;
    service->last_failure = failure;
    if (service->failures != UINT32_MAX) ++service->failures;
    service->pending |= PENDING_END;
    if (policy->service_class == BH_SERVICE_CRITICAL) service->pending |= PENDING_SAFE_STATE;

    forget_old_restarts(service, now_ns);
    if (service->restart_count >= policy->max_restarts) {
        service->state = BH_SERVICE_GIVEN_UP;
        service->pending |= policy->escalation == BH_ESCALATE_RESTART_MACHINE
                                ? PENDING_RESTART_MACHINE : PENDING_GIVE_UP;
        return;
    }
    uint64_t wait = policy->first_backoff_ns;
    for (uint32_t i = 0; i < service->restart_count && wait < policy->max_backoff_ns; ++i)
        wait = add(wait, wait);
    if (wait > policy->max_backoff_ns) wait = policy->max_backoff_ns;
    service->restarts_ns[service->restart_count++] = now_ns;
    service->since_ns = add(now_ns, wait);
    service->state = BH_SERVICE_WAITING;
}

void bh_supervision_started(bh_supervised_service_t *service, bool started, uint64_t now_ns) {
    if (service == NULL) return;
    if (service->state != BH_SERVICE_WAITING) return;
    if (!started) {
        fail(service, BH_SERVICE_FAILURE_NOT_READY, now_ns);
        return;
    }
    service->state = BH_SERVICE_STARTING;
    service->since_ns = now_ns;
}

void bh_supervision_heartbeat(bh_supervised_service_t *service, uint64_t now_ns) {
    if (service == NULL) return;
    if (service->state == BH_SERVICE_STARTING) {
        bh_heartbeat_start(&service->beat, service->beat.task_id, service->policy.heartbeat_ns, now_ns);
        service->state = BH_SERVICE_RUNNING;
    } else if (service->state == BH_SERVICE_RUNNING) {
        bh_heartbeat_seen(&service->beat, now_ns);
    }
    /* Otherwise it comes from a program that was already given up */
}

void bh_supervision_ended(bh_supervised_service_t *service, uint64_t now_ns) {
    if (service == NULL) return;
    if (service->state == BH_SERVICE_STARTING || service->state == BH_SERVICE_RUNNING)
        fail(service, BH_SERVICE_FAILURE_ENDED, now_ns);
}

static void notice_silence(bh_supervised_service_t *service, uint64_t now_ns) {
    if (service->state == BH_SERVICE_STARTING) {
        if (now_ns > service->since_ns && now_ns - service->since_ns > service->policy.start_ns)
            fail(service, BH_SERVICE_FAILURE_NOT_READY, now_ns);
    } else if (service->state == BH_SERVICE_RUNNING &&
               bh_heartbeat_check(&service->beat, service->policy.allowed_misses, now_ns) ==
                   BH_WATCHDOG_EXPIRED) {
        service->silent_ns = now_ns - service->beat.last_seen_ns;
        fail(service, BH_SERVICE_FAILURE_SILENT, now_ns);
    }
}

bh_supervision_action_t bh_supervision_next(bh_supervised_service_t *service, uint64_t now_ns) {
    if (service == NULL) return BH_SUPERVISE_NOTHING;
    static const bh_supervision_action_t actions[] = {
        BH_SUPERVISE_SAFE_STATE, BH_SUPERVISE_END, BH_SUPERVISE_GIVE_UP, BH_SUPERVISE_RESTART_MACHINE};
    notice_silence(service, now_ns);
    for (uint32_t i = 0; i < sizeof(actions) / sizeof(actions[0]); ++i) {
        if ((service->pending & (1U << i)) != 0U) {
            service->pending &= ~(1U << i);
            return actions[i];
        }
    }
    return service->state == BH_SERVICE_WAITING && now_ns >= service->since_ns
               ? BH_SUPERVISE_START : BH_SUPERVISE_NOTHING;
}
