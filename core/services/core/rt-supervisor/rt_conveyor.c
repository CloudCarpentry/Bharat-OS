#include "rt_conveyor.h"
#include "rt_programs.h"
#include "rt_watchdog.h"
#include <bharat/uapi/bootstrap/service_launch.h>
#include <conveyor_registers.h>
#include <machine_link.h>
#include <service_supervision.h>
#include <bharat/program_priority.h>
#include <bharat/rt_response.h>
#if BH_BUDGET_REQUIRED
#include <bharat/uapi/bootstrap/rt_task.h>
#include <time_budget_check.h>
#endif
#include <stddef.h>

#define NS_PER_MS 1000000ULL
#define MAX_REPORTS_AT_ONCE 16U
#define SEND_TICKS 1000U
#define POLL_TICKS 5U
#define LOOK_TRIES 500U

#define START_LIMIT_NS (30000U * NS_PER_MS)
/* Sum of the time budgets of machine_link.h, and as much again for a slow simulation */
#define STOP_LIMIT_NS (500U * NS_PER_MS)
#define STANDSTILL_LIMIT_NS (10000U * NS_PER_MS)
#define STAYS_OFF_NS (300U * NS_PER_MS)
#define FAST_ENOUGH_UM_S 450000
#define TOO_FAST_UM_S 600000

/* The blocks of registers, in the order that the simulator expects */
enum { DRIVE, STOP, SENSOR, WATCH, BLOCKS };

/* Started in this order: whoever receives comes before whoever sends */
enum { ACTUATOR, CONTROLLER, HUB, PROGRAMS };

typedef struct {
    rt_program_t program;
    uint32_t registers_cap; /* what was lent to it, 0 = nothing */
    bool is_running;
    bool reported; /* since the last heartbeat of the group */
} part_t;

/* All three are real-time services with a budget in each cycle, where the product requires budgets.
 * The supervisor is a trusted system service, and everything else works in the background. The one
 * that can switch the drive off comes first. */
#define CYCLE_US (BH_MACHINE_CYCLE_TICKS * 1000U)
#if BH_CONVEYOR_ASKS
/* The controller asks the sensor hub in each cycle, and pays for that and for two requests of others
 * that may be ahead. The longest time of one is chosen, not measured on a board. */
#define HUB_ANSWER_US 150U
#define CONTROLLER_BUDGET_US (1000U + 3U * HUB_ANSWER_US)
#else
#define CONTROLLER_BUDGET_US 1000U
#endif
static const struct { const char *module; uint32_t id, priority, budget_us; } g_images[PROGRAMS] = {
    [ACTUATOR] = {"services/actuator_manager", BH_MACHINE_ID_ACTUATOR_MANAGER, BH_PROCESS_PRIORITY_TASK + 2U, 1000U},
    [CONTROLLER] = {"services/machine_controller", BH_MACHINE_ID_CONTROLLER, BH_PROCESS_PRIORITY_TASK + 1U, CONTROLLER_BUDGET_US},
    [HUB] = {"services/sensor_hub", BH_MACHINE_ID_SENSOR_HUB, BH_PROCESS_PRIORITY_TASK, 1000U},
};
/* Plays the hardware, which does not wait for anybody */
#define SIMULATOR_PRIORITY (BH_PROCESS_PRIORITY_TASK + 3U)
#define SIMULATOR_BUDGET_US 1500U

static uint32_t g_blocks[BLOCKS];
static bh_conveyor_stop_t *g_stop;
static const bh_conveyor_watch_t *g_watch;
static rt_program_t g_simulator;
static part_t g_parts[PROGRAMS];
static bh_supervised_service_t g_group;
/* What the controller says about the answers of the sensor hub: the longest time since its last report */
#define ANSWER_LATE_US (BH_MACHINE_CYCLE_TICKS * 1000U / 2U)
static uint32_t g_longest_answer_us, g_answer_reports, g_late_reports;
#if BH_BUDGET_REQUIRED
/* Of the controller since its start, and what the log says already. The supervisor does nothing else about
 * them: a few do no harm, and after many in a row the drive goes off by itself. */
