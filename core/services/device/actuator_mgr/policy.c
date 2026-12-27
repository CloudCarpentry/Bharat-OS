#include "actuator_policy.h"

#include <math.h>
#include <string.h>

static bool has_right(const bh_act_caller_t *caller, uint32_t right) {
    return caller != NULL && caller->caller_id != 0u && (caller->rights & right) == right;
}

static bh_act_slot_t *find_slot(bh_act_policy_mgr_t *mgr, uint32_t actuator_id) {
    if (!mgr || actuator_id == 0u) return NULL;
    for (size_t i = 0u; i < BH_ACT_MAX_DEVICES; i++) {
        if (mgr->slots[i].in_use && mgr->slots[i].actuator_id == actuator_id) {
            return &mgr->slots[i];
        }
    }
    return NULL;
}

static bool cfg_valid(const bh_act_policy_cfg_t *cfg) {
    if (!cfg) return false;
    if (!isfinite(cfg->min_output) || !isfinite(cfg->max_output) ||
        !isfinite(cfg->safe_output) || !isfinite(cfg->max_rate_per_sec) ||
        !isfinite(cfg->feedback_tolerance)) {
        return false;
    }
    if (cfg->min_output > cfg->max_output) return false;
    if (cfg->safe_output < cfg->min_output || cfg->safe_output > cfg->max_output) return false;
    if (cfg->max_rate_per_sec < 0.0f || cfg->feedback_tolerance < 0.0f) return false;
    return true;
}

static void record_fault(bh_act_slot_t *slot, bh_act_fault_t fault) {
    slot->last_fault = fault;
    slot->fault_count++;
}

static void force_safe(bh_act_policy_mgr_t *mgr, bh_act_slot_t *slot, bh_act_fault_t reason) {
    slot->last_output = slot->cfg.safe_output;
    slot->in_safe_state = true;
    if (reason != BH_ACT_FAULT_NONE) {
        record_fault(slot, reason);
    }
    if (mgr->apply_fn) {
        (void)mgr->apply_fn(slot->actuator_id, slot->cfg.safe_output, true, mgr->apply_ctx);
    }
}

void bh_act_policy_init(bh_act_policy_mgr_t *mgr, bh_act_apply_fn_t apply_fn, void *ctx) {
    if (!mgr) return;
    memset(mgr, 0, sizeof(*mgr));
    mgr->apply_fn = apply_fn;
    mgr->apply_ctx = ctx;
}

bh_act_status_t bh_act_policy_register(bh_act_policy_mgr_t *mgr,
                                       const bh_act_caller_t *caller,
                                       uint32_t actuator_id,
                                       const char *name,
                                       bh_act_kind_t kind,
                                       const bh_act_policy_cfg_t *cfg) {
    if (!has_right(caller, BH_ACT_RIGHT_REGISTER)) {
        return BH_ACT_ERR_DENIED;
    }
    if (!mgr || actuator_id == 0u || !cfg_valid(cfg)) {
        return BH_ACT_ERR_INVALID_ARG;
    }
    if (find_slot(mgr, actuator_id) != NULL) {
        return BH_ACT_ERR_EXISTS;
    }
    for (size_t i = 0u; i < BH_ACT_MAX_DEVICES; i++) {
        if (!mgr->slots[i].in_use) {
            bh_act_slot_t *s = &mgr->slots[i];
            memset(s, 0, sizeof(*s));
            s->in_use = true;
            s->actuator_id = actuator_id;
            s->kind = kind;
            s->cfg = *cfg;
            s->last_output = cfg->safe_output;
            s->in_safe_state = true;
            if (name) {
                size_t n = 0u;
                while (name[n] != '\0' && n + 1u < BH_ACT_MAX_NAME) {
                    s->name[n] = name[n];
                    n++;
                }
                s->name[n] = '\0';
            }
            return BH_ACT_OK;
        }
    }
    return BH_ACT_ERR_FULL;
}

