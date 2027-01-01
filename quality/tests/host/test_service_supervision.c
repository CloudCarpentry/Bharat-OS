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

/* -------------------------------------------------------------------------
 * BH-SAFE-P0-002A regression tests: bounded heartbeat arithmetic, timestamp
 * integrity, policy validation, lifecycle ordering and deterministic fault
 * injection against an independent reference calculation.
 * ------------------------------------------------------------------------- */

static uint64_t g_rng_state;

static uint64_t rng_next(void) {
    uint64_t x = g_rng_state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    g_rng_state = x;
    return x;
}

/* Independent reference for heartbeat expiration. Uses 128-bit arithmetic so
 * that it contains no saturation shortcuts of its own. */
static bh_watchdog_status_t ref_heartbeat_check(const bh_watchdog_heartbeat_t *beat,
                                                uint32_t allowed_misses, uint64_t now_ns,
                                                uint32_t *missed_out) {
    if (beat->period_ns == 0U) return BH_WATCHDOG_EXPIRED;
    if (now_ns <= beat->last_seen_ns) {
        *missed_out = beat->missed_count;
        return BH_WATCHDOG_OK;
    }
    const unsigned __int128 rest = (unsigned __int128)(now_ns - beat->last_seen_ns);
    const unsigned __int128 limit =
        ((unsigned __int128)allowed_misses + 1U) * (unsigned __int128)beat->period_ns;
    if (rest > limit) {
        *missed_out = allowed_misses == UINT32_MAX ? UINT32_MAX : allowed_misses + 1U;
        return BH_WATCHDOG_EXPIRED;
    }
    const uint64_t missed = (uint64_t)((rest - 1U) / (unsigned __int128)beat->period_ns);
    *missed_out = (uint32_t)missed;
    if (missed == 0U) return BH_WATCHDOG_OK;
    return missed == 1U ? BH_WATCHDOG_LATE : BH_WATCHDOG_MISSED;
}