#define MISSED_LOG_NS (1000U * NS_PER_MS)
static uint32_t g_missed, g_missed_logged;
static uint64_t g_missed_log_ns;

static void hear_deadlines(void) {
    const uint64_t now = rt_now_ns();
    g_missed = rt_missed_deadlines(&g_parts[CONTROLLER].program);
    if (g_missed <= g_missed_logged || now - g_missed_log_ns < MISSED_LOG_NS) return;
    char text[] = "CONVEYOR: the controller missed its deadline in 0000 periods\n";
    rt_log_number(text, g_missed - g_missed_logged);
    g_missed_logged = g_missed;
    g_missed_log_ns = now;
}
#endif

static bool tell(const rt_program_t *program, uint32_t kind, uint64_t value, uint32_t cap, uint64_t rights) {
    const bh_machine_link_t link = {.version = BH_MACHINE_LINK_VERSION, .kind = kind, .value = value};
    return ipc_endpoint_send(program->send_cap, &link, sizeof(link), SEND_TICKS, cap, (uint32_t)rights) == 0;
}

/* Lends a block of registers. *out_lent can be closed to take it back. */
static bool lend(const rt_program_t *program, uint32_t block, bool writable, uint32_t *out_lent) {
    return bh_shared_derive(g_blocks[block], writable ? 0U : BH_MEMORY_DERIVE_READ_ONLY, out_lent) == 0 &&
           tell(program, BH_MACHINE_LINK_REGISTERS, block, *out_lent,
                BH_CAP_RIGHT_MEMORY_MAP | BH_CAP_RIGHT_DELEGATE); /* mapping needs both */
}

static void stop_belt(void) { __atomic_store_n(&g_stop->stop, 1U, __ATOMIC_RELEASE); }

static bool end_group(void) {
    bool ended = true;
    for (uint32_t i = PROGRAMS; i > 0U; --i) {
        part_t *part = &g_parts[i - 1U];
        if (!part->is_running) continue;
        if (part->registers_cap != 0U && bh_shared_close(part->registers_cap) != 0) ended = false;
        part->registers_cap = 0U;
        if (!rt_end(&part->program)) ended = false;
        else part->is_running = false;
    }
    return ended;
}

static bool start_group(void) {
#if BH_BUDGET_REQUIRED
    g_missed = g_missed_logged = 0U;
#endif
    for (uint32_t i = 0; i < PROGRAMS; ++i) {
        part_t *part = &g_parts[i];
        *part = (part_t){0};
        if (!rt_launch_module(g_images[i].module, g_images[i].id, false, 0U, &part->program)) return false;
        part->is_running = true;
        if (!rt_admit(&part->program, g_images[i].priority, g_images[i].budget_us, CYCLE_US)) return false;
    }
    const rt_program_t *actuator = &g_parts[ACTUATOR].program;
    const rt_program_t *controller = &g_parts[CONTROLLER].program;
    const rt_program_t *hub = &g_parts[HUB].program;
    return lend(actuator, DRIVE, true, &g_parts[ACTUATOR].registers_cap) &&
           tell(actuator, BH_MACHINE_LINK_CONTROLLER, controller->process_id, 0U, 0U) &&
           tell(controller, BH_MACHINE_LINK_SEND_TO, hub->process_id, actuator->send_cap,
                BH_CAP_RIGHT_ENDPOINT_SEND) &&
           lend(hub, SENSOR, false, &g_parts[HUB].registers_cap) &&
#if BH_CONVEYOR_ASKS
           tell(controller, BH_MACHINE_LINK_ASK, hub->process_id, hub->send_cap, BH_CAP_RIGHT_ENDPOINT_SEND);
#else
           tell(hub, BH_MACHINE_LINK_SEND_TO, 0U, controller->send_cap, BH_CAP_RIGHT_ENDPOINT_SEND);
#endif
}

