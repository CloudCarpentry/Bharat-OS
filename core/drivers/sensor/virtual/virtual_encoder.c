#include "virtual_encoder.h"

static uint32_t encoder_cpr(const bh_virtual_encoder_t *encoder)
{
    if (encoder->counts_per_rev == 0u) {
        return BH_VIRTUAL_ENCODER_DEFAULT_CPR;
    }
    return encoder->counts_per_rev;
}

static int32_t wrap_position(int64_t position, uint32_t cpr)
{
    int64_t wrapped;
    if (cpr == 0u) {
        return 0;
    }
    wrapped = position % (int64_t)cpr;
    if (wrapped < 0) {
        wrapped += (int64_t)cpr;
    }
    return (int32_t)wrapped;
}

void bh_virtual_encoder_init(bh_virtual_encoder_t *encoder, uint32_t counts_per_rev)
{
    if (encoder == 0) {
        return;
    }
    *encoder = (bh_virtual_encoder_t){0};
    encoder->counts_per_rev = (counts_per_rev == 0u) ? BH_VIRTUAL_ENCODER_DEFAULT_CPR : counts_per_rev;
    encoder->connected = 1u;
}

void bh_virtual_encoders_init(bh_virtual_encoder_bank_t *bank, uint32_t counts_per_rev)
{
    uint32_t index;
    if (bank == 0) {
        return;
    }
    for (index = 0u; index < BH_VIRTUAL_ENCODER_COUNT; index++) {
        bh_virtual_encoder_init(&bank->encoders[index], counts_per_rev);
    }
}

void bh_virtual_encoder_update(bh_virtual_encoder_t *encoder,
                               int64_t delta_counts,
                               uint64_t now_ns)
{
    uint32_t cpr;
    double dt_s = 0.0;
    int32_t new_position;

    if (encoder == 0) {
        return;
    }
    cpr = encoder_cpr(encoder);
    new_position = wrap_position((int64_t)encoder->position_counts + delta_counts, cpr);

    /* The encoder starts at time zero when no explicit timestamp exists yet. */
    if (now_ns > encoder->timestamp_ns) {
        dt_s = (double)(now_ns - encoder->timestamp_ns) / 1000000000.0;
    }
    encoder->position_counts = new_position;
    if (dt_s > 0.0) {
        encoder->velocity_counts_per_sec = (float)((double)delta_counts / dt_s);
    } else {
        encoder->velocity_counts_per_sec = 0.0f;
    }
    if (delta_counts > 0) {
        encoder->direction = BH_ENCODER_DIRECTION_FORWARD;
    } else if (delta_counts < 0) {
        encoder->direction = BH_ENCODER_DIRECTION_REVERSE;
    } else {
        encoder->direction = BH_ENCODER_DIRECTION_STOPPED;
    }
    if (encoder->has_timestamp == 0u || now_ns >= encoder->timestamp_ns) {
        encoder->timestamp_ns = now_ns;
        encoder->has_timestamp = 1u;
    }
}

void bh_virtual_encoder_hold(bh_virtual_encoder_t *encoder, uint64_t now_ns)
{
    if (encoder == 0) {
        return;
    }
    if (encoder->has_timestamp == 0u || now_ns >= encoder->timestamp_ns) {
        encoder->timestamp_ns = now_ns;
        encoder->has_timestamp = 1u;
    }
}

void bh_virtual_encoder_set_connected(bh_virtual_encoder_t *encoder, uint8_t connected)
{
    if (encoder != 0) {
        encoder->connected = connected ? 1u : 0u;
    }
}

void bh_virtual_encoder_set_malformed(bh_virtual_encoder_t *encoder, uint8_t malformed)
{
    if (encoder != 0) {
        encoder->malformed = malformed ? 1u : 0u;
    }
}

void bh_virtual_encoder_set_drift(bh_virtual_encoder_t *encoder, float bias_counts_per_sec)
{
    if (encoder != 0) {
        encoder->drift_bias_counts_per_sec = bias_counts_per_sec;
    }
}

bh_status_t bh_virtual_encoder_read(const bh_virtual_encoder_t *encoder,
                                    bh_sensor_sample_t *sample)
{
    uint32_t flags = BH_SENSOR_SAMPLE_VALID;

    if (encoder == 0 || sample == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (encoder->connected == 0u) {
        flags = BH_SENSOR_SAMPLE_FAULT;
    } else if (encoder->has_timestamp == 0u) {
        flags = 0u;
    }

    *sample = (bh_sensor_sample_t){
        .sensor = (bh_sensor_id_t)BH_SENSOR_SPEED,
        .type = (uint32_t)BH_SENSOR_SPEED,
        .timestamp_ns = encoder->timestamp_ns,
        .flags = flags,
        .value_count = (encoder->malformed != 0u) ? 2u : BH_VIRTUAL_ENCODER_VALUE_COUNT,
        .values = {
            encoder->velocity_counts_per_sec + encoder->drift_bias_counts_per_sec,
            (float)encoder->position_counts,
            (float)encoder->direction,
            0.0f
        }
    };
    return BH_OK;
}
