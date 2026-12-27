#ifndef BHARAT_SERVICES_SENSOR_HUB_H
#define BHARAT_SERVICES_SENSOR_HUB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bounded capacities (zero dynamic allocation, domain-neutral). */
#define BH_SENSOR_HUB_MAX_SENSORS      32u
#define BH_SENSOR_HUB_MAX_SUBS         32u
#define BH_SENSOR_HUB_RING_CAPACITY    64u
#define BH_SENSOR_HUB_MAX_NAME         24u

/* Separate capability rights (fail closed; caller identity must come from envelope). */
#define BH_SENSOR_RIGHT_REGISTER       (1u << 0)
#define BH_SENSOR_RIGHT_PUBLISH        (1u << 1)
#define BH_SENSOR_RIGHT_SUBSCRIBE      (1u << 2)
#define BH_SENSOR_RIGHT_CONFIGURE      (1u << 3)
#define BH_SENSOR_RIGHT_FAULT_ADMIN    (1u << 4)

/* Build-time configurable backend enables (defaults to virtual enabled). */
#ifndef BH_SENSOR_ENABLE_VIRTUAL
#define BH_SENSOR_ENABLE_VIRTUAL 1
#endif
#ifndef BH_SENSOR_ENABLE_GPIO
#define BH_SENSOR_ENABLE_GPIO 1
#endif
#ifndef BH_SENSOR_ENABLE_ADC
#define BH_SENSOR_ENABLE_ADC 1
#endif
#ifndef BH_SENSOR_ENABLE_I2C
#define BH_SENSOR_ENABLE_I2C 1
#endif
#ifndef BH_SENSOR_ENABLE_SPI
#define BH_SENSOR_ENABLE_SPI 1
#endif
#ifndef BH_SENSOR_ENABLE_CAN
#define BH_SENSOR_ENABLE_CAN 1
#endif
#ifndef BH_SENSOR_ENABLE_MODBUS
#define BH_SENSOR_ENABLE_MODBUS 1
#endif
#ifndef BH_SENSOR_ENABLE_SHM
#define BH_SENSOR_ENABLE_SHM 1
#endif

typedef enum {
    BH_SENSOR_OK = 0,
    BH_SENSOR_ERR_INVALID_ARG = -1,
    BH_SENSOR_ERR_DENIED = -2,
    BH_SENSOR_ERR_NOT_FOUND = -3,
    BH_SENSOR_ERR_EXISTS = -4,
    BH_SENSOR_ERR_FULL = -5,
    BH_SENSOR_ERR_STALE = -6,
    BH_SENSOR_ERR_IMPLAUSIBLE = -7,
    BH_SENSOR_ERR_UNSUPPORTED = -8,
    BH_SENSOR_ERR_FAULT = -9,
    BH_SENSOR_ERR_REPLAYED = -10
} bh_sensor_status_t;

typedef enum {
    BH_SENSOR_BACKEND_VIRTUAL = 1,
    BH_SENSOR_BACKEND_GPIO    = 2,
    BH_SENSOR_BACKEND_ADC     = 3,
    BH_SENSOR_BACKEND_I2C     = 4,
    BH_SENSOR_BACKEND_SPI     = 5,
    BH_SENSOR_BACKEND_CAN     = 6,
    BH_SENSOR_BACKEND_MODBUS  = 7,
    BH_SENSOR_BACKEND_SHM     = 8
} bh_sensor_backend_t;

typedef enum {
    BH_SENSOR_UNIT_NONE    = 0,
    BH_SENSOR_UNIT_CELSIUS = 1,
    BH_SENSOR_UNIT_VOLT    = 2,
    BH_SENSOR_UNIT_AMPERE  = 3,
    BH_SENSOR_UNIT_WATT    = 4,
    BH_SENSOR_UNIT_PASCAL  = 5,
    BH_SENSOR_UNIT_MPS     = 6,
    BH_SENSOR_UNIT_RPM     = 7,
    BH_SENSOR_UNIT_PERCENT = 8,
    BH_SENSOR_UNIT_CUSTOM  = 255
} bh_sensor_unit_t;

typedef enum {
    BH_SENSOR_FAULT_NONE         = 0,
    BH_SENSOR_FAULT_STALE        = 1,
    BH_SENSOR_FAULT_IMPLAUSIBLE  = 2,
    BH_SENSOR_FAULT_DISCONNECTED = 3,
    BH_SENSOR_FAULT_CALIBRATION  = 4,
    BH_SENSOR_FAULT_HW_ERROR     = 5,
    BH_SENSOR_FAULT_REPLAYED     = 6, /* not newer than the last accepted sample */
    BH_SENSOR_FAULT_SILENT       = 7  /* no accepted sample for the staleness timeout */
} bh_sensor_fault_t;

typedef struct {
    uint32_t caller_id;
    uint32_t rights;
} bh_sensor_caller_t;

typedef struct {
    float scale;
    float offset;
    bool enabled;
} bh_sensor_calibration_t;