static void test_heartbeat_extremes_and_timestamps(void) {
    bh_watchdog_heartbeat_t beat;

    /* UINT32_MAX allowed misses: the true miss count past representability
     * must still expire, and the diagnostic count saturates. */
    bh_heartbeat_start(&beat, 3U, 1U, 0U);
    assert(bh_heartbeat_check(&beat, UINT32_MAX, (uint64_t)UINT32_MAX) == BH_WATCHDOG_MISSED);
    assert(beat.missed_count == UINT32_MAX - 1U);
    assert(bh_heartbeat_check(&beat, UINT32_MAX, (uint64_t)UINT32_MAX + 1U) == BH_WATCHDOG_MISSED);
    assert(beat.missed_count == UINT32_MAX);
    assert(bh_heartbeat_check(&beat, UINT32_MAX, (uint64_t)UINT32_MAX + 2U) == BH_WATCHDOG_EXPIRED);
    assert(beat.missed_count == UINT32_MAX);

    /* Extremely large elapsed duration with a tiny period. */
    bh_heartbeat_start(&beat, 3U, 1U, 0U);
    assert(bh_heartbeat_check(&beat, 2U, UINT64_MAX) == BH_WATCHDOG_EXPIRED);
    assert(beat.missed_count == 3U);

    /* Deadline arithmetic at and below UINT64_MAX. */
    bh_heartbeat_start(&beat, 3U, UINT64_MAX, 0U);
    assert(bh_heartbeat_check(&beat, 0U, UINT64_MAX) == BH_WATCHDOG_OK);
    assert(beat.missed_count == 0U);
    bh_heartbeat_start(&beat, 3U, UINT64_MAX - 1U, 0U);
    assert(bh_heartbeat_check(&beat, 0U, UINT64_MAX) == BH_WATCHDOG_EXPIRED);
    assert(beat.missed_count == 1U);
    bh_heartbeat_start(&beat, 3U, 4U, UINT64_MAX - 5U);
    assert(bh_heartbeat_check(&beat, 1U, UINT64_MAX) == BH_WATCHDOG_LATE);
    assert(beat.missed_count == 1U);
    assert(bh_heartbeat_check(&beat, 0U, UINT64_MAX) == BH_WATCHDOG_EXPIRED);

    /* Duplicate and regressing reports do not extend the deadline or clear
     * diagnostics; a newer report after expiry is accepted. */
    bh_heartbeat_start(&beat, 4U, 10U, 1000U);
    bh_heartbeat_seen(&beat, 1030U);
    assert(beat.last_seen_ns == 1030U && beat.missed_count == 0U);
    assert(bh_heartbeat_check(&beat, 2U, 1061U) == BH_WATCHDOG_EXPIRED);
    assert(beat.missed_count == 3U);
    bh_heartbeat_seen(&beat, 1030U); /* duplicate timestamp */
    assert(beat.last_seen_ns == 1030U && beat.missed_count == 3U);
    assert(bh_heartbeat_check(&beat, 2U, 1061U) == BH_WATCHDOG_EXPIRED);
    assert(beat.missed_count == 3U);
    bh_heartbeat_seen(&beat, 1000U); /* older than the last report */
    assert(beat.last_seen_ns == 1030U && beat.missed_count == 3U);
    assert(bh_heartbeat_check(&beat, 2U, 1061U) == BH_WATCHDOG_EXPIRED);
    assert(beat.missed_count == 3U);
    bh_heartbeat_seen(&beat, 1062U); /* valid report after expiry */
    assert(beat.last_seen_ns == 1062U && beat.missed_count == 0U);
    assert(bh_heartbeat_check(&beat, 2U, 1062U) == BH_WATCHDOG_OK);
    assert(beat.missed_count == 0U);

    /* Zero period keeps its fail-closed behavior and does not update count. */
    bh_heartbeat_start(&beat, 5U, 0U, 100U);
    beat.missed_count = 7U;
    assert(bh_heartbeat_check(&beat, 9U, 200U) == BH_WATCHDOG_EXPIRED);
    assert(beat.missed_count == 7U);

    /* Null guards for the public heartbeat helpers. */
    bh_heartbeat_start(NULL, 1U, 1U, 1U);
    bh_heartbeat_seen(NULL, 1U);
    assert(bh_heartbeat_check(NULL, 0U, 1U) == BH_WATCHDOG_EXPIRED);
}

static void test_heartbeat_seeded_reference(void) {
    static const uint64_t special[] = {0U,        1U,        2U,        10U,
                                       UINT32_MAX, UINT64_MAX - 1U, UINT64_MAX};
    g_rng_state = 0x9E3779B97F4A7C15ULL;
    uint32_t operations = 0;
    for (uint32_t i = 0; i < 100000U; ++i) {
        uint64_t period = (rng_next() & 7U) == 0U ? special[rng_next() % 7U] : rng_next();
        uint64_t last = (rng_next() & 7U) == 0U ? UINT64_MAX - (rng_next() % 64U) : rng_next();
        uint64_t now;
        if ((rng_next() & 3U) == 0U) {
            now = last; /* duplicate query time */
        } else if ((rng_next() & 3U) == 0U) {
            now = last > 16U ? last - (rng_next() % 16U) : 0U; /* regressing query */
        } else {
            const uint64_t delta = (rng_next() & 3U) == 0U ? rng_next() : (rng_next() % 1000U);
            now = delta > UINT64_MAX - last ? UINT64_MAX : last + delta;
        }
        uint32_t allowed = (rng_next() & 7U) == 0U ? UINT32_MAX : (uint32_t)(rng_next() % 12U);
        bh_watchdog_heartbeat_t beat = {.task_id = 1U,
                                        .period_ns = period,
                                        .last_seen_ns = last,
                                        .missed_count = (uint32_t)(rng_next() % 8U)};
        const uint32_t original_missed = beat.missed_count;
        uint32_t expected_missed = 0U;
        const bh_watchdog_status_t expected =
            ref_heartbeat_check(&beat, allowed, now, &expected_missed);
        const bh_watchdog_status_t actual = bh_heartbeat_check(&beat, allowed, now);
        assert(actual == expected);
        if (period == 0U) {
            assert(beat.missed_count == original_missed);
        } else {
            assert(beat.missed_count == expected_missed);
        }
        ++operations;
    }
    assert(operations == 100000U);
}

