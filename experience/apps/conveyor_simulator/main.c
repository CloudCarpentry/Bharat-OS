#include "conveyor_model.h"
#include <machine_link.h>

/* The simulated machine. It gets four blocks of registers, numbered as below, and plays the
 * part of the hardware: nothing here is code of a product. */
enum { DRIVE, STOP, SENSOR, WATCH, BLOCKS };

#define STEP_TICKS 5U
#define NONSENSE_UM_S 2000000000

void _start(const bharat_user_startup_t *startup) {
    bh_machine_program_t self = bh_machine_begin(startup);
    void *blocks[BLOCKS] = {0};
    for (uint32_t mapped = 0; mapped < BLOCKS;) {
        bh_machine_message_t message;
        uint64_t sender = 0;
        uint32_t cap = 0;
        const uint32_t length = bh_machine_receive(&self, 1000U, &message, &sender, &cap);
        if (!bh_machine_is_link(&self, &message, length, sender) ||
            message.link.kind != BH_MACHINE_LINK_REGISTERS || message.link.value >= BLOCKS ||
            blocks[message.link.value] != NULL) bh_machine_stop(&self, 2);
        const uint32_t block = (uint32_t)message.link.value;
        const uint64_t protection = block >= SENSOR ? BH_VM_PROT_READ | BH_VM_PROT_WRITE : BH_VM_PROT_READ;
        if (bh_shared_map(self.process_cap, cap, BH_MACHINE_REGISTERS_ADDRESS +
                          (uint64_t)block * BH_MACHINE_REGISTERS_LENGTH, BH_MACHINE_REGISTERS_LENGTH,
                          protection, &blocks[block]) != 0) bh_machine_stop(&self, 3);
        ++mapped;
    }

    const bh_conveyor_drive_t *drive = blocks[DRIVE];
    const bh_conveyor_stop_t *stop = blocks[STOP];
    bh_conveyor_sensor_t *sensor = blocks[SENSOR];
    bh_conveyor_watch_t *watch = blocks[WATCH];
    bh_conveyor_model_t belt = {0};
    for (;;) {
        const uint64_t now = bh_machine_now();
        const bh_conveyor_drive_t wanted = {.power = __atomic_load_n(&drive->power, __ATOMIC_RELAXED),
                                            .alive = __atomic_load_n(&drive->alive, __ATOMIC_ACQUIRE)};
        bh_conveyor_step(&belt, &wanted, __atomic_load_n(&stop->stop, __ATOMIC_ACQUIRE) != 0U, now);

        const uint32_t fault = __atomic_load_n(&stop->sensor_fault, __ATOMIC_RELAXED);
        if (fault != BH_CONVEYOR_SENSOR_STOPS) {
            const bh_conveyor_sensor_t measured = {.time_ns = now,
                .speed_um_s = fault == BH_CONVEYOR_SENSOR_LIES ? NONSENSE_UM_S : belt.speed_um_s};
            bh_conveyor_publish(&sensor->sequence, &measured, sensor, sizeof(measured) / 4U);
        }
        const bh_conveyor_watch_t seen = {.drive_is_on = belt.drive_is_on, .changed_ns = belt.changed_ns,
                                          .speed_um_s = belt.speed_um_s};
        bh_conveyor_publish(&watch->sequence, &seen, watch, sizeof(seen) / 4U);
        bh_machine_alive(&self, now);
        (void)bh_syscall(SYSCALL_SCHED_SLEEP, STEP_TICKS, 0, 0, 0, 0, 0);
    }
}