bh_act_status_t bh_act_policy_acquire(bh_act_policy_mgr_t *mgr,
                                      const bh_act_caller_t *caller,
                                      uint32_t actuator_id,
                                      uint64_t now_ns) {
    if (!has_right(caller, BH_ACT_RIGHT_OWN)) {
        return BH_ACT_ERR_DENIED;
    }
    bh_act_slot_t *s = find_slot(mgr, actuator_id);
    if (!s) return BH_ACT_ERR_NOT_FOUND;

    if (s->cfg.exclusive_ownership && s->owner_id != 0u && s->owner_id != caller->caller_id) {
        return BH_ACT_ERR_BUSY;
    }
    s->owner_id = caller->caller_id;
    s->last_heartbeat_ns = now_ns;
    return BH_ACT_OK;
}

bh_act_status_t bh_act_policy_release(bh_act_policy_mgr_t *mgr,
                                      const bh_act_caller_t *caller,
                                      uint32_t actuator_id) {
    if (!has_right(caller, BH_ACT_RIGHT_OWN)) {
        return BH_ACT_ERR_DENIED;
    }
    bh_act_slot_t *s = find_slot(mgr, actuator_id);
    if (!s) return BH_ACT_ERR_NOT_FOUND;
    if (s->owner_id != caller->caller_id) {
        return BH_ACT_ERR_DENIED;
    }
    s->owner_id = 0u;
    force_safe(mgr, s, BH_ACT_FAULT_NONE);
    return BH_ACT_OK;
}

bh_act_status_t bh_act_policy_heartbeat(bh_act_policy_mgr_t *mgr,
                                        const bh_act_caller_t *caller,
                                        uint32_t actuator_id,
                                        uint64_t now_ns) {
    if (!has_right(caller, BH_ACT_RIGHT_CONTROL)) {
        return BH_ACT_ERR_DENIED;
    }
    bh_act_slot_t *s = find_slot(mgr, actuator_id);
    if (!s) return BH_ACT_ERR_NOT_FOUND;
    if (s->owner_id != caller->caller_id) {
        return BH_ACT_ERR_DENIED;
    }
    s->last_heartbeat_ns = now_ns;
    return BH_ACT_OK;
}

bh_act_status_t bh_act_policy_command(bh_act_policy_mgr_t *mgr,
                                      const bh_act_caller_t *caller,
                                      uint32_t actuator_id,
                                      float output,
                                      uint64_t now_ns,
                                      uint64_t expires_at_ns) {
    if (!has_right(caller, BH_ACT_RIGHT_CONTROL)) {
        return BH_ACT_ERR_DENIED;
    }
    bh_act_slot_t *s = find_slot(mgr, actuator_id);
    if (!s) return BH_ACT_ERR_NOT_FOUND;
    if (s->cfg.exclusive_ownership && s->owner_id != caller->caller_id) {
        return BH_ACT_ERR_DENIED;
    }

    /* Command expiration (monotonic nanoseconds) */
    if (expires_at_ns > 0u && now_ns >= expires_at_ns) {
        record_fault(s, BH_ACT_FAULT_EXPIRED);
        return BH_ACT_ERR_EXPIRED;
    }

    /* Value & range validation */
    if (!isfinite(output) || output < s->cfg.min_output || output > s->cfg.max_output) {
        record_fault(s, BH_ACT_FAULT_RANGE);
        return BH_ACT_ERR_RANGE;
    }

    /* Output slew-rate limit */
    if (s->cfg.max_rate_per_sec > 0.0f && s->has_last_cmd && now_ns >= s->last_cmd_ns) {
        const uint64_t dt_ns = now_ns - s->last_cmd_ns;
        const float dt_s = (float)dt_ns / 1000000000.0f;
        const float delta = fabsf(output - s->last_output);
        const float max_delta = s->cfg.max_rate_per_sec * dt_s;
        if (delta > max_delta + 1e-5f) {
            record_fault(s, BH_ACT_FAULT_RATE_LIMIT);
            return BH_ACT_ERR_RATE_LIMIT;
        }
    }

    if (mgr->apply_fn && mgr->apply_fn(s->actuator_id, output, false, mgr->apply_ctx) != 0) {
        force_safe(mgr, s, BH_ACT_FAULT_HW_ERROR);
        return BH_ACT_ERR_FAULT;
    }

    s->last_output = output;
    s->last_cmd_ns = now_ns;
    s->has_last_cmd = true;
    s->last_heartbeat_ns = now_ns;
    s->in_safe_state = false;
    return BH_ACT_OK;
}

