#include "conveyor_model.h"

/* The time in which the belt gets about two thirds of the way to a new speed */
#define DELAY_US 200000
#define LONGEST_STEP_US 50000

void bh_conveyor_step(bh_conveyor_model_t *belt, const bh_conveyor_drive_t *drive, bool stop,
                      uint64_t now_ns) {
    if (!belt->started) {
        /* Off until somebody writes to the drive after this */
        *belt = (bh_conveyor_model_t){.started = true, .last_alive = drive->alive,
                                      .now_ns = now_ns, .changed_ns = now_ns};
        return;
    }
    if (drive->alive != belt->last_alive) {
        belt->last_alive = drive->alive;
        belt->alive_ns = now_ns;
    }
    const bool heard = belt->alive_ns != 0U && now_ns - belt->alive_ns <= BH_CONVEYOR_DRIVE_TIMEOUT_NS;
    const bool on = !stop && heard && drive->power != 0U && drive->power <= BH_CONVEYOR_FULL_DRIVE;
    if (on != belt->drive_is_on) {
        belt->drive_is_on = on;
        belt->changed_ns = now_ns;
    }

    const uint64_t passed_ns = now_ns - belt->now_ns;
    belt->now_ns = now_ns;
    const int32_t step_us = passed_ns > LONGEST_STEP_US * 1000ULL ? LONGEST_STEP_US
                                                                  : (int32_t)((uint32_t)passed_ns / 1000U);
    const int32_t wanted = on ? (int32_t)drive->power * (BH_CONVEYOR_FULL_SPEED_UM_S / (int32_t)BH_CONVEYOR_FULL_DRIVE) : 0;
    /* At most 1000 * 250: the product fits */
    belt->speed_um_s += (wanted - belt->speed_um_s) / 1000 * (step_us / 100) / (DELAY_US / 100000);
    if (!on && belt->speed_um_s < 2000) belt->speed_um_s = 0; /* friction */
}
