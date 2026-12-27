#include "belt_control.h"

void bh_belt_sample(bh_belt_control_t *belt, const bh_sensor_sample_t *sample, uint64_t now_ns) {
    if (sample->sensor != belt->sensor) return;
    if (sample->flags != BH_SENSOR_SAMPLE_VALID || sample->type != BH_SENSOR_SPEED ||
        sample->value_count != 1U || !__builtin_isfinite(sample->values[0]) ||
        sample->timestamp_ns == 0U || sample->timestamp_ns > now_ns) {
        belt->sample_ns = 0U;
        return;
    }
    if (sample->timestamp_ns <= belt->sample_ns) return;
    belt->sample_ns = sample->timestamp_ns;
    belt->speed = sample->values[0];
}

bh_actuator_command_t bh_belt_command(const bh_belt_control_t *belt, uint64_t now_ns) {
    bh_actuator_command_t command = {.abi_version = BH_ACTUATOR_ABI_VERSION, .request_id = now_ns,
                                     .flags = BH_ACTUATOR_COMMAND_DISARM};
    if (belt->sample_ns == 0U || now_ns < belt->sample_ns ||
        now_ns - belt->sample_ns > belt->max_age_ns) return command;
    float power = belt->target / belt->full_speed + (belt->target - belt->speed) * belt->gain;
    if (!(power > 0.0f)) power = 0.0f;
    if (power > 1.0f) power = 1.0f;
    command.flags = BH_ACTUATOR_COMMAND_NORMALIZED;
    command.request_id = belt->sample_ns;
    command.value = power;
    return command;
}
