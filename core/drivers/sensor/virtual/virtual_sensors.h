#ifndef BHARAT_DRIVERS_VIRTUAL_SENSORS_H
#define BHARAT_DRIVERS_VIRTUAL_SENSORS_H

#include <bharat/uapi/device/sensor.h>
#include <bharat/uapi/syscall/bh_syscall_status.h>

#define BH_VIRTUAL_SENSOR_COUNT 5u

/* Forward declarations to avoid hard dependencies on provider headers. */
struct bh_sensor_trace_replay;
struct bh_virtual_encoder_bank;

typedef struct bh_virtual_sensor_bank {
    uint64_t timestamp_ns;
    uint32_t sequence;
    struct bh_sensor_trace_replay *replay;
    uint8_t replay_enabled;
    struct bh_virtual_encoder_bank *encoder_bank;
    uint32_t encoder_index;
} bh_virtual_sensor_bank_t;

void bh_virtual_sensors_init(bh_virtual_sensor_bank_t *bank);
void bh_virtual_sensors_init_with_trace(bh_virtual_sensor_bank_t *bank,
                                       struct bh_sensor_trace_replay *replay);
void bh_virtual_sensors_set_trace(bh_virtual_sensor_bank_t *bank,
                                  struct bh_sensor_trace_replay *replay);
int bh_virtual_sensors_trace_enabled(const bh_virtual_sensor_bank_t *bank);

/* Bind a virtual encoder so BH_SENSOR_SPEED reads encoder feedback. Pass a
 * NULL bank to restore the synthetic speed waveform. */
void bh_virtual_sensors_bind_encoder(bh_virtual_sensor_bank_t *bank,
                                     struct bh_virtual_encoder_bank *encoder_bank,
                                     uint32_t encoder_index);

bh_status_t bh_virtual_sensor_read(bh_virtual_sensor_bank_t *bank,
                                   bh_sensor_type_t type,
                                   bh_sensor_sample_t *sample);

#endif
