#ifndef BHARAT_SERVICES_ACTUATOR_POLICY_H
#define BHARAT_SERVICES_ACTUATOR_POLICY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Universal Actuator Manager policy core (BH-ACT-001).
 *
 * Safety disclaimer: The kernel provides authority and isolation, and this
 * service enforces software device policy for simulated motors, valves, pumps,
 * heaters, relays, or robotic joints. An independent hardware safety mechanism
 * is still required for safety-critical deployments.
 */

#define BH_ACT_MAX_DEVICES   32u
#define BH_ACT_MAX_NAME      24u

/* Separate capability rights (fail closed; caller identity must come from envelope). */
#define BH_ACT_RIGHT_REGISTER    (1u << 0)
#define BH_ACT_RIGHT_OWN         (1u << 1)
#define BH_ACT_RIGHT_CONTROL     (1u << 2)
#define BH_ACT_RIGHT_SAFE_STATE  (1u << 3)
#define BH_ACT_RIGHT_FEEDBACK    (1u << 4)
#define BH_ACT_RIGHT_FAULT_ADMIN (1u << 5)

typedef enum {
    BH_ACT_OK = 0,
    BH_ACT_ERR_INVALID_ARG = -1,
    BH_ACT_ERR_DENIED = -2,
    BH_ACT_ERR_NOT_FOUND = -3,
    BH_ACT_ERR_EXISTS = -4,
    BH_ACT_ERR_FULL = -5,
    BH_ACT_ERR_BUSY = -6,
    BH_ACT_ERR_RANGE = -7,
    BH_ACT_ERR_EXPIRED = -8,
    BH_ACT_ERR_RATE_LIMIT = -9,
    BH_ACT_ERR_FAULT = -10
} bh_act_status_t;

typedef enum {
    BH_ACT_KIND_MOTOR   = 1,
    BH_ACT_KIND_VALVE   = 2,
    BH_ACT_KIND_PUMP    = 3,
    BH_ACT_KIND_HEATER  = 4,
    BH_ACT_KIND_RELAY   = 5,
    BH_ACT_KIND_JOINT   = 6,
    BH_ACT_KIND_CUSTOM  = 255
} bh_act_kind_t;

typedef enum {
    BH_ACT_FAULT_NONE              = 0,
    BH_ACT_FAULT_RANGE             = 1,
    BH_ACT_FAULT_EXPIRED           = 2,
    BH_ACT_FAULT_RATE_LIMIT        = 3,
    BH_ACT_FAULT_HEARTBEAT_TIMEOUT = 4,
    BH_ACT_FAULT_FEEDBACK_MISMATCH = 5,
    BH_ACT_FAULT_CLIENT_EXIT       = 6,
    BH_ACT_FAULT_HW_ERROR          = 7,
    BH_ACT_FAULT_REQUESTED         = 8  /* somebody who may do so asked for the safe state */
} bh_act_fault_t;

typedef struct {
    uint32_t caller_id;
    uint32_t rights;
} bh_act_caller_t;

typedef struct {
    float min_output;
    float max_output;
    float safe_output;
    float max_rate_per_sec;      /* 0 disables slew-rate limiting */
    /* The time that counts for the rate limit is at most this, so that a long pause does not
     * allow a jump. 0 = no limit. */
    uint64_t max_rate_interval_ns;
    float feedback_tolerance;    /* >= 0; used when check_feedback is true */
    uint64_t heartbeat_timeout_ns; /* 0 disables heartbeat watchdog */
    bool exclusive_ownership;
    bool check_feedback;
} bh_act_policy_cfg_t;

typedef int (*bh_act_apply_fn_t)(uint32_t actuator_id, float output, bool safe_state, void *ctx);

