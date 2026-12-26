#ifndef BHARAT_INIT_STATUS_H
#define BHARAT_INIT_STATUS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <bharat/uapi/bootstrap/service_launch.h>

// Pre-declaration to break dependency loop with init_manifest.h
struct init_service_desc_s;

typedef enum {
    INIT_FAIL_NONE = 0,
    INIT_FAIL_DEP,
    INIT_FAIL_TIMEOUT,
    INIT_FAIL_LAUNCH,
    INIT_FAIL_CAPABILITY,
    INIT_FAIL_PROFILE,
    INIT_FAIL_HEARTBEAT,
    INIT_FAIL_HANDOFF,
} init_failure_class_t;

typedef enum {
    INIT_BOOT_OUTCOME_STABLE = 0,
    INIT_BOOT_OUTCOME_DEGRADED = 1,
    INIT_BOOT_OUTCOME_SAFE_MODE = 2,
    INIT_BOOT_OUTCOME_HANDOFF_FAILED = 3,
    INIT_BOOT_OUTCOME_BOOTSTRAP_DEFERRED = 4,
} init_boot_outcome_t;

typedef enum {
    INIT_PHASE_RESET = 0,
    INIT_PHASE_CONTEXT_READY = 1,
    INIT_PHASE_KERNEL_HEALTH_VALIDATED = 2,
    INIT_PHASE_PROFILE_SELECTED = 3,
    INIT_PHASE_PERSONALITY_SELECTED = 4,
    INIT_PHASE_MANIFEST_SELECTED = 5,
    INIT_PHASE_GRAPH_VALIDATED = 6,
    INIT_PHASE_CORE_STARTING = 7,
    INIT_PHASE_CORE_READY = 8,
    INIT_PHASE_INFRA_STARTING = 9,
    INIT_PHASE_INFRA_READY = 10,
    INIT_PHASE_OPTIONAL_STARTING = 11,
    INIT_PHASE_HANDOFF_PREPARED = 12,
    INIT_PHASE_HANDOFF_COMPLETE = 13,
    INIT_PHASE_QUIESCENT = 14,
} init_phase_t;

typedef enum {
    BOOT_CLASS_CORE = 0,
    BOOT_CLASS_INFRA,
    BOOT_CLASS_OPTIONAL,
    BOOT_CLASS_LATE,
    BOOT_CLASS_DIAGNOSTIC,
    BOOT_CLASS_ON_REQUEST, /* after the boot, when the desktop asks for it */
} init_boot_class_t;

typedef enum {
    INIT_SERVICE_STATE_DISABLED = 0,
    INIT_SERVICE_STATE_DECLARED,
    INIT_SERVICE_STATE_WAITING_DEPS,
    INIT_SERVICE_STATE_SPAWN_REQUESTED,
    INIT_SERVICE_STATE_SPAWNED,
    INIT_SERVICE_STATE_ENDPOINT_BOUND,
    INIT_SERVICE_STATE_READY,
    INIT_SERVICE_STATE_FAILED,
    INIT_SERVICE_STATE_SKIPPED,
    INIT_SERVICE_STATE_ON_REQUEST, /* does not run until the desktop asks for it */
    // Aliases to avoid breaking older code right away:
    INIT_SERVICE_STOPPED = INIT_SERVICE_STATE_DECLARED,
    INIT_SERVICE_STARTING = INIT_SERVICE_STATE_SPAWN_REQUESTED,
    INIT_SERVICE_RUNNING = INIT_SERVICE_STATE_READY,
} init_service_state_t;

typedef struct {
    const struct init_service_desc_s *desc;
    init_service_state_t state;
    uint8_t attempts;
    uint8_t retries_used;
    int last_error;
    bool required_for_boot;
    bool observed_registered;
    bool observed_ready;
    bh_bootstrap_launch_result_t launch;
    uint64_t ready_deadline_ns;
    uint32_t namesvc_cap;
    uint32_t pm_cap;
    uint32_t event_send_cap;
    uint64_t process_handle; /* names the program to the process manager */
    bool start_asked;        /* the desktop wants it */
    uint64_t stop_at_ns;     /* until then an old one can end by itself */
    uint64_t check_at_ns;
} init_service_runtime_t;

void init_status_report(const init_service_runtime_t *runtimes, size_t count);

#endif // BHARAT_INIT_STATUS_H
