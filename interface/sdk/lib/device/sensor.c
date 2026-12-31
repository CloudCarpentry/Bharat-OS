#include <bharat/sensor.h>

bh_status_t bh_sensor_open(bh_sensor_type_t type, bh_sensor_handle_t *sensor) {
    (void)type;
    (void)sensor;
    return BH_ERR_UNSUPPORTED;
}

bh_status_t bh_sensor_subscribe(bh_sensor_handle_t sensor, uint32_t rate_hz,
                                bh_sensor_stream_t *stream) {
    (void)sensor;
    (void)rate_hz;
    (void)stream;
    return BH_ERR_UNSUPPORTED;
}

bh_status_t bh_sensor_read(bh_sensor_stream_t stream, bh_sensor_sample_t *sample) {
    (void)stream;
    (void)sample;
    return BH_ERR_UNSUPPORTED;
}

bh_status_t bh_sensor_unsubscribe(bh_sensor_stream_t stream) {
    (void)stream;
    return BH_ERR_UNSUPPORTED;
}
