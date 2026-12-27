#ifndef BHARAT_CONVEYOR_MODEL_H
#define BHARAT_CONVEYOR_MODEL_H

#include <conveyor_registers.h>

/* A belt with a motor: the speed follows the drive with a delay, also when it goes off */
typedef struct {
    bool started;
    uint32_t last_alive;
    uint64_t alive_ns;
    uint64_t now_ns;
    bool drive_is_on;
    uint64_t changed_ns;
    int32_t speed_um_s;
} bh_conveyor_model_t;

void bh_conveyor_step(bh_conveyor_model_t *belt, const bh_conveyor_drive_t *drive, bool stop,
                      uint64_t now_ns);

#endif
