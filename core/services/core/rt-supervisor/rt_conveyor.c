#include "rt_conveyor.h"
#include "rt_programs.h"
#include "rt_watchdog.h"
#include <bharat/uapi/bootstrap/service_launch.h>
#include <conveyor_registers.h>
#include <machine_link.h>
#include <service_supervision.h>
#include <stddef.h>

#define NS_PER_MS 1000000ULL
#define MAX_REPORTS_AT_ONCE 16U
#define SEND_TICKS 1000U
#define POLL_TICKS 5U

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

static const struct { const char *module; uint32_t id; } g_images[PROGRAMS] = {
    [ACTUATOR] = {"services/actuator_manager", BH_MACHINE_ID_ACTUATOR_MANAGER},
    [CONTROLLER] = {"services/machine_controller", BH_MACHINE_ID_CONTROLLER},
    [HUB] = {"services/sensor_hub", BH_MACHINE_ID_SENSOR_HUB},
};

static uint32_t g_blocks[BLOCKS];
static bh_conveyor_stop_t *g_stop;
static const bh_conveyor_watch_t *g_watch;
static rt_program_t g_simulator;
static part_t g_parts[PROGRAMS];
static bh_supervised_service_t g_group;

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
    for (uint32_t i = 0; i < PROGRAMS; ++i) {
        part_t *part = &g_parts[i];
        *part = (part_t){0};
        if (!rt_launch_module(g_images[i].module, g_images[i].id, false, 0U, &part->program)) return false;
        part->is_running = true;
    }
    const rt_program_t *actuator = &g_parts[ACTUATOR].program;
    const rt_program_t *controller = &g_parts[CONTROLLER].program;
    const rt_program_t *hub = &g_parts[HUB].program;
    return lend(actuator, DRIVE, true, &g_parts[ACTUATOR].registers_cap) &&
           tell(actuator, BH_MACHINE_LINK_CONTROLLER, controller->process_id, 0U, 0U) &&
           tell(controller, BH_MACHINE_LINK_SEND_TO, hub->process_id, actuator->send_cap,
                BH_CAP_RIGHT_ENDPOINT_SEND) &&
           lend(hub, SENSOR, false, &g_parts[HUB].registers_cap) &&
           tell(hub, BH_MACHINE_LINK_SEND_TO, 0U, controller->send_cap, BH_CAP_RIGHT_ENDPOINT_SEND);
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
            if (type == BH_BOOTSTRAP_EVENT_READY) part->reported = true;
        }
        if (type == BH_BOOTSTRAP_EVENT_FAILED || !rt_is_running(&part->program)) {
            part_failed(i, status);
            return;
        }
        if (!part->reported) all = false;
    }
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
    if (!rt_launch_module("services/conveyor_simulator", BH_MACHINE_ID_CONVEYOR, false, 0U, &g_simulator)) return false;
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

static bh_conveyor_watch_t look(void) {
    bh_conveyor_watch_t seen = {0};
    while (!bh_conveyor_copy(&g_watch->sequence, g_watch, &seen, sizeof(seen) / 4U)) rt_sleep(1U);
    return seen;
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
static bool stops_after(fault_t fault, uint32_t *out_ms) {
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
    return g_group.failures == (fault >= HUB_ENDS ? (uint32_t)(fault - HUB_ENDS) + 1U : 0U);
}

bool rt_conveyor_check(void) {
    static const bh_service_policy_t policy = {
        .service_class = BH_SERVICE_CRITICAL, .escalation = BH_ESCALATE_SAFE_STATE,
        .start_ns = 10000U * NS_PER_MS, .heartbeat_ns = 100U * NS_PER_MS, .allowed_misses = 9U,
        .max_restarts = 4U, .window_ns = 60000U * NS_PER_MS,
        .first_backoff_ns = 10U * NS_PER_MS, .max_backoff_ns = 1000U * NS_PER_MS};
    static char texts[FAULTS][64] = {
        [SENSOR_STOPS] = "CONVEYOR: SENSOR_STOPS, drive off after 0000 ms\n",
        [SENSOR_LIES] = "CONVEYOR: SENSOR_LIES, drive off after 0000 ms\n",
        [HUB_ENDS] = "CONVEYOR: SENSOR_HUB_ENDS, drive off after 0000 ms\n",
        [CONTROLLER_ENDS] = "CONVEYOR: CONTROLLER_ENDS, drive off after 0000 ms\n",
        [ACTUATOR_ENDS] = "CONVEYOR: ACTUATOR_MANAGER_ENDS, drive off after 0000 ms\n"};
    if (!bh_supervision_init(&g_group, 1U, &policy) || !start_simulator() || !run_belt()) return false;
    rt_log("CONVEYOR: RUNNING\n");
    for (uint32_t fault = 0; fault < FAULTS; ++fault) {
        uint32_t ms = 0;
        if (!stops_after((fault_t)fault, &ms)) {
            rt_log("RT_SUPERVISOR_ERROR: the belt did not stop as it should: ");
            rt_log(texts[fault]);
            return false;
        }
        rt_log_number(texts[fault], ms);
    }
    if (!run_belt()) return false;
    rt_log("CONVEYOR: SAFE\n");
    return true;
}