static void part_failed(uint32_t i, int32_t status) {
    char text[] = " ended by itself, status 0000\n";
    rt_log("CONVEYOR: ");
    rt_log(g_images[i].module);
    if (status != 0) rt_log_number(text, (uint32_t)status);
    else rt_log(" ended\n");
    bh_supervision_ended(&g_group, rt_now_ns());
}

/* The group is alive when each of its programs reported */
static void hear_group(void) {
    bool all = true;
    for (uint32_t i = 0; i < PROGRAMS; ++i) {
        part_t *part = &g_parts[i];
        if (!part->is_running) return;
        uint32_t type = 0;
        int32_t status = 0;
        for (uint32_t n = 0; n < MAX_REPORTS_AT_ONCE && rt_report_status(&part->program, 0, &type, &status); ++n) {
            if (type != BH_BOOTSTRAP_EVENT_READY) continue;
            part->reported = true;
            if (i != CONTROLLER) continue;
            g_answer_reports++;
            if ((uint32_t)status > ANSWER_LATE_US) g_late_reports++;
            if ((uint32_t)status > g_longest_answer_us) g_longest_answer_us = (uint32_t)status;
        }
        if (type == BH_BOOTSTRAP_EVENT_FAILED || !rt_is_running(&part->program)) {
            part_failed(i, status);
            return;
        }
        if (!part->reported) all = false;
    }
#if BH_BUDGET_REQUIRED
    hear_deadlines();
#endif
    if (!all) return;
    bh_supervision_heartbeat(&g_group, rt_now_ns());
    for (uint32_t i = 0; i < PROGRAMS; ++i) g_parts[i].reported = false;
}

bool rt_conveyor_poll(void) {
    uint32_t type = 0;
    for (uint32_t n = 0; n < MAX_REPORTS_AT_ONCE && rt_report(&g_simulator, 0, &type); ++n) {}
    hear_group();
    bh_supervision_action_t action;
    while ((action = bh_supervision_next(&g_group, rt_now_ns())) != BH_SUPERVISE_NOTHING) {
        switch (action) {
        case BH_SUPERVISE_SAFE_STATE:
            stop_belt();
            break;
        case BH_SUPERVISE_START:
            bh_supervision_started(&g_group, start_group(), rt_now_ns());
            break;
        case BH_SUPERVISE_END:
            if (!end_group()) return false;
            break;
        case BH_SUPERVISE_GIVE_UP:
            rt_log("CONVEYOR: the programs failed too often, the belt stays off\n");
            break;
        case BH_SUPERVISE_RESTART_MACHINE:
        case BH_SUPERVISE_NOTHING:
            return false;
        }
    }
    return true;
}

static bool start_simulator(void) {
    void *stop = NULL;
    void *watch = NULL;
    if (!rt_launch_module("services/conveyor_simulator", BH_MACHINE_ID_CONVEYOR, false, 0U, &g_simulator) ||
        !rt_admit(&g_simulator, SIMULATOR_PRIORITY, SIMULATOR_BUDGET_US, CYCLE_US)) return false;
    for (uint32_t block = 0; block < BLOCKS; ++block) {
        uint32_t lent = 0;
        if (bh_shared_create(rt_self_process_cap(), BH_MACHINE_REGISTERS_LENGTH, &g_blocks[block]) != 0 ||
            !lend(&g_simulator, block, block >= SENSOR, &lent)) return false;
    }
    if (bh_shared_map(rt_self_process_cap(), g_blocks[STOP], BH_MACHINE_REGISTERS_ADDRESS,
                      BH_MACHINE_REGISTERS_LENGTH, BH_VM_PROT_READ | BH_VM_PROT_WRITE, &stop) != 0 ||
        bh_shared_map(rt_self_process_cap(), g_blocks[WATCH],
                      BH_MACHINE_REGISTERS_ADDRESS + BH_MACHINE_REGISTERS_LENGTH,
                      BH_MACHINE_REGISTERS_LENGTH, BH_VM_PROT_READ, &watch) != 0) return false;
    g_stop = stop;
    g_watch = watch;
    stop_belt();
    return true;
}

