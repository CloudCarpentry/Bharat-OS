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

    /* 8. Hardware apply error fails safe */
    assert(bh_act_policy_acquire(&mgr, &ctrl_b, 1u, 4000000000ULL) == BH_ACT_OK);
    g_inject_hw_err = 1;
    assert(bh_act_policy_command(&mgr, &ctrl_b, 1u, 5.0f, 4000000000ULL, 5000000000ULL) == BH_ACT_ERR_FAULT);
    assert(bh_act_policy_get(&mgr, 1u)->in_safe_state);
    assert(bh_act_policy_get(&mgr, 1u)->last_fault == BH_ACT_FAULT_HW_ERROR);

    printf("PASS: test_actuator_mgr_universal\n");
    return 0;
}
