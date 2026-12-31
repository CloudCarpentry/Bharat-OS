#include <bharat/os.h>
#include <bharat/sensor.h>
#include <bharat/device.h>
/* HOST-runnable example. The v0.1 HOST SDK has no sensor backend and reports BH_ERR_UNSUPPORTED. */
int main(void) {
    bh_sensor_handle_t sensor = 0u;
    if (bh_sensor_open(BH_SENSOR_TEMPERATURE, &sensor) == BH_ERR_UNSUPPORTED)
        return bh_log("sensor: unavailable on hosted v0.1 backend\n") != BH_OK;
    bh_sensor_stream_t stream = 0u;
    if (bh_sensor_subscribe(sensor, 10u, &stream) == BH_ERR_UNSUPPORTED)
        return bh_log("sensor: stream unavailable on hosted v0.1 backend\n") != BH_OK;
    bh_sensor_sample_t sample = {0};
    if (bh_sensor_read(stream, &sample) != BH_OK)
        return 1;
    return bh_sensor_unsubscribe(stream) == BH_OK ? 0 : 2;
}