typedef struct {
    bool in_use;
    uint32_t actuator_id;
    bh_act_kind_t kind;
    char name[BH_ACT_MAX_NAME];
    bh_act_policy_cfg_t cfg;
    uint32_t owner_id;           /* 0 = unowned */
    uint64_t last_heartbeat_ns;
    uint64_t last_cmd_ns;
    bool has_last_cmd;           /* last_cmd_ns is valid: the rate limit counts from there */
    float last_output;
    float last_feedback;
    bool has_feedback;
    bool in_safe_state;          /* the device has accepted the safe output */
    bool safe_pending;           /* the device refused the safe output; tick() tries again */
    bool fault_latched;          /* a fault led to the safe state: no command until clear_fault() */
    bh_act_fault_t last_fault;
    uint32_t fault_count;
} bh_act_slot_t;

typedef struct {
    bh_act_slot_t slots[BH_ACT_MAX_DEVICES];
    bh_act_apply_fn_t apply_fn;
    void *apply_ctx;
} bh_act_policy_mgr_t;

void bh_act_policy_init(bh_act_policy_mgr_t *mgr, bh_act_apply_fn_t apply_fn, void *ctx);

bh_act_status_t bh_act_policy_register(bh_act_policy_mgr_t *mgr,
                                       const bh_act_caller_t *caller,
                                       uint32_t actuator_id,
                                       const char *name,
                                       bh_act_kind_t kind,
                                       const bh_act_policy_cfg_t *cfg);

bh_act_status_t bh_act_policy_acquire(bh_act_policy_mgr_t *mgr,
                                      const bh_act_caller_t *caller,
                                      uint32_t actuator_id,
                                      uint64_t now_ns);

bh_act_status_t bh_act_policy_release(bh_act_policy_mgr_t *mgr,
                                      const bh_act_caller_t *caller,
                                      uint32_t actuator_id);

bh_act_status_t bh_act_policy_heartbeat(bh_act_policy_mgr_t *mgr,
                                        const bh_act_caller_t *caller,
                                        uint32_t actuator_id,
                                        uint64_t now_ns);

/* The output next to the wanted one that the rate limit allows now, for bh_act_policy_command().
 * An output that is never allowed comes back as it is, so that the command is refused. */
float bh_act_policy_ramp(const bh_act_policy_mgr_t *mgr, uint32_t actuator_id, float wanted,
                         uint64_t now_ns);

bh_act_status_t bh_act_policy_command(bh_act_policy_mgr_t *mgr,
                                      const bh_act_caller_t *caller,
                                      uint32_t actuator_id,
                                      float output,
                                      uint64_t now_ns,
                                      uint64_t expires_at_ns);

/* BH_ACT_ERR_FAULT if the device refused the safe output: then it is not safe yet. */
bh_act_status_t bh_act_policy_enter_safe_state(bh_act_policy_mgr_t *mgr,
                                               const bh_act_caller_t *caller,
                                               uint32_t actuator_id,
                                               bh_act_fault_t reason);

bh_act_status_t bh_act_policy_report_feedback(bh_act_policy_mgr_t *mgr,
                                              const bh_act_caller_t *caller,
                                              uint32_t actuator_id,
                                              float measured_output);

/* Commands work again after this. Fails while the device has not accepted the safe output. */
bh_act_status_t bh_act_policy_clear_fault(bh_act_policy_mgr_t *mgr,
                                          const bh_act_caller_t *caller,
                                          uint32_t actuator_id);

/* Monotonic watchdog tick: transitions actuators with expired heartbeats to safe state, and
 * repeats the safe output for devices that refused it.
 * Returns number of actuators forced into safe state. */
uint32_t bh_act_policy_tick(bh_act_policy_mgr_t *mgr, uint64_t now_ns);

/* Client-termination recovery: releases ownership and forces safe state on all
 * actuators owned by owner_id. Returns number of actuators recovered. */
uint32_t bh_act_policy_on_client_exit(bh_act_policy_mgr_t *mgr, uint32_t owner_id);

const bh_act_slot_t *bh_act_policy_get(const bh_act_policy_mgr_t *mgr, uint32_t actuator_id);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_SERVICES_ACTUATOR_POLICY_H */