static void test_policy_validation_hardened(void) {
    bh_service_policy_t policy = g_plain;

    /* Null arguments fail closed. */
    assert(!bh_supervision_init(NULL, 1U, &policy));
    assert(!bh_supervision_init(&g_service, 1U, NULL));
    assert(!bh_supervision_init(NULL, 1U, NULL));

    policy = g_plain, policy.service_class = (bh_service_class_t)-1;
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy = g_plain, policy.service_class = (bh_service_class_t)3;
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy = g_plain, policy.escalation = (bh_escalation_t)-1;
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy = critical(BH_ESCALATE_STOP_SERVICE, 1U);
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy = critical(BH_ESCALATE_SAFE_STATE, 1U);
    assert(bh_supervision_init(&g_service, 1U, &policy));
    policy = critical(BH_ESCALATE_RESTART_MACHINE, 1U);
    assert(bh_supervision_init(&g_service, 1U, &policy));
    policy = g_plain, policy.escalation = BH_ESCALATE_RESTART_MACHINE;
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy = g_plain, policy.start_ns = 0U;
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy = g_plain, policy.heartbeat_ns = 0U;
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy = g_plain, policy.max_restarts = BH_SUPERVISION_MAX_RESTARTS + 1U;
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy = g_plain, policy.max_restarts = UINT32_MAX;
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy = g_plain, policy.max_restarts = 1U, policy.window_ns = 0U;
    assert(!bh_supervision_init(&g_service, 1U, &policy));

    /* Zero window is accepted only when no restart is allowed (compatibility). */
    policy = g_plain, policy.max_restarts = 0U, policy.window_ns = 0U;
    assert(bh_supervision_init(&g_service, 1U, &policy));

    /* Backoff bounds, including extreme values. */
    policy = g_plain, policy.first_backoff_ns = policy.max_backoff_ns + 1U;
    assert(!bh_supervision_init(&g_service, 1U, &policy));
    policy = g_plain, policy.first_backoff_ns = policy.max_backoff_ns;
    assert(bh_supervision_init(&g_service, 1U, &policy));
    policy = g_plain, policy.first_backoff_ns = UINT64_MAX, policy.max_backoff_ns = UINT64_MAX;
    assert(bh_supervision_init(&g_service, 1U, &policy));
    policy = g_plain, policy.first_backoff_ns = 0U, policy.max_backoff_ns = 0U;
    assert(bh_supervision_init(&g_service, 1U, &policy));

    /* Public helpers accept null without changing state. */
    bh_supervision_started(NULL, true, 0U);
    bh_supervision_heartbeat(NULL, 0U);
    bh_supervision_ended(NULL, 0U);
    assert(bh_supervision_next(NULL, 0U) == BH_SUPERVISE_NOTHING);
}