typedef struct {
    uint32_t sample_rate_hz;
    uint64_t staleness_timeout_ns;
    float min_valid;
    float max_valid;
    bool check_bounds;
} bh_sensor_config_t;

typedef struct {
    bool in_use;
    uint32_t sensor_id;
    uint32_t publisher_id; /* the only caller that may publish; at first the one that registered it */
    bh_sensor_backend_t backend;
    bh_sensor_unit_t unit;
    char name[BH_SENSOR_HUB_MAX_NAME];
    bh_sensor_calibration_t cal;
    bh_sensor_config_t cfg;
    bh_sensor_fault_t last_fault;
    uint32_t fault_count;
    uint32_t sample_count;
    uint64_t last_timestamp_ns;
    uint64_t heard_ns;     /* when the last sample was accepted, or the first check */
    bool is_watched;       /* heard_ns is valid */
    bool is_silent;
    bool disconnected;
} bh_sensor_descriptor_t;

typedef struct {
    uint32_t sensor_id;
    uint64_t timestamp_ns;
    float raw_value;
    float value;
    bh_sensor_unit_t unit;
    bh_sensor_fault_t fault;
    bool valid;
} bh_sensor_reading_t;

typedef void (*bh_sensor_deliver_fn_t)(uint32_t subscriber_id,
                                       const bh_sensor_reading_t *reading,
                                       void *ctx);

typedef struct {
    bool in_use;
    uint32_t subscriber_id;
    uint32_t sensor_id; /* 0 = all sensors */
    bh_sensor_deliver_fn_t cb;
    void *ctx;
} bh_sensor_sub_t;

typedef struct {
    bh_sensor_descriptor_t sensors[BH_SENSOR_HUB_MAX_SENSORS];
    bh_sensor_sub_t subs[BH_SENSOR_HUB_MAX_SUBS];
    bh_sensor_reading_t ring[BH_SENSOR_HUB_RING_CAPACITY];
    size_t ring_head;
    size_t ring_count;
    uint32_t dropped_samples;
} bh_sensor_hub_t;

void bh_sensor_hub_init(bh_sensor_hub_t *hub);
bool bh_sensor_backend_enabled(bh_sensor_backend_t backend);

bh_sensor_status_t bh_sensor_hub_register(bh_sensor_hub_t *hub,
                                          const bh_sensor_caller_t *caller,
                                          uint32_t sensor_id,
                                          const char *name,
                                          bh_sensor_backend_t backend,
                                          bh_sensor_unit_t unit,
                                          const bh_sensor_config_t *cfg);

bh_sensor_status_t bh_sensor_hub_set_calibration(bh_sensor_hub_t *hub,
                                                 const bh_sensor_caller_t *caller,
                                                 uint32_t sensor_id,
                                                 const bh_sensor_calibration_t *cal);

bh_sensor_status_t bh_sensor_hub_configure(bh_sensor_hub_t *hub,
                                           const bh_sensor_caller_t *caller,
                                           uint32_t sensor_id,
                                           const bh_sensor_config_t *cfg);

bh_sensor_status_t bh_sensor_hub_subscribe(bh_sensor_hub_t *hub,
                                           const bh_sensor_caller_t *caller,
                                           uint32_t sensor_id,
                                           bh_sensor_deliver_fn_t cb,
                                           void *ctx);

bh_sensor_status_t bh_sensor_hub_unsubscribe(bh_sensor_hub_t *hub,
                                             const bh_sensor_caller_t *caller,
                                             uint32_t sensor_id);

bh_sensor_status_t bh_sensor_hub_report_fault(bh_sensor_hub_t *hub,
                                              const bh_sensor_caller_t *caller,
                                              uint32_t sensor_id,
                                              bh_sensor_fault_t fault,
                                              bool disconnected);

bh_sensor_status_t bh_sensor_hub_set_publisher(bh_sensor_hub_t *hub,
                                               const bh_sensor_caller_t *caller,
                                               uint32_t sensor_id,
                                               uint32_t publisher_id);

/* Finds sensors that stopped sending. Call it regularly: only this notices them. The
 * subscribers get a reading that is not valid, once until the sensor sends again.
 * Returns how many sensors went silent since the last call. */
uint32_t bh_sensor_hub_check_silence(bh_sensor_hub_t *hub, uint64_t now_ns);

/* Only samples that are newer than the last accepted one are accepted. */
bh_sensor_status_t bh_sensor_hub_publish(bh_sensor_hub_t *hub,
                                         const bh_sensor_caller_t *caller,
                                         uint32_t sensor_id,
                                         float raw_value,
                                         uint64_t sample_ts_ns,
                                         uint64_t now_ns,
                                         bh_sensor_reading_t *out_reading);

bool bh_sensor_hub_pop_buffered(bh_sensor_hub_t *hub,
                                bh_sensor_reading_t *out_reading);

const bh_sensor_descriptor_t *bh_sensor_hub_get_descriptor(const bh_sensor_hub_t *hub,
                                                           uint32_t sensor_id);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_SERVICES_SENSOR_HUB_H */
