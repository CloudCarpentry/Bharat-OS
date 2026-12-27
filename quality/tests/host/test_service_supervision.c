/* Heartbeats, and what follows when a service ends or goes silent */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <service_supervision.h>
#include "trace/bh_fast_trace.h"

#define MS 1000000ULL

static const bh_service_policy_t g_plain = {
    .service_class = BH_SERVICE_NON_CRITICAL, .escalation = BH_ESCALATE_STOP_SERVICE,
    .start_ns = 100 * MS, .heartbeat_ns = 10 * MS, .allowed_misses = 2, .max_restarts = 3,
    .window_ns = 1000 * MS, .first_backoff_ns = 5 * MS, .max_backoff_ns = 15 * MS};

static bh_supervised_service_t g_service;

static void expect(uint64_t now, bh_supervision_action_t action) {
    assert(bh_supervision_next(&g_service, now) == action);
}

static void start(uint64_t now) {
    expect(now, BH_SUPERVISE_START);
    bh_supervision_started(&g_service, true, now);
    expect(now, BH_SUPERVISE_NOTHING);
}

static bh_service_policy_t critical(bh_escalation_t escalation, uint32_t max_restarts) {
    bh_service_policy_t policy = g_plain;
    policy.service_class = BH_SERVICE_CRITICAL;
    policy.escalation = escalation;
    policy.max_restarts = max_restarts;
    return policy;
}

static void test_heartbeat(void) {
    bh_watchdog_heartbeat_t beat;
    bh_heartbeat_start(&beat, 7U, 10U, 1000U);
    assert(beat.task_id == 7U);
    assert(bh_heartbeat_check(&beat, 2U, 1000U) == BH_WATCHDOG_OK);
    assert(bh_heartbeat_check(&beat, 2U, 1010U) == BH_WATCHDOG_OK);
    assert(bh_heartbeat_check(&beat, 2U, 1011U) == BH_WATCHDOG_LATE);
    assert(bh_heartbeat_check(&beat, 2U, 1021U) == BH_WATCHDOG_MISSED);
    assert(bh_heartbeat_check(&beat, 2U, 1030U) == BH_WATCHDOG_MISSED && beat.missed_count == 2U);
    assert(bh_heartbeat_check(&beat, 2U, 1031U) == BH_WATCHDOG_EXPIRED && beat.missed_count == 3U);
    bh_heartbeat_seen(&beat, 1031U);
    assert(bh_heartbeat_check(&beat, 2U, 1041U) == BH_WATCHDOG_OK && beat.missed_count == 0U);
    /* An earlier time is no silence, and does not take a report back */
    assert(bh_heartbeat_check(&beat, 0U, 5U) == BH_WATCHDOG_OK);
    bh_heartbeat_seen(&beat, 5U);
    assert(beat.last_seen_ns == 1031U);
    assert(bh_heartbeat_check(&beat, 0U, 1042U) == BH_WATCHDOG_EXPIRED);
    assert(bh_heartbeat_check(&beat, 0U, UINT64_MAX) == BH_WATCHDOG_EXPIRED);
    assert(beat.missed_count == 1U);
    beat.period_ns = 0U;
    assert(bh_heartbeat_check(&beat, 9U, 0U) == BH_WATCHDOG_EXPIRED);
}

static void test_policy_must_make_sense(void) {
    bh_service_policy_t policy = g_plain;
    assert(bh_supervision_init(&g_service, 1U, &policy));
    policy.escalation = BH_ESCALATE_SAFE_STATE;
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy = critical(BH_ESCALATE_STOP_SERVICE, 1U);
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy.service_class = (bh_service_class_t)2;
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy = critical((bh_escalation_t)3, 1U);
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy = g_plain, policy.heartbeat_ns = 0U;
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy = g_plain, policy.start_ns = 0U;
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy = g_plain, policy.window_ns = 0U;
    assert(!bh_supervision_init(&g_service, 1U, &policy)); /* that would restart for ever */
    policy.max_restarts = 0U;
    assert(bh_supervision_init(&g_service, 1U, &policy));
    policy = g_plain, policy.max_restarts = BH_SUPERVISION_MAX_RESTARTS + 1U;
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy = g_plain, policy.first_backoff_ns = 16 * MS;
    assert(!bh_supervision_init(&g_service, 1U, &policy));
}

static void test_silent_service_restarts_until_the_limit(void) {
    assert(bh_supervision_init(&g_service, 1U, &g_plain));
    uint64_t now = 0;
    const uint64_t waits[] = {5 * MS, 10 * MS, 15 * MS};
    for (uint32_t i = 0; i < 4U; ++i) {
        start(now);
        for (uint32_t beat = 0; beat < 5U; ++beat) {
            bh_supervision_heartbeat(&g_service, now);
            now += 10 * MS;
            expect(now, BH_SUPERVISE_NOTHING);
        }
        now += 20 * MS; /* the last report is three periods old */
        expect(now, BH_SUPERVISE_NOTHING);
        ++now;
        expect(now, BH_SUPERVISE_END);
        assert(g_service.last_failure == BH_SERVICE_FAILURE_SILENT);
        assert(g_service.silent_ns == 30 * MS + 1U && g_service.failures == i + 1U);
        /* Reports that were still on the way do not bring it back */
        bh_supervision_heartbeat(&g_service, now);
        bh_supervision_ended(&g_service, now);
        assert(g_service.failures == i + 1U);
        if (i == 3U) break;
        expect(now + waits[i] - 1U, BH_SUPERVISE_NOTHING);
        now += waits[i];
    }
    expect(now, BH_SUPERVISE_GIVE_UP);
    expect(now, BH_SUPERVISE_NOTHING);
    expect(UINT64_MAX, BH_SUPERVISE_NOTHING);
    assert(g_service.state == BH_SERVICE_GIVEN_UP);
}