static void test_failed_startup_and_stale_reports(void) {
    bh_service_policy_t policy = g_plain;
    policy.max_restarts = 1U;
    bh_supervised_service_t service;
    assert(bh_supervision_init(&service, 10U, &policy));
    assert(bh_supervision_next(&service, 0U) == BH_SUPERVISE_START);
    bh_supervision_started(&service, false, 0U);
    assert(service.last_failure == BH_SERVICE_FAILURE_NOT_READY);
    assert(service.state == BH_SERVICE_WAITING && service.failures == 1U);
    assert(bh_supervision_next(&service, 0U) == BH_SUPERVISE_END);
    /* Duplicate termination and stale reports while waiting are ignored. */
    bh_supervision_ended(&service, 0U);
    bh_supervision_heartbeat(&service, 0U);
    assert(service.state == BH_SERVICE_WAITING && service.failures == 1U);
    assert(service.beat.last_seen_ns == 0U);
    assert(bh_supervision_next(&service, 5 * MS) == BH_SUPERVISE_START);
    bh_supervision_started(&service, true, 5 * MS);
    assert(service.state == BH_SERVICE_STARTING);
    assert(bh_supervision_next(&service, 105 * MS) == BH_SUPERVISE_NOTHING);
    assert(bh_supervision_next(&service, 105 * MS + 1U) == BH_SUPERVISE_END);
    assert(service.last_failure == BH_SERVICE_FAILURE_NOT_READY);
    assert(service.state == BH_SERVICE_GIVEN_UP);
    assert(bh_supervision_next(&service, 105 * MS + 1U) == BH_SUPERVISE_GIVE_UP);
    bh_supervision_heartbeat(&service, 200 * MS);
    bh_supervision_ended(&service, 200 * MS);
    assert(service.failures == 2U && service.state == BH_SERVICE_GIVEN_UP);

    /* Duplicate or regressing reports in RUNNING do not clear diagnostics or
     * move the deadline; a late report after failure does nothing. */
    assert(bh_supervision_init(&service, 11U, &g_plain));
    assert(bh_supervision_next(&service, 0U) == BH_SUPERVISE_START);
    bh_supervision_started(&service, true, 0U);
    bh_supervision_heartbeat(&service, 10 * MS);
    assert(service.state == BH_SERVICE_RUNNING);
    assert(bh_supervision_next(&service, 35 * MS) == BH_SUPERVISE_NOTHING);
    assert(service.beat.missed_count == 2U && service.beat.last_seen_ns == 10 * MS);
    bh_supervision_heartbeat(&service, 10 * MS); /* duplicate */
    bh_supervision_heartbeat(&service, 5 * MS);  /* older */
    assert(service.beat.missed_count == 2U && service.beat.last_seen_ns == 10 * MS);
    assert(bh_supervision_next(&service, 41 * MS) == BH_SUPERVISE_END);
    assert(service.last_failure == BH_SERVICE_FAILURE_SILENT);
    assert(service.silent_ns == 31 * MS && service.failures == 1U);
    assert(service.state == BH_SERVICE_WAITING);
    bh_supervision_heartbeat(&service, 41 * MS); /* late after failure */
    bh_supervision_ended(&service, 41 * MS);     /* duplicate termination */
    assert(service.failures == 1U && service.state == BH_SERVICE_WAITING);
    assert(bh_supervision_next(&service, 46 * MS) == BH_SUPERVISE_START);
    bh_supervision_started(&service, true, 46 * MS);
    bh_supervision_heartbeat(&service, 46 * MS);
    assert(service.state == BH_SERVICE_RUNNING && service.beat.missed_count == 0U);
    assert(bh_supervision_next(&service, 46 * MS) == BH_SUPERVISE_NOTHING);

    /* Saturated backoff deadline near UINT64_MAX does not wrap to a start. */
    policy = g_plain;
    assert(bh_supervision_init(&service, 12U, &policy));
    const uint64_t late = UINT64_MAX - MS;
    assert(bh_supervision_next(&service, late) == BH_SUPERVISE_START);
    bh_supervision_started(&service, true, late);
    bh_supervision_heartbeat(&service, late);
    bh_supervision_ended(&service, late);
    assert(bh_supervision_next(&service, late) == BH_SUPERVISE_END);
    assert(service.state == BH_SERVICE_WAITING && service.since_ns == UINT64_MAX);
    assert(bh_supervision_next(&service, UINT64_MAX - 1U) == BH_SUPERVISE_NOTHING);
    assert(bh_supervision_next(&service, UINT64_MAX) == BH_SUPERVISE_START);
}