/* A simulation that does not get to finish what it writes looks like a belt that was never on */
static bh_conveyor_watch_t look(void) {
    bh_conveyor_watch_t seen;
    for (uint32_t tries = 0; tries < LOOK_TRIES; ++tries) {
        if (bh_conveyor_copy(&g_watch->sequence, g_watch, &seen, sizeof(seen) / 4U)) return seen;
        rt_sleep(1U);
    }
    return (bh_conveyor_watch_t){0};
}

static bool pause_and_poll(void) {
    rt_watchdog_kick();
    rt_sleep(POLL_TICKS);
    return rt_conveyor_poll();
}

/* What the button for the release does: only after this the belt may run */
static bool release_belt(void) {
    if (g_group.state != BH_SERVICE_RUNNING) return false;
    __atomic_store_n(&g_stop->stop, 0U, __ATOMIC_RELEASE);
    return tell(&g_parts[ACTUATOR].program, BH_MACHINE_LINK_START, 0U, 0U, 0U);
}

/* Releases the belt and waits for its speed. A simulation that was held up can stop the belt
 * meanwhile, as it should, and then it is released once more. */
static bool run_belt(void) {
    const uint64_t start = rt_now_ns();
    uint64_t released = 0;
    for (;;) {
        const uint64_t now = rt_now_ns();
        if (now - start > START_LIMIT_NS || g_group.state == BH_SERVICE_GIVEN_UP) return false;
        const bh_conveyor_watch_t seen = look();
        if (seen.speed_um_s > TOO_FAST_UM_S) return false;
        if (seen.drive_is_on != 0U && seen.speed_um_s >= FAST_ENOUGH_UM_S) return true;
        if (seen.drive_is_on == 0U && (released == 0U || now - released > STAYS_OFF_NS) && release_belt())
            released = now;
        if (!pause_and_poll()) return false;
    }
}

typedef enum { SENSOR_STOPS, SENSOR_LIES, HUB_ENDS, CONTROLLER_ENDS, ACTUATOR_ENDS, FAULTS } fault_t;

static bool inject(fault_t fault) {
    static const uint32_t parts[FAULTS] = {[HUB_ENDS] = HUB, [CONTROLLER_ENDS] = CONTROLLER,
                                           [ACTUATOR_ENDS] = ACTUATOR};
    if (fault == SENSOR_STOPS || fault == SENSOR_LIES) {
        __atomic_store_n(&g_stop->sensor_fault, fault == SENSOR_STOPS ? BH_CONVEYOR_SENSOR_STOPS
                                                                      : BH_CONVEYOR_SENSOR_LIES, __ATOMIC_RELEASE);
        return true;
    }
    return rt_kill(&g_parts[parts[fault]].program);
}

/* One fault while the belt runs. The supervisor does nothing about it until the drive is off,
 * because the programs that are left, and the drive, must manage without it. */
static bool stops_after(fault_t fault, uint32_t failures, uint32_t *out_ms) {
    if (!run_belt()) return false;
    const uint64_t failed = rt_now_ns();
    if (look().drive_is_on == 0U || !inject(fault)) return false;
    bh_conveyor_watch_t seen;
    while ((seen = look()).drive_is_on != 0U) {
        if (rt_now_ns() - failed > STOP_LIMIT_NS) return false;
        rt_sleep(1U);
    }
    if (seen.changed_ns < failed || seen.changed_ns - failed > STOP_LIMIT_NS) return false;
    *out_ms = rt_ns_to_ms(seen.changed_ns - failed);

    /* The programs come back, the sensor works again, and the belt still stays off */
    __atomic_store_n(&g_stop->sensor_fault, BH_CONVEYOR_SENSOR_WORKS, __ATOMIC_RELEASE);
    const uint64_t stopped = seen.changed_ns;
    uint64_t ready = 0;
    do {
        if (!pause_and_poll()) return false;
        const uint64_t now = rt_now_ns();
        if (now - stopped > STANDSTILL_LIMIT_NS) return false;
        seen = look();
        if (seen.drive_is_on != 0U || seen.changed_ns != stopped) return false;
        if (ready == 0U && seen.speed_um_s == 0 && g_group.state == BH_SERVICE_RUNNING) ready = now;
    } while (ready == 0U || rt_now_ns() - ready < STAYS_OFF_NS);
    return g_group.failures == failures;
}

