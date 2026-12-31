#ifndef BHARAT_DRIVERS_VIRTUAL_SENSORS_H
#define BHARAT_DRIVERS_VIRTUAL_SENSORS_H

#include <bharat/uapi/device/sensor.h>
#include <bharat/uapi/syscall/bh_syscall_status.h>

#define BH_VIRTUAL_SENSOR_COUNT 5u

/* Forward declaration to avoid a hard dependency on the replay header. */
struct bh_sensor_trace_replay;

typedef struct bh_virtual_sensor_bank {
    uint64_t timestamp_ns;
    uint32_t sequence;
    struct bh_sensor_trace_replay *replay;
    uint8_t replay_enabled;
} bh_virtual_sensor_bank_t;

void bh_virtual_sensors_init(bh_virtual_sensor_bank_t *bank);
void bh_virtual_sensors_init_with_trace(bh_virtual_sensor_bank_t *bank,
                                       struct bh_sensor_trace_replay *replay);
void bh_virtual_sensors_set_trace(bh_virtual_sensor_bank_t *bank,
                                  struct bh_sensor_trace_replay *replay);
int bh_virtual_sensors_trace_enabled(const bh_virtual_sensor_bank_t *bank);

bh_status_t bh_virtual_sensor_read(bh_virtual_sensor_bank_t *bank,
                                   bh_sensor_type_t type,
                                   bh_sensor_sample_t *sample);

#endif
