#ifndef BHARAT_BELT_CONTROL_H
#define BHARAT_BELT_CONTROL_H

#include <stdbool.h>
#include <stdint.h>
#include <bharat/uapi/device/actuator.h>
#include <bharat/uapi/device/sensor.h>

/* Keeps a belt at one speed. Only decides: what comes in and goes out is up to the caller. */
typedef struct {
    float target;     /* m/s */
    float full_speed; /* m/s at full power */
    float gain;       /* more power for each m/s that is missing */
    uint32_t sensor;  /* the only one that it listens to */
    uint64_t max_age_ns;
    /* state */
    uint64_t sample_ns; /* time of the last good sample, 0 = there is none */
    float speed;
} bh_belt_control_t;

/* Takes a sample. One that is not good takes away the last good one as well. */
void bh_belt_sample(bh_belt_control_t *belt, const bh_sensor_sample_t *sample, uint64_t now_ns);

/* What to tell the drive now: a power, or to go off because there is no good and new sample.
 * request_id is the time of the sample, from which the actuator manager counts too. */
bh_actuator_command_t bh_belt_command(const bh_belt_control_t *belt, uint64_t now_ns);

#endif