#if BH_BUDGET_REQUIRED
/* ---- Other programs take all the time that they can get, and the belt runs on ---- */

#define LOAD_NS (2000U * NS_PER_MS)
#if BH_CONVEYOR_ASKS
#define ASKERS 3U
#else
#define ASKERS 0U
#endif
#define LOADS (ASKERS != 0U ? 1U + ASKERS : 2U) /* 2 are all that a small kernel has message endpoints for */
enum {
    LOAD_COMPUTES,
#if BH_CONVEYOR_ASKS
    LOAD_ASKS,
#endif
    LOAD_CALLS, LOAD_ROUNDS
};
/* An emulator on a busy computer can be held up itself. Then the supervisor, which goes first, is late
 * too, and that stop of the belt says nothing. */
#define LOAD_TRIES 3U
#define HELD_UP_NS (30U * NS_PER_MS)
#define STEP_HELD_UP 11U
/* More urgent than all programs of the machine */
#define LOAD_PRIORITY (BH_PROCESS_PRIORITY_TASK + 4U)
#ifndef BH_CONVEYOR_LOAD_US
#define BH_CONVEYOR_LOAD_US 4000U
#endif
/* The supervisor sleeps for POLL_TICKS between two rounds. It must not be kept from its work. */
#define SUPERVISOR_LIMIT_NS (200U * NS_PER_MS)

typedef struct { rt_program_t program; bh_share_parent_t as_parent; } load_t;

static bool launch_load(uint32_t role, uint32_t cpu, load_t *out) {
    if (!rt_launch(role, BH_BOOTSTRAP_ON_CPU(cpu), &out->program)) return false;
    out->as_parent = (bh_share_parent_t){.self_process_cap = rt_self_process_cap(),
        .process_cap = out->program.process_cap, .event_cap = out->program.event_cap,
        .send_cap = out->program.send_cap, .child_home = cpu};
    return bh_share_child_says(&out->as_parent, 0U);
}

/* The machine with the first load, by the calculation of rt_response.h */
static bool fits(void) {
    bh_rt_program_t plan[PROGRAMS + 2U] = {
        {LOAD_PRIORITY, BH_CONVEYOR_LOAD_US, CYCLE_US, CYCLE_US, 0U, 0U, 0U},
        {SIMULATOR_PRIORITY, SIMULATOR_BUDGET_US, CYCLE_US, CYCLE_US, 0U, 0U, 0U}};
    for (uint32_t i = 0; i < PROGRAMS; ++i)
        plan[2U + i] = (bh_rt_program_t){g_images[i].priority, g_images[i].budget_us, CYCLE_US, CYCLE_US, 0U, 0U, 0U};
#if BH_CONVEYOR_ASKS
    static const uint32_t others_us[ASKERS] = {HUB_ANSWER_US, HUB_ANSWER_US, HUB_ANSWER_US};
    if (bh_rt_request_us(HUB_ANSWER_US, others_us, ASKERS) > CONTROLLER_BUDGET_US - 1000U) return false;
#endif
    return bh_rt_all_in_time(plan, PROGRAMS + 2U, BH_BUDGET_KERNEL_US);
}