static void test_critical_safe_state_order_and_exhaustion(void) {
    bh_service_policy_t policy = critical(BH_ESCALATE_SAFE_STATE, 2U);
    bh_supervised_service_t service;
    assert(bh_supervision_init(&service, 20U, &policy));

    assert(bh_supervision_next(&service, 0U) == BH_SUPERVISE_START);
    bh_supervision_started(&service, true, 0U);
    bh_supervision_heartbeat(&service, 0U);
    bh_supervision_ended(&service, 1 * MS);
    assert(bh_supervision_next(&service, 1 * MS) == BH_SUPERVISE_SAFE_STATE);
    assert(bh_supervision_next(&service, 1 * MS) == BH_SUPERVISE_END);
    assert(bh_supervision_next(&service, 1 * MS) == BH_SUPERVISE_NOTHING);

    assert(bh_supervision_next(&service, 6 * MS) == BH_SUPERVISE_START);
    bh_supervision_started(&service, true, 6 * MS);
    bh_supervision_heartbeat(&service, 6 * MS);
    bh_supervision_ended(&service, 7 * MS);
    assert(bh_supervision_next(&service, 7 * MS) == BH_SUPERVISE_SAFE_STATE);
    assert(bh_supervision_next(&service, 7 * MS) == BH_SUPERVISE_END);
    assert(service.state == BH_SERVICE_WAITING && service.restart_count == 2U);

    assert(bh_supervision_next(&service, 16 * MS) == BH_SUPERVISE_NOTHING);
    assert(bh_supervision_next(&service, 17 * MS) == BH_SUPERVISE_START);
    bh_supervision_started(&service, true, 17 * MS);
    bh_supervision_heartbeat(&service, 17 * MS);
    bh_supervision_ended(&service, 18 * MS);
    assert(bh_supervision_next(&service, 18 * MS) == BH_SUPERVISE_SAFE_STATE);
    assert(bh_supervision_next(&service, 18 * MS) == BH_SUPERVISE_END);
    assert(bh_supervision_next(&service, 18 * MS) == BH_SUPERVISE_GIVE_UP);
    assert(bh_supervision_next(&service, 18 * MS) == BH_SUPERVISE_NOTHING);
    assert(service.state == BH_SERVICE_GIVEN_UP && service.failures == 3U);
    assert(service.restart_count == 2U);

    policy = critical(BH_ESCALATE_RESTART_MACHINE, 0U);
    assert(bh_supervision_init(&service, 21U, &policy));
    assert(bh_supervision_next(&service, 0U) == BH_SUPERVISE_START);
    bh_supervision_started(&service, true, 0U);
    bh_supervision_ended(&service, 0U);
    assert(bh_supervision_next(&service, 0U) == BH_SUPERVISE_SAFE_STATE);
    assert(bh_supervision_next(&service, 0U) == BH_SUPERVISE_END);
    assert(bh_supervision_next(&service, 0U) == BH_SUPERVISE_RESTART_MACHINE);
    assert(bh_supervision_next(&service, 0U) == BH_SUPERVISE_NOTHING);
}