bh_act_status_t bh_act_policy_enter_safe_state(bh_act_policy_mgr_t *mgr,
                                               const bh_act_caller_t *caller,
                                               uint32_t actuator_id,
                                               bh_act_fault_t reason) {
    if (!has_right(caller, BH_ACT_RIGHT_SAFE_STATE)) {
        return BH_ACT_ERR_DENIED;
    }
    bh_act_slot_t *s = find_slot(mgr, actuator_id);
    if (!s) return BH_ACT_ERR_NOT_FOUND;
    force_safe(mgr, s, reason);
    return BH_ACT_OK;
}

bh_act_status_t bh_act_policy_report_feedback(bh_act_policy_mgr_t *mgr,
                                              const bh_act_caller_t *caller,
                                              uint32_t actuator_id,
                                              float measured_output) {
    if (!has_right(caller, BH_ACT_RIGHT_FEEDBACK)) {
        return BH_ACT_ERR_DENIED;
    }
    bh_act_slot_t *s = find_slot(mgr, actuator_id);
    if (!s) return BH_ACT_ERR_NOT_FOUND;
    if (!isfinite(measured_output)) {
        force_safe(mgr, s, BH_ACT_FAULT_FEEDBACK_MISMATCH);
        return BH_ACT_ERR_FAULT;
    }

    s->last_feedback = measured_output;
    s->has_feedback = true;
    if (s->cfg.check_feedback) {
        const float err = fabsf(measured_output - s->last_output);
        if (err > s->cfg.feedback_tolerance) {
            force_safe(mgr, s, BH_ACT_FAULT_FEEDBACK_MISMATCH);
            return BH_ACT_ERR_FAULT;
        }
    }
    return BH_ACT_OK;
}

bh_act_status_t bh_act_policy_clear_fault(bh_act_policy_mgr_t *mgr,
                                          const bh_act_caller_t *caller,
                                          uint32_t actuator_id) {
    if (!has_right(caller, BH_ACT_RIGHT_FAULT_ADMIN)) {
        return BH_ACT_ERR_DENIED;
    }
    bh_act_slot_t *s = find_slot(mgr, actuator_id);
    if (!s) return BH_ACT_ERR_NOT_FOUND;
    s->last_fault = BH_ACT_FAULT_NONE;
    return BH_ACT_OK;
}

uint32_t bh_act_policy_tick(bh_act_policy_mgr_t *mgr, uint64_t now_ns) {
    if (!mgr) return 0u;
    uint32_t tripped = 0u;
    for (size_t i = 0u; i < BH_ACT_MAX_DEVICES; i++) {
        bh_act_slot_t *s = &mgr->slots[i];
        if (!s->in_use || s->owner_id == 0u || s->in_safe_state) {
            continue;
        }
        if (s->cfg.heartbeat_timeout_ns > 0u &&
            now_ns >= s->last_heartbeat_ns &&
            (now_ns - s->last_heartbeat_ns) > s->cfg.heartbeat_timeout_ns) {
            force_safe(mgr, s, BH_ACT_FAULT_HEARTBEAT_TIMEOUT);
            tripped++;
        }
    }
    return tripped;
}

uint32_t bh_act_policy_on_client_exit(bh_act_policy_mgr_t *mgr, uint32_t owner_id) {
    if (!mgr || owner_id == 0u) return 0u;
    uint32_t recovered = 0u;
    for (size_t i = 0u; i < BH_ACT_MAX_DEVICES; i++) {
        bh_act_slot_t *s = &mgr->slots[i];
        if (s->in_use && s->owner_id == owner_id) {
            s->owner_id = 0u;
            force_safe(mgr, s, BH_ACT_FAULT_CLIENT_EXIT);
            recovered++;
        }
    }
    return recovered;
}

const bh_act_slot_t *bh_act_policy_get(const bh_act_policy_mgr_t *mgr, uint32_t actuator_id) {
    if (!mgr || actuator_id == 0u) return NULL;
    for (size_t i = 0u; i < BH_ACT_MAX_DEVICES; i++) {
        if (mgr->slots[i].in_use && mgr->slots[i].actuator_id == actuator_id) {
            return &mgr->slots[i];
        }
    }
    return NULL;
}
