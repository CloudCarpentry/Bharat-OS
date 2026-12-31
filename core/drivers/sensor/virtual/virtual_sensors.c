#include "virtual_sensors.h"
#include "virtual_encoder.h"
#include "../replay/sensor_trace_replay.h"

#define BH_VIRTUAL_SAMPLE_PERIOD_NS 10000000ull

void bh_virtual_sensors_init(bh_virtual_sensor_bank_t *bank)
{
    if (bank != 0) {
        bank->timestamp_ns = 0u;
        bank->sequence = 0u;
        bank->replay = 0;
        bank->replay_enabled = 0u;
        bank->encoder_bank = 0;
        bank->encoder_index = 0u;
    }
}

void bh_virtual_sensors_init_with_trace(bh_virtual_sensor_bank_t *bank,
                                       struct bh_sensor_trace_replay *replay)
{
    bh_virtual_sensors_init(bank);
    bh_virtual_sensors_set_trace(bank, replay);
}

void bh_virtual_sensors_set_trace(bh_virtual_sensor_bank_t *bank,
                                  struct bh_sensor_trace_replay *replay)
{
    if (bank == 0) {
        return;
    }
    bank->replay = replay;
    bank->replay_enabled = (replay != 0) ? 1u : 0u;
}

int bh_virtual_sensors_trace_enabled(const bh_virtual_sensor_bank_t *bank)
{
    return (bank != 0 && bank->replay_enabled && bank->replay != 0) ? 1 : 0;
}

void bh_virtual_sensors_bind_encoder(bh_virtual_sensor_bank_t *bank,
                                     struct bh_virtual_encoder_bank *encoder_bank,
                                     uint32_t encoder_index)
{
    if (bank == 0) {
        return;
    }
    bank->encoder_bank = encoder_bank;
    bank->encoder_index = encoder_index;
}

bh_status_t bh_virtual_sensor_read(bh_virtual_sensor_bank_t *bank,
                                   bh_sensor_type_t type,
                                   bh_sensor_sample_t *sample)
{
    uint32_t phase;

    if (bank == 0 || sample == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (type < BH_SENSOR_IMU || type > BH_SENSOR_SPEED) {
        return BH_ERR_NOT_FOUND;
    }

    if (type == BH_SENSOR_SPEED && bank->encoder_bank != 0) {
        uint32_t index = bank->encoder_index % BH_VIRTUAL_ENCODER_COUNT;
        return bh_virtual_encoder_read(&bank->encoder_bank->encoders[index], sample);
    }

    if (bank->replay_enabled && bank->replay != 0) {
        return bh_sensor_trace_replay_read_type(bank->replay, type, sample);
    }

    bank->timestamp_ns += BH_VIRTUAL_SAMPLE_PERIOD_NS;
    bank->sequence++;
    phase = bank->sequence % 20u;
    *sample = (bh_sensor_sample_t){
        .sensor = (bh_sensor_id_t)type,
        .type = (uint32_t)type,
        .timestamp_ns = bank->timestamp_ns,
        .flags = BH_SENSOR_SAMPLE_VALID,
    };

    switch (type) {
    case BH_SENSOR_IMU:
        sample->value_count = 3u;
        sample->values[0] = 3.2f + ((float)phase * 0.01f);
        sample->values[1] = -1.8f;
        sample->values[2] = 128.4f;
        break;
    case BH_SENSOR_GPS:
        sample->value_count = 3u;
        sample->values[0] = 28.6139f;
        sample->values[1] = 77.2090f;
        sample->values[2] = 28.0f;
        break;
    case BH_SENSOR_TEMPERATURE:
        sample->value_count = 1u;
        sample->values[0] = 31.5f;
        break;
    case BH_SENSOR_BATTERY:
        sample->value_count = 2u;
        sample->values[0] = 78.0f - ((float)(bank->sequence / 100u));
        sample->values[1] = 15.2f;
        break;
    case BH_SENSOR_DISTANCE:
        sample->value_count = 1u;
        sample->values[0] = 12.0f + ((float)phase * 0.05f);
        break;
    case BH_SENSOR_SPEED:
        sample->value_count = 1u;
        sample->values[0] = ((float)phase) * 0.5f;
        break;
    default:
        return BH_ERR_NOT_FOUND;
    }
    return BH_OK;
}
void bh_virtual_sensors_bind_trace(struct bh_virtual_sensor_bank *bank,
                                  struct bh_sensor_trace_replay *replay)
{
    bh_virtual_sensors_set_trace(bank, replay);
}
