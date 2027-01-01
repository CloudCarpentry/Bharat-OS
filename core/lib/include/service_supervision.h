#ifndef BHARAT_LIB_SERVICE_SUPERVISION_H
#define BHARAT_LIB_SERVICE_SUPERVISION_H

#include <stdbool.h>
#include <stdint.h>
#include <heartbeat.h>

/* Decides what to do about a service that ended or went silent. Only the decisions: the
 * supervisor starts and ends programs, and tells this code what it saw.
 *
 *   bh_supervision_init(&service, id, &policy)
 *   for ever:
 *     bh_supervision_heartbeat() for each report, bh_supervision_ended() if it is gone
 *     while ((action = bh_supervision_next(&service, now)) != BH_SUPERVISE_NOTHING)
 *       do the action
 */
#define BH_SUPERVISION_MAX_RESTARTS 8U

typedef enum {
    BH_SERVICE_NON_CRITICAL = 0,
    /* The system is not safe without it. Every failure asks for the safe state first. */
    BH_SERVICE_CRITICAL = 1,
} bh_service_class_t;

/* What happens when the service failed once more than max_restarts allows */
typedef enum {
    BH_ESCALATE_STOP_SERVICE = 0,    /* go on without it: only for a non-critical service */
    BH_ESCALATE_SAFE_STATE = 1,      /* stay in the safe state, without the service */
    BH_ESCALATE_RESTART_MACHINE = 2, /* restart everything */
} bh_escalation_t;

typedef struct {
    bh_service_class_t service_class;
    bh_escalation_t escalation;
    uint64_t start_ns;       /* longest time from its start to its first report */
    uint64_t heartbeat_ns;   /* it reports at least once in this time */
    uint32_t allowed_misses; /* periods without a report that are still accepted */
    uint32_t max_restarts;   /* within window_ns, at most BH_SUPERVISION_MAX_RESTARTS */
    uint64_t window_ns;
    uint64_t first_backoff_ns; /* wait before a restart, doubled for each further one */
    uint64_t max_backoff_ns;
} bh_service_policy_t;

typedef enum {
    BH_SUPERVISE_NOTHING = 0,
    BH_SUPERVISE_START,           /* start it, then call bh_supervision_started() */
    BH_SUPERVISE_SAFE_STATE,      /* put the outputs into the safe state, now */
    BH_SUPERVISE_END,             /* end what is left of the program */
    BH_SUPERVISE_GIVE_UP,         /* it stays off: say so */
    BH_SUPERVISE_RESTART_MACHINE,
} bh_supervision_action_t;

typedef enum {
    BH_SERVICE_WAITING = 0, /* for its next start */
    BH_SERVICE_STARTING,
    BH_SERVICE_RUNNING,
    BH_SERVICE_GIVEN_UP,
} bh_service_state_t;

typedef enum {
    BH_SERVICE_FAILURE_NONE = 0,
    BH_SERVICE_FAILURE_ENDED,
    BH_SERVICE_FAILURE_SILENT,    /* it exists, but stopped reporting */
    BH_SERVICE_FAILURE_NOT_READY, /* it could not start, or never reported */
} bh_service_failure_t;

typedef struct {
    bh_service_policy_t policy;
    bh_service_state_t state;
    bh_service_failure_t last_failure;
    bh_watchdog_heartbeat_t beat;
    uint64_t since_ns;    /* its start, or when it may start again */
    uint64_t silent_ns;   /* how long the last silence lasted when it was noticed */
    uint32_t failures;    /* since the supervisor started */
    uint32_t pending;     /* actions that were decided and not handed out yet */
    uint32_t restart_count;
    uint64_t restarts_ns[BH_SUPERVISION_MAX_RESTARTS]; /* within the window, oldest first */
} bh_supervised_service_t;

/* False if the policy makes no sense, such as a critical service that is simply left off,
 * or if an argument is NULL. A zero window_ns is accepted only when max_restarts is
 * also zero, and a zero backoff remains allowed, as before. */
bool bh_supervision_init(bh_supervised_service_t *service, uint32_t id,
                         const bh_service_policy_t *policy);
void bh_supervision_started(bh_supervised_service_t *service, bool started, uint64_t now_ns);
void bh_supervision_heartbeat(bh_supervised_service_t *service, uint64_t now_ns);
void bh_supervision_ended(bh_supervised_service_t *service, uint64_t now_ns);
bh_supervision_action_t bh_supervision_next(bh_supervised_service_t *service, uint64_t now_ns);

#endif