static void test_old_restarts_do_not_count(void) {
    assert(bh_supervision_init(&g_service, 1U, &g_plain));
    uint64_t now = 0;
    for (uint32_t i = 0; i < 20U; ++i) {
        start(now);
        bh_supervision_heartbeat(&g_service, now);
        bh_supervision_ended(&g_service, now);
        assert(g_service.last_failure == BH_SERVICE_FAILURE_ENDED);
        expect(now, BH_SUPERVISE_END);
        now += 400 * MS; /* at most three failures in a second */
    }
    assert(g_service.state == BH_SERVICE_WAITING && g_service.failures == 20U);
}

static void test_start_that_fails_counts(void) {
    bh_service_policy_t policy = g_plain;
    policy.max_restarts = 1U;
    assert(bh_supervision_init(&g_service, 1U, &policy));
    expect(0U, BH_SUPERVISE_START);
    bh_supervision_started(&g_service, false, 0U);
    assert(g_service.last_failure == BH_SERVICE_FAILURE_NOT_READY);
    expect(0U, BH_SUPERVISE_END);
    start(5 * MS);
    expect(105 * MS, BH_SUPERVISE_NOTHING);
    expect(105 * MS + 1U, BH_SUPERVISE_END); /* it never reported */
    expect(105 * MS + 1U, BH_SUPERVISE_GIVE_UP);
}

static void test_critical_service_asks_for_the_safe_state_first(void) {
    const bh_service_policy_t policy = critical(BH_ESCALATE_SAFE_STATE, 1U);
    assert(bh_supervision_init(&g_service, 1U, &policy));
    start(0U);
    bh_supervision_heartbeat(&g_service, 0U);
    bh_supervision_ended(&g_service, MS);
    expect(MS, BH_SUPERVISE_SAFE_STATE);
    expect(MS, BH_SUPERVISE_END);
    expect(MS, BH_SUPERVISE_NOTHING);
    start(6 * MS);
    bh_supervision_ended(&g_service, 6 * MS);
    expect(6 * MS, BH_SUPERVISE_SAFE_STATE);
    expect(6 * MS, BH_SUPERVISE_END);
    expect(6 * MS, BH_SUPERVISE_GIVE_UP);
    expect(60 * MS, BH_SUPERVISE_NOTHING);
}

static void test_critical_service_can_restart_the_machine(void) {
    const bh_service_policy_t policy = critical(BH_ESCALATE_RESTART_MACHINE, 0U);
    assert(bh_supervision_init(&g_service, 1U, &policy));
    start(0U);
    bh_supervision_ended(&g_service, 0U);
    expect(0U, BH_SUPERVISE_SAFE_STATE);
    expect(0U, BH_SUPERVISE_END);
    expect(0U, BH_SUPERVISE_RESTART_MACHINE);
    expect(0U, BH_SUPERVISE_NOTHING);
}

/* The interface of the automotive tasks uses the same heartbeats */
void bh_watchdog_init(void);
int bh_watchdog_register(uint32_t task_id, uint64_t period_ns, uint64_t current_ns);
void bh_watchdog_heartbeat(uint32_t task_id, uint64_t current_ns);
bh_watchdog_status_t bh_watchdog_check(uint64_t current_ns);
void bh_fast_trace_emit(uint32_t event, uint64_t a, uint64_t b, uint64_t c) {
    (void)event, (void)a, (void)b, (void)c;
}

static void test_automotive_tasks(void) {
    bh_watchdog_init();
    assert(bh_watchdog_register(1U, 100U, 5000U) == 0);
    assert(bh_watchdog_register(1U, 100U, 5000U) < 0 && bh_watchdog_register(2U, 0U, 5000U) < 0);
    assert(bh_watchdog_register(2U, 1000U, 5000U) == 1);
    assert(bh_watchdog_check(5100U) == BH_WATCHDOG_OK); /* counted from the registration */
    assert(bh_watchdog_check(5150U) == BH_WATCHDOG_LATE);
    /* A later task that is less late does not hide the first one */
    bh_watchdog_heartbeat(1U, 5200U);
    assert(bh_watchdog_check(6100U) == BH_WATCHDOG_EXPIRED);
    bh_watchdog_heartbeat(1U, 6100U);
    assert(bh_watchdog_check(6100U) == BH_WATCHDOG_LATE);
    for (uint32_t id = 3U; id <= 8U; ++id) assert(bh_watchdog_register(id, 1U, 0U) >= 0);
    assert(bh_watchdog_register(9U, 1U, 0U) < 0);
}

int main(void) {
    test_heartbeat();
    test_policy_must_make_sense();
    test_silent_service_restarts_until_the_limit();
    test_old_restarts_do_not_count();
    test_start_that_fails_counts();
    test_critical_service_asks_for_the_safe_state_first();
    test_critical_service_can_restart_the_machine();
    test_automotive_tasks();
    puts("Services are watched, restarted and given up as their policy says");
    return 0;
}
