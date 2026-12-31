#ifndef BHARAT_DRIVERS_VIRTUAL_ENCODER_H
#define BHARAT_DRIVERS_VIRTUAL_ENCODER_H

#include <bharat/uapi/device/sensor.h>
#include <bharat/uapi/syscall/bh_syscall_status.h>

#define BH_VIRTUAL_ENCODER_COUNT 4u
#define BH_VIRTUAL_ENCODER_DEFAULT_CPR 4096u
#define BH_VIRTUAL_ENCODER_VALUE_COUNT 3u

#define BH_ENCODER_DIRECTION_STOPPED 0
#define BH_ENCODER_DIRECTION_FORWARD 1
#define BH_ENCODER_DIRECTION_REVERSE (-1)

/*
 * Read-only virtual quadrature encoder model.
 *
 * The encoder reports three values in a BH_SENSOR_SPEED sample:
 *   values[0] = signed velocity in counts per second
 *   values[1] = wrapped position in counts, range [0, counts_per_rev)
 *   values[2] = direction: -1 reverse, 0 stopped, +1 forward
 *
 * All state is caller-owned and deterministic. The caller supplies the
 * monotonic timestamp of each update. No dynamic allocation or locks are used.
 */
typedef struct bh_virtual_encoder {
    int32_t position_counts;
    uint32_t counts_per_rev;
    float velocity_counts_per_sec;
    float drift_bias_counts_per_sec;
    int8_t direction;
    uint64_t timestamp_ns;
    uint8_t has_timestamp;
    uint8_t connected;
    uint8_t malformed;
} bh_virtual_encoder_t;

typedef struct bh_virtual_encoder_bank {
    bh_virtual_encoder_t encoders[BH_VIRTUAL_ENCODER_COUNT];
} bh_virtual_encoder_bank_t;

void bh_virtual_encoders_init(bh_virtual_encoder_bank_t *bank, uint32_t counts_per_rev);
void bh_virtual_encoder_init(bh_virtual_encoder_t *encoder, uint32_t counts_per_rev);

/* Advance the encoder by delta_counts over the time since the last update. */
void bh_virtual_encoder_update(bh_virtual_encoder_t *encoder,
                               int64_t delta_counts,
                               uint64_t now_ns);

/* Keep the last position, velocity and direction, but refresh the timestamp. */
void bh_virtual_encoder_hold(bh_virtual_encoder_t *encoder, uint64_t now_ns);

void bh_virtual_encoder_set_connected(bh_virtual_encoder_t *encoder, uint8_t connected);
void bh_virtual_encoder_set_malformed(bh_virtual_encoder_t *encoder, uint8_t malformed);
void bh_virtual_encoder_set_drift(bh_virtual_encoder_t *encoder, float bias_counts_per_sec);

bh_status_t bh_virtual_encoder_read(const bh_virtual_encoder_t *encoder,
                                    bh_sensor_sample_t *sample);

#endif