/* The first load is real-time work with a budget. The others work in the background: they compute,
 * make system calls, or ask the sensor hub. Returns the step that failed, or 0. */
static uint32_t start_loads(load_t loads[LOADS], uint32_t kind, uint32_t *out_count) {
    const uint32_t cpu = rt_home_cpu();
    uint32_t role = kind == LOAD_CALLS ? BH_RT_TASK_ROLE_CALLS : BH_RT_TASK_ROLE_RUNAWAY;
    *out_count = 2U;
#if BH_CONVEYOR_ASKS
    if (kind == LOAD_ASKS) {
        role = BH_RT_TASK_ROLE_ASKS;
        *out_count = LOADS;
    }
#endif
    if (!fits()) return 12U;
    if (!launch_load(BH_RT_TASK_ROLE_RUNAWAY, cpu, &loads[0])) return 1U;
    for (uint32_t i = 1U; i < *out_count; ++i)
        if (!launch_load(role, rt_background_cpu(), &loads[i])) return 1U;
    const uint32_t urgent = loads[0].program.process_cap;
    /* Nobody gets a real-time priority without a budget, or a budget that others already have */
    if (bh_budget_start(&loads[1].as_parent, LOAD_PRIORITY) ||
        bh_budget_give(urgent, cpu, BH_BUDGET_PERIOD_US / 2U + 1000U) != BH_ERR_RESOURCE_EXHAUSTED) return 2U;
    if (bh_budget_give(urgent, cpu, BH_CONVEYOR_LOAD_US) != 0) return 3U;
#if BH_CONVEYOR_ASKS
    if (kind == LOAD_ASKS) {
        static const uint32_t go = BH_BUDGET_MSG_GO;
        for (uint32_t i = 1U; i < LOADS; ++i)
            if (ipc_endpoint_send(loads[i].program.send_cap, &go, sizeof(go), SEND_TICKS,
                                  g_parts[HUB].program.send_cap, BH_CAP_RIGHT_ENDPOINT_SEND) != 0) return 4U;
        return bh_budget_start(&loads[0].as_parent, LOAD_PRIORITY) ? 0U : 4U;
    }
#endif
    return bh_budget_start(&loads[1].as_parent, BH_PROGRAM_PRIORITY) &&
           bh_budget_start(&loads[0].as_parent, LOAD_PRIORITY) ? 0U : 4U;
}

static uint32_t run_with_loads(const load_t loads[LOADS], uint32_t failures, uint32_t *out_late_ms) {
    const uint32_t cpu = rt_home_cpu();
    bh_process_periods_t before, after;
    if (bh_budget_watch(&loads[0].as_parent, cpu, 0U, &before) != 0) return 5U;
    const uint64_t start = rt_now_ns();
    uint64_t last = start, longest = 0U;
    while (last - start < LOAD_NS) {
        if (!pause_and_poll()) return 6U;
        const uint64_t now = rt_now_ns();
        if (now - last > longest) longest = now - last;
        last = now;
        const bh_conveyor_watch_t seen = look();
        if (g_group.failures != failures) return 7U;
        if (seen.drive_is_on == 0U) return longest > HELD_UP_NS ? STEP_HELD_UP : 8U; /* the belt stopped */
    }
    *out_late_ms = rt_ns_to_ms(longest);
    if (longest > SUPERVISOR_LIMIT_NS) return STEP_HELD_UP;
    if (bh_budget_watch(&loads[0].as_parent, cpu, 0U, &after) != 0) return 5U;
#if BH_CONVEYOR_ASKS
    /* Both versions of the numbers say the same, and neither takes the size of the other one */
    if (rt_budget_used_up(&loads[0].program) - after.budgets_used_up > 2U ||
        rt_loans_used_up(&loads[0].program) != 0U) return 13U;
    after.version = BH_PROCESS_PERIODS_ABI_VERSION_2;
    if (rt_invoke(loads[0].program.process_cap, BH_PROCESS_OP_END_PERIOD, &after, NULL) !=
        BH_ERR_INVALID_ARGUMENT) return 14U;
#endif
    /* The load was there: it had its whole budget in most periods */
    return after.budgets_used_up - before.budgets_used_up >= LOAD_NS / (CYCLE_US * 1000U) / 2U ? 0U : 9U;
}

