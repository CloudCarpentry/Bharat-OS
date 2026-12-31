#include <machine_link.h>
#include "rt_conveyor.h"
#include "rt_programs.h"

/* Looks after the simulated machine of a product that also runs other programs. Where the machine is
 * all there is, rt-supervisor does the same. Here init starts this program without any right to
 * real-time work, gives it a time budget on one CPU, and then says START. The programs of the machine
 * get their budgets out of this one, so that together they never have more. */

#define START_TICKS 10000U
#define POLL_TICKS 5U
#define HELD_UP_NS (30ULL * 1000000ULL)
#define HELD_UP_COUNTS_NS (300ULL * 1000000ULL)

static bool receives(bh_machine_program_t *self, uint32_t kind, uint64_t ticks, uint64_t *out_value) {
    bh_machine_message_t message;
    uint64_t sender = 0;
    uint32_t cap = 0;
    const uint32_t length = bh_machine_receive(self, ticks, &message, &sender, &cap);
    if (cap != 0U) (void)ipc_endpoint_close(cap);
    if (!bh_machine_is_link(self, &message, length, sender) || message.link.kind != kind) return false;
    *out_value = message.link.value;
    return true;
}

void _start(const bharat_user_startup_t *startup) {
    bh_machine_program_t self = bh_machine_begin(startup);
    uint64_t value = 0;
    rt_programs_begin(&startup->bootstrap);
    bh_machine_report(&self, BH_BOOTSTRAP_EVENT_READY, BH_MACHINE_WAITS);
    if (!receives(&self, BH_MACHINE_LINK_START, START_TICKS, &value)) bh_machine_stop(&self, 2);
    if (!(value == BH_MACHINE_START_AND_CHECK ? rt_conveyor_check() : rt_conveyor_start()))
        bh_machine_stop(&self, 3);

    uint64_t last = bh_machine_now(), held_up = 0;
    uint32_t used_up = rt_conveyor_budgets_used_up();
    while (!receives(&self, BH_MACHINE_LINK_END, POLL_TICKS, &value)) {
        if (!rt_conveyor_poll()) bh_machine_stop(&self, 4);
        const uint64_t now = bh_machine_now();
        const bool runs = rt_conveyor_runs();
        const bool reports = !runs || self.reported_ns == 0U || now - self.reported_ns >= BH_MACHINE_REPORT_NS;
        const uint32_t used_up_now = reports ? rt_conveyor_budgets_used_up() : used_up;
        /* This program goes before those of the machine. If it was late, they had no chance. And time
         * that an emulator takes away from a program counts as used by it, so that it has to rest. */
        if (now - last > HELD_UP_NS || used_up_now > used_up) held_up = now;
        last = now;
        used_up = used_up_now;
        if (!runs && held_up != 0U && now - held_up < HELD_UP_COUNTS_NS) {
            if (!rt_conveyor_run()) bh_machine_stop(&self, 6);
            bh_machine_report(&self, BH_BOOTSTRAP_EVENT_READY, BH_MACHINE_HELD_UP);
            last = bh_machine_now();
            continue;
        }
        /* At once when the belt stops, and otherwise from time to time */
        if (!reports) continue;
        self.reported_ns = now;
        bh_machine_report(&self, BH_BOOTSTRAP_EVENT_READY, runs ? BH_MACHINE_BELT_RUNS : BH_MACHINE_BELT_STANDS);
    }
    if (!rt_conveyor_end()) bh_machine_stop(&self, 5);
    bh_machine_report(&self, BH_BOOTSTRAP_EVENT_READY, BH_MACHINE_ENDED);
    bh_process_exit(self.process_cap, 0);
}
