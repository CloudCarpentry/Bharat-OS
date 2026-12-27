#include "belt_control.h"
#include <conveyor_registers.h>
#include <machine_link.h>

#define BELT_SPEED_M_S 0.5f

void _start(const bharat_user_startup_t *startup) {
    bh_machine_program_t self = bh_machine_begin(startup);
    bh_belt_control_t belt = {.target = BELT_SPEED_M_S,
        .full_speed = (float)BH_CONVEYOR_FULL_SPEED_UM_S / 1000000.0f, .gain = 0.5f,
        .sensor = BH_MACHINE_ID_CONVEYOR, .max_age_ns = BH_MACHINE_SAMPLE_AGE_NS};
    uint64_t hub = 0; /* whose samples count */
    uint32_t drive_cap = 0;

    for (;;) {
        bh_machine_message_t message;
        uint64_t sender = 0;
        uint32_t cap = 0;
        const uint32_t length = bh_machine_receive(&self, BH_MACHINE_CYCLE_TICKS, &message, &sender, &cap);
        const uint64_t now = bh_machine_now();
        bool kept = false;
        if (bh_machine_is_link(&self, &message, length, sender)) {
            if (message.link.kind == BH_MACHINE_LINK_SEND_TO && drive_cap == 0U) {
                drive_cap = cap;
                hub = message.link.value;
                kept = true;
            }
        } else if (length == sizeof(message.sample) && sender != 0U && sender == hub) {
            bh_belt_sample(&belt, &message.sample, now);
        }
        if (cap != 0U && !kept) (void)ipc_endpoint_close(cap);

        if (drive_cap != 0U) {
            const bh_actuator_command_t command = bh_belt_command(&belt, now);
            (void)ipc_endpoint_send(drive_cap, &command, sizeof(command), 0, 0, 0);
        }
        bh_machine_alive(&self, now);
    }
}