#if BH_BUDGET_REQUIRED
/* The controller computes for two periods and a half once. The supervisor has to hear of two missed
 * deadlines, and the belt runs on, because the limits of the machine allow for more. */
#define LATE_US (2U * CYCLE_US + CYCLE_US / 2U)
#define LATE_PERIODS 2U
#define LATE_LIMIT_NS (200U * NS_PER_MS)
static bool hears_missed_deadlines(uint32_t failures) {
    for (uint32_t tries = 0; tries < LOAD_TRIES; ++tries) {
        if (!run_belt()) return false;
        const uint32_t before = rt_missed_deadlines(&g_parts[CONTROLLER].program);
        const uint64_t start = rt_now_ns();
        uint64_t last = start, longest = 0U;
        if (!tell(&g_parts[CONTROLLER].program, BH_MACHINE_LINK_BE_LATE, LATE_US, 0U, 0U)) return false;
        do {
            if (!pause_and_poll() || g_group.failures != failures) return false;
            const uint64_t now = rt_now_ns();
            if (now - last > longest) longest = now - last;
            last = now;
        } while (g_missed - before < LATE_PERIODS && last - start < LATE_LIMIT_NS);
        if (g_missed - before >= LATE_PERIODS && look().drive_is_on != 0U) {
            char text[] = "CONVEYOR: CONTROLLER_LATE, 0000 missed deadlines";
            char after[] = " seen after 0000 ms, the belt runs on\n";
            rt_log_number(text, g_missed - before);
            rt_log_number(after, rt_ns_to_ms(last - start));
            return true;
        }
        if (longest <= HELD_UP_NS) return false; /* otherwise the emulator was held up */
    }
    return false;
}
#endif

/* Several rounds, so that each one needs what the last one gave back. In the last one a program of
 * the machine fails too, and is started again meanwhile. */
static bool withstands_loads(uint32_t failures) {
    for (uint32_t round = 0; round < LOAD_ROUNDS; ++round) {
        load_t loads[LOADS];
        uint32_t late_ms = 0, off_ms = 0, count = 0;
        if (!run_belt()) return false;
        uint32_t step = start_loads(loads, round, &count);
#if BH_CONVEYOR_ASKS
        const uint32_t ran_out = rt_loans_used_up(&g_parts[CONTROLLER].program);
        g_longest_answer_us = g_answer_reports = g_late_reports = 0U;
#endif
        if (step == 0U) step = run_with_loads(loads, failures, &late_ms);
        for (uint32_t tries = 1U; step == STEP_HELD_UP && tries < LOAD_TRIES && run_belt(); ++tries)
            step = run_with_loads(loads, failures, &late_ms);
        if (step == 0U && round + 1U == LOAD_ROUNDS && !stops_after(CONTROLLER_ENDS, ++failures, &off_ms)) step = 10U;
        if (step != 0U) {
            char text[] = "RT_SUPERVISOR_ERROR: the machine did not withstand the load, step 0000\n";
            rt_log_number(text, step);
            return false;
        }
        char text[] = "CONVEYOR: LOADED, supervisor back after at most 0000 ms\n";
        rt_log_number(text, late_ms);
        if (off_ms != 0U) {
            char ended[] = "CONVEYOR: LOADED_CONTROLLER_ENDS, drive off after 0000 ms\n";
            rt_log_number(ended, off_ms);
        }
#if BH_CONVEYOR_ASKS
        if (round != LOAD_CALLS) {
            char answer[] = "CONVEYOR: LOADED, the hub answered the controller after at most 0000 us\n";
            rt_log_number(answer, g_longest_answer_us);
            char late[] = "CONVEYOR: LOADED, more than 5 ms in 0000 reports";
            char all[] = " of 0000\n";
            rt_log_number(late, g_late_reports);
            rt_log_number(all, g_answer_reports);
            char loans[] = "CONVEYOR: LOADED, its time ran out in 0000 periods while the hub worked for it\n";
            rt_log_number(loans, rt_loans_used_up(&g_parts[CONTROLLER].program) - ran_out);
        }
        if (round == LOAD_ASKS) rt_log("CONVEYOR: LOADED, others asked the sensor hub too\n");
#endif
        for (uint32_t i = 0; i < count; ++i) if (!rt_end(&loads[i].program)) return false;
    }
    return true;
}
#endif