static void test_restart_window_occupancy_and_exhaustion(void) {
    bh_service_policy_t policy = g_plain;
    policy.max_restarts = BH_SUPERVISION_MAX_RESTARTS;
    policy.window_ns = 1000 * MS;
    policy.first_backoff_ns = 0U;
    policy.max_backoff_ns = 0U;
    bh_supervised_service_t service;
    assert(bh_supervision_init(&service, 30U, &policy));
    const uint64_t now = 1000 * MS;
    for (uint32_t i = 0; i < BH_SUPERVISION_MAX_RESTARTS; ++i) {
        assert(bh_supervision_next(&service, now) == BH_SUPERVISE_START);
        bh_supervision_started(&service, true, now);
        bh_supervision_ended(&service, now);
        assert(bh_supervision_next(&service, now) == BH_SUPERVISE_END);
        assert(service.state == BH_SERVICE_WAITING);
        assert(service.restart_count == i + 1U && service.failures == i + 1U);
    }
    assert(service.restart_count == BH_SUPERVISION_MAX_RESTARTS);
    assert(bh_supervision_next(&service, now) == BH_SUPERVISE_START);
    bh_supervision_started(&service, true, now);
    bh_supervision_ended(&service, now);
    assert(bh_supervision_next(&service, now) == BH_SUPERVISE_END);
    assert(bh_supervision_next(&service, now) == BH_SUPERVISE_GIVE_UP);
    assert(service.state == BH_SERVICE_GIVEN_UP);
    assert(service.restart_count == BH_SUPERVISION_MAX_RESTARTS && service.failures == 9U);
    assert(bh_supervision_next(&service, now) == BH_SUPERVISE_NOTHING);

    /* A restart at exactly window_ns old no longer counts. */
    policy = g_plain;
    policy.max_restarts = 1U;
    policy.window_ns = 100 * MS;
    policy.first_backoff_ns = 0U;
    policy.max_backoff_ns = 0U;
    assert(bh_supervision_init(&service, 31U, &policy));
    assert(bh_supervision_next(&service, 0U) == BH_SUPERVISE_START);
    bh_supervision_started(&service, true, 0U);
    bh_supervision_ended(&service, 0U);
    assert(bh_supervision_next(&service, 0U) == BH_SUPERVISE_END);
    assert(service.restart_count == 1U && service.state == BH_SERVICE_WAITING);
    assert(bh_supervision_next(&service, 100 * MS) == BH_SUPERVISE_START);
    bh_supervision_started(&service, true, 100 * MS);
    bh_supervision_ended(&service, 100 * MS);
    assert(bh_supervision_next(&service, 100 * MS) == BH_SUPERVISE_END);
    assert(service.state == BH_SERVICE_WAITING && service.restart_count == 1U);
    assert(service.restarts_ns[0] == 100 * MS && service.failures == 2U);
    assert(bh_supervision_next(&service, 100 * MS) == BH_SUPERVISE_START);
    bh_supervision_started(&service, true, 100 * MS);
    bh_supervision_ended(&service, 100 * MS);
    assert(bh_supervision_next(&service, 100 * MS) == BH_SUPERVISE_END);
    assert(bh_supervision_next(&service, 100 * MS) == BH_SUPERVISE_GIVE_UP);
    assert(service.state == BH_SERVICE_GIVEN_UP && service.failures == 3U);
}

