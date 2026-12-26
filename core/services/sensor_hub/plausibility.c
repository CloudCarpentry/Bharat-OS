#include "drivers/sensor/sensor_sample.h"
#include <math.h>
#include <stddef.h>

#define MAX_WHEEL_SPEED_JUMP 50.0f // max allowed jump in km/h between fast samples
#define MAX_SENSOR_VALUES    ((uint8_t)(sizeof(((sensor_sample_t *)0)->values) / sizeof(((sensor_sample_t *)0)->values[0])))
#define NUM_WHEELS           4U

static float last_wheel_speed[NUM_WHEELS] = {-1.0f, -1.0f, -1.0f, -1.0f};

void sensor_plausibility_reset(void) {
    for (uint32_t i = 0; i < NUM_WHEELS; i++) {
        last_wheel_speed[i] = -1.0f;
    }
}

int sensor_hub_check_plausibility(sensor_sample_t *sample) {
    if (!sample) {
        return -1;
    }

    sample->plausible = false;

    /* Reject empty or out-of-bounds value arrays before indexing. */
    if (sample->value_count == 0U || sample->value_count > MAX_SENSOR_VALUES) {
        return -1;
    }

    /* Reject NaN / +Inf / -Inf across ALL sensor types. */
    for (uint8_t i = 0; i < sample->value_count; i++) {
        if (!isfinite(sample->values[i])) {
            return -1;
        }
    }

    if (sample->type == SENSOR_TYPE_WHEEL_SPEED) {
        float speed = sample->values[0];
        if (speed < 0.0f) {
            return -1;
        }

        uint32_t wheel_idx = sample->sensor_id % NUM_WHEELS;
        if (last_wheel_speed[wheel_idx] >= 0.0f) {
            float diff = speed - last_wheel_speed[wheel_idx];
            if (diff < 0.0f) {
                diff = -diff;
            }
            if (diff > MAX_WHEEL_SPEED_JUMP) {
                /* Do NOT overwrite baseline with an implausible spike. */
                return -1;
            }
        }
        last_wheel_speed[wheel_idx] = speed;
    }

    sample->plausible = true;
    return 0;
}