static bool begin(void) {
    static const bh_service_policy_t policy = {
        .service_class = BH_SERVICE_CRITICAL, .escalation = BH_ESCALATE_SAFE_STATE,
        .start_ns = 10000U * NS_PER_MS, .heartbeat_ns = 100U * NS_PER_MS, .allowed_misses = 9U,
        .max_restarts = 4U, .window_ns = 60000U * NS_PER_MS,
        .first_backoff_ns = 10U * NS_PER_MS, .max_backoff_ns = 1000U * NS_PER_MS};
    return bh_supervision_init(&g_group, 1U, &policy) && start_simulator() && run_belt();
}

bool rt_conveyor_runs(void) { return look().drive_is_on != 0U; }

bool rt_conveyor_start(void) { return begin(); }

bool rt_conveyor_run(void) { return run_belt(); }

uint32_t rt_conveyor_budgets_used_up(void) {
    uint32_t sum = rt_budget_used_up(&g_simulator);
    for (uint32_t i = 0; i < PROGRAMS; ++i)
        if (g_parts[i].is_running) sum += rt_budget_used_up(&g_parts[i].program);
    return sum;
}

bool rt_conveyor_end(void) {
    stop_belt();
    for (uint32_t tick = 0; rt_conveyor_runs(); ++tick) {
        if (tick > LOOK_TRIES) return false;
        rt_sleep(1U);
    }
    return end_group() && rt_end(&g_simulator);
}

bool rt_conveyor_check(void) {
    static char texts[FAULTS][64] = {
        [SENSOR_STOPS] = "CONVEYOR: SENSOR_STOPS, drive off after 0000 ms\n",
        [SENSOR_LIES] = "CONVEYOR: SENSOR_LIES, drive off after 0000 ms\n",
        [HUB_ENDS] = "CONVEYOR: SENSOR_HUB_ENDS, drive off after 0000 ms\n",
        [CONTROLLER_ENDS] = "CONVEYOR: CONTROLLER_ENDS, drive off after 0000 ms\n",
        [ACTUATOR_ENDS] = "CONVEYOR: ACTUATOR_MANAGER_ENDS, drive off after 0000 ms\n"};
    if (!begin()) return false;
    rt_log("CONVEYOR: RUNNING\n");
    for (uint32_t fault = 0; fault < FAULTS; ++fault) {
        uint32_t ms = 0;
        const uint32_t failures = fault >= HUB_ENDS ? fault - HUB_ENDS + 1U : 0U;
        if (!stops_after((fault_t)fault, failures, &ms)) {
            rt_log("RT_SUPERVISOR_ERROR: the belt did not stop as it should: ");
            rt_log(texts[fault]);
            return false;
        }
        rt_log_number(texts[fault], ms);
    }
#if BH_BUDGET_REQUIRED
    if (!hears_missed_deadlines(FAULTS - HUB_ENDS)) {
        rt_log("RT_SUPERVISOR_ERROR: nobody noticed the late controller\n");
        return false;
    }
    if (!withstands_loads(FAULTS - HUB_ENDS)) return false;
#endif
    if (!run_belt()) return false;
    rt_log("CONVEYOR: SAFE\n");
    return true;
}