static void test_multiple_independent_services(void) {
    bh_supervised_service_t a, b, c;
    bh_service_policy_t critical_policy = critical(BH_ESCALATE_SAFE_STATE, 2U);
    assert(bh_supervision_init(&a, 40U, &g_plain));
    assert(bh_supervision_init(&b, 41U, &g_plain));
    assert(bh_supervision_init(&c, 42U, &critical_policy));

    assert(bh_supervision_next(&a, 0U) == BH_SUPERVISE_START);
    assert(bh_supervision_next(&b, 0U) == BH_SUPERVISE_START);
    assert(bh_supervision_next(&c, 0U) == BH_SUPERVISE_START);
    bh_supervision_started(&a, true, 0U);
    bh_supervision_started(&b, true, 0U);
    bh_supervision_started(&c, true, 0U);
    bh_supervision_heartbeat(&a, 0U);
    bh_supervision_heartbeat(&b, 0U);
    bh_supervision_heartbeat(&c, 0U);

    bh_supervision_ended(&c, 10 * MS);
    assert(bh_supervision_next(&c, 10 * MS) == BH_SUPERVISE_SAFE_STATE);
    assert(bh_supervision_next(&c, 10 * MS) == BH_SUPERVISE_END);
    for (uint64_t t = 10 * MS; t <= 40 * MS; t += 10 * MS)
        bh_supervision_heartbeat(&b, t);
    assert(bh_supervision_next(&b, 40 * MS) == BH_SUPERVISE_NOTHING);
    assert(a.state == BH_SERVICE_RUNNING && a.failures == 0U);
    assert(b.state == BH_SERVICE_RUNNING && b.failures == 0U);
    assert(b.beat.last_seen_ns == 40 * MS);
    assert(c.state == BH_SERVICE_WAITING && c.failures == 1U);

    assert(bh_supervision_next(&a, 31 * MS) == BH_SUPERVISE_END);
    assert(a.last_failure == BH_SERVICE_FAILURE_SILENT && a.failures == 1U);
    assert(bh_supervision_next(&b, 41 * MS) == BH_SUPERVISE_NOTHING);
    assert(b.failures == 0U && b.state == BH_SERVICE_RUNNING);

    assert(bh_supervision_next(&a, 36 * MS) == BH_SUPERVISE_START);
    bh_supervision_started(&a, true, 36 * MS);
    bh_supervision_heartbeat(&a, 36 * MS);
    assert(bh_supervision_next(&c, 15 * MS) == BH_SUPERVISE_START);
    bh_supervision_started(&c, true, 15 * MS);
    bh_supervision_heartbeat(&c, 15 * MS);
    assert(a.state == BH_SERVICE_RUNNING && b.state == BH_SERVICE_RUNNING &&
           c.state == BH_SERVICE_RUNNING);
    assert(a.failures == 1U && b.failures == 0U && c.failures == 1U);
}

/* Independent reference for the restart policy: prunes the window with
 * 128-bit arithmetic, computes the clamped exponential backoff and the
 * saturating next start time. */
typedef struct {
    const bh_service_policy_t *policy;
    uint64_t restarts_ns[BH_SUPERVISION_MAX_RESTARTS];
    uint32_t restart_count;
    uint32_t failures;
} ref_service_model_t;

static void ref_service_failure(ref_service_model_t *model, uint64_t now_ns, bool *gave_up,
                                uint64_t *since_out) {
    const bh_service_policy_t *policy = model->policy;
    if (model->failures != UINT32_MAX) ++model->failures;
    uint32_t kept = 0;
    for (uint32_t i = 0; i < model->restart_count; ++i) {
        const uint64_t at = model->restarts_ns[i];
        if ((unsigned __int128)now_ns >= (unsigned __int128)at &&
            (unsigned __int128)now_ns - (unsigned __int128)at <
                (unsigned __int128)policy->window_ns)
            model->restarts_ns[kept++] = at;
    }
    model->restart_count = kept;
    if (model->restart_count >= policy->max_restarts) {
        *gave_up = true;
        return;
    }
    unsigned __int128 wait = policy->first_backoff_ns;
    for (uint32_t i = 0; i < model->restart_count; ++i) {
        wait *= 2U;
        if (wait > (unsigned __int128)policy->max_backoff_ns) {
            wait = policy->max_backoff_ns;
            break;
        }
    }
    if (wait > (unsigned __int128)policy->max_backoff_ns) wait = policy->max_backoff_ns;
    model->restarts_ns[model->restart_count++] = now_ns;
    const unsigned __int128 since = (unsigned __int128)now_ns + wait;
    *since_out = since > (unsigned __int128)UINT64_MAX ? UINT64_MAX : (uint64_t)since;
    *gave_up = false;
}

