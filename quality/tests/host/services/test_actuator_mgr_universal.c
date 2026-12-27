#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>

#include "actuator_policy.h"

static int g_apply_calls = 0;
static float g_hw_output = -999.0f;
static bool g_hw_safe = false;
static int g_inject_hw_err = 0;

static int sim_apply(uint32_t actuator_id, float output, bool safe_state, void *ctx) {
    (void)actuator_id;
    (void)ctx;
    if (g_inject_hw_err) return -1;
    g_apply_calls++;
    g_hw_output = output;
    g_hw_safe = safe_state;
    return 0;
}

int main(void) {
    bh_act_policy_mgr_t mgr;
    bh_act_policy_init(&mgr, sim_apply, NULL);

    bh_act_caller_t admin = {
        .caller_id = 1u,
        .rights = BH_ACT_RIGHT_REGISTER | BH_ACT_RIGHT_SAFE_STATE |
                  BH_ACT_RIGHT_FEEDBACK | BH_ACT_RIGHT_FAULT_ADMIN
    };
    bh_act_caller_t ctrl_a = {
        .caller_id = 10u,
        .rights = BH_ACT_RIGHT_OWN | BH_ACT_RIGHT_CONTROL
    };
    bh_act_caller_t ctrl_b = {
        .caller_id = 20u,
        .rights = BH_ACT_RIGHT_OWN | BH_ACT_RIGHT_CONTROL
    };
    bh_act_caller_t no_id = { .caller_id = 0u, .rights = 0xFFFFFFFFu };

    bh_act_policy_cfg_t cfg = {
        .min_output = -100.0f,
        .max_output = 100.0f,
        .safe_output = 0.0f,
        .max_rate_per_sec = 50.0f,
        .feedback_tolerance = 5.0f,
        .heartbeat_timeout_ns = 100000000ULL, /* 100 ms */
        .exclusive_ownership = true,
        .check_feedback = true
    };

    /* 1. Authorization & registration checks */
    assert(bh_act_policy_register(&mgr, NULL, 1u, "motor0", BH_ACT_KIND_MOTOR, &cfg) == BH_ACT_ERR_DENIED);
    assert(bh_act_policy_register(&mgr, &no_id, 1u, "motor0", BH_ACT_KIND_MOTOR, &cfg) == BH_ACT_ERR_DENIED);
    assert(bh_act_policy_register(&mgr, &ctrl_a, 1u, "motor0", BH_ACT_KIND_MOTOR, &cfg) == BH_ACT_ERR_DENIED);
    assert(bh_act_policy_register(&mgr, &admin, 1u, "motor0", BH_ACT_KIND_MOTOR, &cfg) == BH_ACT_OK);
    assert(bh_act_policy_register(&mgr, &admin, 1u, "dup", BH_ACT_KIND_MOTOR, &cfg) == BH_ACT_ERR_EXISTS);

    /* Reject safe_output outside [min, max] */
    bh_act_policy_cfg_t bad_cfg = cfg;
    bad_cfg.safe_output = 200.0f;
    assert(bh_act_policy_register(&mgr, &admin, 2u, "bad", BH_ACT_KIND_VALVE, &bad_cfg) == BH_ACT_ERR_INVALID_ARG);

    /* 2. Exclusive ownership */
    assert(bh_act_policy_acquire(&mgr, &ctrl_a, 1u, 1000ULL) == BH_ACT_OK);
    assert(bh_act_policy_acquire(&mgr, &ctrl_b, 1u, 2000ULL) == BH_ACT_ERR_BUSY);
    assert(bh_act_policy_command(&mgr, &ctrl_b, 1u, 10.0f, 1000000000ULL, 2000000000ULL) == BH_ACT_ERR_DENIED);

    /* 3. Valid command, range check, expiration, and slew-rate limit */
    assert(bh_act_policy_command(&mgr, &ctrl_a, 1u, 0.0f, 1000000000ULL, 2000000000ULL) == BH_ACT_OK);
    assert(bh_act_policy_command(&mgr, &ctrl_a, 1u, 150.0f, 1500000000ULL, 2000000000ULL) == BH_ACT_ERR_RANGE);
    assert(bh_act_policy_command(&mgr, &ctrl_a, 1u, NAN, 1500000000ULL, 2000000000ULL) == BH_ACT_ERR_RANGE);
    assert(bh_act_policy_command(&mgr, &ctrl_a, 1u, 10.0f, 2500000000ULL, 2000000000ULL) == BH_ACT_ERR_EXPIRED);
    /* dt = 0.5 s, max_rate = 50/s => max_delta = 25; jump of 40 rejected */
    assert(bh_act_policy_command(&mgr, &ctrl_a, 1u, 40.0f, 1500000000ULL, 2000000000ULL) == BH_ACT_ERR_RATE_LIMIT);
    /* Jump of 20 allowed */
    assert(bh_act_policy_command(&mgr, &ctrl_a, 1u, 20.0f, 1500000000ULL, 2000000000ULL) == BH_ACT_OK);
    assert(fabsf(g_hw_output - 20.0f) < 1e-4f && !g_hw_safe);

    /* 4. Feedback verification: in-tolerance ok, mismatch triggers safe state */
    assert(bh_act_policy_report_feedback(&mgr, &ctrl_a, 1u, 22.0f) == BH_ACT_ERR_DENIED);
    assert(bh_act_policy_report_feedback(&mgr, &admin, 1u, 22.0f) == BH_ACT_OK);
    assert(bh_act_policy_report_feedback(&mgr, &admin, 1u, 50.0f) == BH_ACT_ERR_FAULT);
    assert(g_hw_safe && fabsf(g_hw_output - 0.0f) < 1e-4f);
    assert(bh_act_policy_get(&mgr, 1u)->last_fault == BH_ACT_FAULT_FEEDBACK_MISMATCH);
    assert(bh_act_policy_clear_fault(&mgr, &admin, 1u) == BH_ACT_OK);

    /* 5. Heartbeat watchdog forces safe state on timeout */
    assert(bh_act_policy_command(&mgr, &ctrl_a, 1u, 10.0f, 2000000000ULL, 3000000000ULL) == BH_ACT_OK);
    assert(bh_act_policy_heartbeat(&mgr, &ctrl_a, 1u, 2050000000ULL) == BH_ACT_OK);
    assert(bh_act_policy_tick(&mgr, 2100000000ULL) == 0u);
    assert(bh_act_policy_tick(&mgr, 2200000000ULL) == 1u);
    assert(g_hw_safe && bh_act_policy_get(&mgr, 1u)->last_fault == BH_ACT_FAULT_HEARTBEAT_TIMEOUT);
    /* No command leaves the safe state before the fault is cleared */
    assert(bh_act_policy_command(&mgr, &ctrl_a, 1u, 0.0f, 2900000000ULL, 4000000000ULL) == BH_ACT_ERR_FAULT);
    assert(bh_act_policy_clear_fault(&mgr, &ctrl_a, 1u) == BH_ACT_ERR_DENIED);
    assert(bh_act_policy_clear_fault(&mgr, &admin, 1u) == BH_ACT_OK);

    /* 6. Client termination recovery releases ownership and enters safe state */
    assert(bh_act_policy_command(&mgr, &ctrl_a, 1u, 5.0f, 3000000000ULL, 4000000000ULL) == BH_ACT_OK);
    assert(bh_act_policy_on_client_exit(&mgr, ctrl_a.caller_id) == 1u);
    assert(g_hw_safe && bh_act_policy_get(&mgr, 1u)->owner_id == 0u);
    assert(bh_act_policy_get(&mgr, 1u)->last_fault == BH_ACT_FAULT_CLIENT_EXIT);

    /* ctrl_b can now acquire and control after ctrl_a terminated */
    assert(bh_act_policy_acquire(&mgr, &ctrl_b, 1u, 3100000000ULL) == BH_ACT_OK);
    assert(bh_act_policy_release(&mgr, &ctrl_b, 1u) == BH_ACT_OK);

    /* 7. Explicit safe-state request requires SAFE_STATE right */
    assert(bh_act_policy_enter_safe_state(&mgr, &ctrl_b, 1u, BH_ACT_FAULT_HW_ERROR) == BH_ACT_ERR_DENIED);
    assert(bh_act_policy_enter_safe_state(&mgr, &admin, 1u, BH_ACT_FAULT_HW_ERROR) == BH_ACT_OK);

    /* 8. A device that takes neither the command nor the safe output is not reported as safe */
    assert(bh_act_policy_clear_fault(&mgr, &admin, 1u) == BH_ACT_OK);
    assert(bh_act_policy_acquire(&mgr, &ctrl_b, 1u, 4000000000ULL) == BH_ACT_OK);
    g_inject_hw_err = 1;
    assert(bh_act_policy_command(&mgr, &ctrl_b, 1u, 5.0f, 4200000000ULL, 5000000000ULL) == BH_ACT_ERR_FAULT);
    const bh_act_slot_t *slot = bh_act_policy_get(&mgr, 1u);
    assert(!slot->in_safe_state && slot->safe_pending);
    assert(slot->last_fault == BH_ACT_FAULT_HW_ERROR);
    assert(bh_act_policy_enter_safe_state(&mgr, &admin, 1u, BH_ACT_FAULT_NONE) == BH_ACT_ERR_FAULT);
    assert(bh_act_policy_clear_fault(&mgr, &admin, 1u) == BH_ACT_ERR_FAULT);
    const uint32_t faults = slot->fault_count;
    (void)bh_act_policy_tick(&mgr, 4300000000ULL);
    assert(!slot->in_safe_state && slot->fault_count == faults); /* not counted at each try */
    g_inject_hw_err = 0;
    g_hw_safe = false;
    (void)bh_act_policy_tick(&mgr, 4400000000ULL);
    assert(slot->in_safe_state && g_hw_safe);
    assert(bh_act_policy_clear_fault(&mgr, &admin, 1u) == BH_ACT_OK);

    /* 9. The rate limit holds for the first command, and a pause does not allow a jump */
    cfg.max_rate_per_sec = 10.0f;
    cfg.max_rate_interval_ns = 100000000ULL; /* so at most 1 at once */
    cfg.exclusive_ownership = false;
    assert(bh_act_policy_register(&mgr, &admin, 2u, "valve", BH_ACT_KIND_VALVE, &cfg) == BH_ACT_OK);
    assert(bh_act_policy_command(&mgr, &ctrl_a, 2u, 100.0f, 5000000000ULL, 0u) == BH_ACT_ERR_RATE_LIMIT);
    assert(bh_act_policy_command(&mgr, &ctrl_a, 2u, 100.0f, 95000000000ULL, 0u) == BH_ACT_ERR_RATE_LIMIT);
    assert(bh_act_policy_command(&mgr, &ctrl_a, 2u, 1.0f, 95000000000ULL, 0u) == BH_ACT_OK);
    /* A time before the last command does not count as time that passed */
    assert(bh_act_policy_command(&mgr, &ctrl_a, 2u, 2.0f, 94000000000ULL, 0u) == BH_ACT_ERR_RATE_LIMIT);

    /* A ramp goes there step by step, and does not make a wrong command a right one */
    assert(fabsf(bh_act_policy_ramp(&mgr, 2u, 50.0f, 95050000000ULL) - 1.5f) < 1e-4f);
    assert(fabsf(bh_act_policy_ramp(&mgr, 2u, 0.0f, 95050000000ULL) - 0.5f) < 1e-4f);
    assert(fabsf(bh_act_policy_ramp(&mgr, 2u, 1.2f, 95050000000ULL) - 1.2f) < 1e-4f);
    assert(fabsf(bh_act_policy_ramp(&mgr, 2u, 500.0f, 95050000000ULL) - 500.0f) < 1e-4f);
    assert(isnan(bh_act_policy_ramp(&mgr, 2u, NAN, 95050000000ULL)));

    /* 10. The heartbeat check also holds when nobody owns the actuator */
    assert(bh_act_policy_get(&mgr, 2u)->owner_id == 0u);
    assert(bh_act_policy_tick(&mgr, 95050000000ULL) == 0u);
    assert(bh_act_policy_tick(&mgr, 95200000000ULL) == 1u);
    assert(bh_act_policy_get(&mgr, 2u)->in_safe_state && bh_act_policy_get(&mgr, 2u)->fault_latched);

    printf("PASS: test_actuator_mgr_universal\n");
    return 0;
}
