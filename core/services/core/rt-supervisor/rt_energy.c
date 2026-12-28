#include "rt_energy.h"

#include <stddef.h>
#include <stdint.h>

#include "energy_link.h"
#include "ipc_user.h"
#include "rt_programs.h"

#define SEND_TICKS 1000U
#define DONE_STATUS 99
#define ENERGY_LIMIT_NS (20000ULL * 1000000ULL) /* 20 s in the simulation */

static bool tell(const rt_program_t *program, uint32_t kind, uint64_t value,
                 uint32_t cap, uint64_t rights) {
    const bh_energy_link_t link = {
        .version = BH_ENERGY_LINK_VERSION,
        .kind = kind,
        .value = value,
    };
    return ipc_endpoint_send(program->send_cap, &link, sizeof(link), SEND_TICKS, cap,
                             (uint32_t)rights) == 0;
}

bool rt_energy_check(void) {
    uint32_t meter_send = 0U;
    uint32_t meter_recv = 0U;
    uint32_t logger_send = 0U;
    uint32_t logger_recv = 0U;
    if (ipc_endpoint_create(&meter_send, &meter_recv) != 0 ||
        ipc_endpoint_create(&logger_send, &logger_recv) != 0) {
        return false;
    }

    rt_program_t meter;
    rt_program_t logger;
    if (!rt_launch_module(BH_ENERGY_METER_MODULE, BH_ENERGY_ID_METER_SIMULATOR, false, 0U, &meter) ||
        !rt_launch_module(BH_ENERGY_LOGGER_MODULE, BH_ENERGY_ID_LOGGER, false, 0U, &logger)) {
        return false;
    }

    /* The logger sends requests on meter_send; the meter receives them on
     * meter_recv. The meter sends replies on logger_send; the logger receives
     * them on logger_recv. Each program also learns who the other one is, so a
     * message from any other process is never used. */
    if (!tell(&meter, BH_ENERGY_LINK_RECV_CAP, 0U, meter_recv,
              BH_CAP_RIGHT_ENDPOINT_RECEIVE) ||
        !tell(&meter, BH_ENERGY_LINK_SEND_CAP, 0U, logger_send,
              BH_CAP_RIGHT_ENDPOINT_SEND) ||
        !tell(&meter, BH_ENERGY_LINK_PEER, logger.process_id, 0U, 0U) ||
        !tell(&logger, BH_ENERGY_LINK_SEND_CAP, 0U, meter_send,
              BH_CAP_RIGHT_ENDPOINT_SEND) ||
        !tell(&logger, BH_ENERGY_LINK_RECV_CAP, 0U, logger_recv,
              BH_CAP_RIGHT_ENDPOINT_RECEIVE) ||
        !tell(&logger, BH_ENERGY_LINK_PEER, meter.process_id, 0U, 0U)) {
        return false;
    }

    bool done = false;
    const uint64_t start = rt_now_ns();
    while (!done) {
        if (rt_now_ns() - start > ENERGY_LIMIT_NS || !rt_is_running(&meter) ||
            !rt_is_running(&logger)) {
            return false;
        }
        uint32_t type = 0U;
        int32_t status = 0;
        while (rt_report_status(&logger, 0U, &type, &status)) {
            if (type == BH_BOOTSTRAP_EVENT_FAILED) {
                char text[] = "ENERGY: LOGGER FAILED step 0000\n";
                rt_log_number(text, (uint32_t)status);
                return false;
            }
            if (type == BH_BOOTSTRAP_EVENT_READY && status == DONE_STATUS) done = true;
        }
        (void)rt_report(&meter, 0U, &type); /* drain progress reports */
        if (!done) rt_sleep(1U);
    }

    /* Both programs are still separate, live processes. They are left running:
     * the logger keeps polling once per second and sleeps between polls. */
    return rt_is_running(&meter) && rt_is_running(&logger);
}