static void test_seeded_supervision_against_reference(uint32_t *operation_count) {
    bh_service_policy_t policies[3];
    policies[0] = g_plain;
    policies[0].max_restarts = 3U;
    policies[0].window_ns = 50 * MS;
    policies[0].first_backoff_ns = 1 * MS;
    policies[0].max_backoff_ns = 8 * MS;
    policies[1] = critical(BH_ESCALATE_SAFE_STATE, BH_SUPERVISION_MAX_RESTARTS);
    policies[1].window_ns = 120 * MS;
    policies[1].first_backoff_ns = 1 * MS;
    policies[1].max_backoff_ns = 64 * MS;
    policies[2] = g_plain;
    policies[2].max_restarts = 0U;
    policies[2].window_ns = 0U;
    policies[2].first_backoff_ns = 0U;
    policies[2].max_backoff_ns = 0U;

    g_rng_state = 0xD1B54A32D192ED03ULL;
    for (uint32_t p = 0; p < 3U; ++p) {
        const bh_service_policy_t *policy = &policies[p];
        bh_supervised_service_t service;
        assert(bh_supervision_init(&service, 50U + p, policy));
        ref_service_model_t model = {.policy = policy};
        uint64_t cursor = 0U;
        const bool is_critical = policy->service_class == BH_SERVICE_CRITICAL;
        for (uint32_t event = 0; event < 20000U; ++event) {
            if (service.state == BH_SERVICE_GIVEN_UP) {
                assert(bh_supervision_init(&service, 50U + p, policy));
                model = (ref_service_model_t){.policy = policy};
            }
            assert(service.state == BH_SERVICE_WAITING);
            const uint64_t window_span = policy->window_ns == 0U ? 1U : policy->window_ns;
            uint64_t now = cursor + rng_next() % (window_span * 2U + 1U);
            if (now < service.since_ns) now = service.since_ns;
            cursor = now;
            assert(bh_supervision_next(&service, now) == BH_SUPERVISE_START);

            bh_service_failure_t expected_failure;
            if ((rng_next() & 3U) == 0U) {
                bh_supervision_started(&service, false, now);
                expected_failure = BH_SERVICE_FAILURE_NOT_READY;
            } else {
                bh_supervision_started(&service, true, now);
                if ((rng_next() & 1U) != 0U) bh_supervision_heartbeat(&service, now);
                bh_supervision_ended(&service, now);
                expected_failure = BH_SERVICE_FAILURE_ENDED;
            }

            bool gave_up = false;
            uint64_t expected_since = 0U;
            ref_service_failure(&model, now, &gave_up, &expected_since);
            assert(service.last_failure == expected_failure);
            assert(service.failures == model.failures);
            assert(service.restart_count == model.restart_count);
            for (uint32_t i = 0; i < model.restart_count; ++i)
                assert(service.restarts_ns[i] == model.restarts_ns[i]);
            assert(service.state == (gave_up ? BH_SERVICE_GIVEN_UP : BH_SERVICE_WAITING));
            if (!gave_up) assert(service.since_ns == expected_since);

            /* Actions come out in the documented order and only once. */
            if (is_critical)
                assert(bh_supervision_next(&service, now) == BH_SUPERVISE_SAFE_STATE);
            assert(bh_supervision_next(&service, now) == BH_SUPERVISE_END);
            if (gave_up) {
                assert(bh_supervision_next(&service, now) == BH_SUPERVISE_GIVE_UP);
            }
            assert(bh_supervision_next(&service, now) == BH_SUPERVISE_NOTHING);
            ++(*operation_count);
        }
    }
}

static void test_seeded_supervision_long_cycles(void) {
    /* Exercises 60,000 deterministic failure/restart/backoff events. */
    uint32_t operations = 0U;
    test_seeded_supervision_against_reference(&operations);
    assert(operations == 60000U);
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
    test_heartbeat_extremes_and_timestamps();
    test_heartbeat_seeded_reference();
    test_policy_validation_hardened();
    test_failed_startup_and_stale_reports();
    test_critical_safe_state_order_and_exhaustion();
    test_restart_window_occupancy_and_exhaustion();
    test_multiple_independent_services();
    test_seeded_supervision_long_cycles();
    puts("Services are watched, restarted and given up as their policy says");
    return 0;
}
