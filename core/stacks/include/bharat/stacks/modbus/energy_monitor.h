#ifndef BHARAT_STACKS_MODBUS_ENERGY_MONITOR_H
#define BHARAT_STACKS_MODBUS_ENERGY_MONITOR_H

#include <stdbool.h>
#include <stdint.h>

#include "bharat/stacks/modbus/modbus.h"
#include "bharat/stacks/modbus/device_health.h"

typedef bh_device_health_state_t bh_energy_health_state_t;
#define BH_ENERGY_HEALTH_INITIALIZING BH_DEVICE_HEALTH_STATE_INITIALIZING
#define BH_ENERGY_HEALTH_HEALTHY BH_DEVICE_HEALTH_STATE_HEALTHY
#define BH_ENERGY_HEALTH_DEGRADED BH_DEVICE_HEALTH_STATE_DEGRADED
#define BH_ENERGY_HEALTH_OFFLINE BH_DEVICE_HEALTH_STATE_OFFLINE
#define BH_ENERGY_HEALTH_RECOVERING BH_DEVICE_HEALTH_STATE_RECOVERING

#ifdef __cplusplus
extern "C" {
#endif

/* Transport-independent energy-monitoring foundation for the read-only
 * industrial meter register map in modbus.h. Polling, validation and stale
 * handling use only bh_modbus_transport_t and monotonic nanoseconds. */

#define BH_ENERGY_METER_UNIT_ID_DEFAULT       1u
#define BH_ENERGY_POLL_INTERVAL_NS_DEFAULT    1000000000ULL /* 1 s */
#define BH_ENERGY_STALE_TIMEOUT_NS_DEFAULT    3000000000ULL /* 3 s */
#define BH_ENERGY_POLL_TIMEOUT_NS_DEFAULT     500000000ULL  /* 500 ms */

/* Bounds validation defaults for the simulated industrial meter. */
#define BH_ENERGY_MAX_VOLTAGE_DV   6000u  /* 600.0 V */
#define BH_ENERGY_MAX_CURRENT_MA   65000u /* 65.000 A */
#define BH_ENERGY_MIN_FREQ_CHZ     4000u  /* 40.00 Hz */
#define BH_ENERGY_MAX_FREQ_CHZ     7000u  /* 70.00 Hz */
#define BH_ENERGY_MIN_TEMP_DC      (-400) /* -40.0 degC */
#define BH_ENERGY_MAX_TEMP_DC      1250    /* 125.0 degC */
#define BH_ENERGY_MAX_PF_CENTI     100u    /* 1.00 */

/* Sample quality flags. */
#define BH_ENERGY_QUALITY_VALID                 0x0001u
#define BH_ENERGY_QUALITY_STALE                 0x0002u
#define BH_ENERGY_QUALITY_VOLTAGE_OUT_OF_RANGE  0x0004u
#define BH_ENERGY_QUALITY_CURRENT_OUT_OF_RANGE  0x0008u
#define BH_ENERGY_QUALITY_FREQ_OUT_OF_RANGE     0x0010u
#define BH_ENERGY_QUALITY_TEMP_OUT_OF_RANGE     0x0020u
#define BH_ENERGY_QUALITY_PF_OUT_OF_RANGE       0x0040u
#define BH_ENERGY_QUALITY_SATURATED             0x0080u
#define BH_ENERGY_QUALITY_STATUS_ALARM          0x0100u
#define BH_ENERGY_QUALITY_MAINS_LOST            0x0200u

typedef struct {
    uint64_t sequence;            /* 1-based sequence of valid samples */
    uint64_t timestamp_ns;        /* monotonic time of the poll */
    uint16_t voltage_dv;          /* 0.1 V/LSB */
    uint16_t current_ma;          /* 1 mA/LSB */
    uint16_t active_power_w;      /* 1 W/LSB, saturated by meter */
    uint16_t apparent_power_va;   /* 1 VA/LSB, saturated by meter */
    uint16_t power_factor_centi;  /* 0.01/LSB (98 = 0.98) */
    uint16_t frequency_chz;       /* 0.01 Hz/LSB (4998 = 49.98 Hz) */
    int16_t temperature_dc;       /* 0.1 degC/LSB, signed */
    uint16_t status;              /* meter status bits */
    uint16_t calc_flags;          /* meter saturation/clamp flags */
    uint32_t quality;             /* BH_ENERGY_QUALITY_* bits */
    bool valid;                   /* transport OK and measurement in range */
    bool stale;                   /* no valid sample within stale timeout */
} bh_energy_sample_t;

typedef struct {
    uint8_t unit_id;
    uint64_t poll_interval_ns;
    uint64_t stale_timeout_ns;
    uint64_t timeout_ns;
    uint32_t failure_threshold;   /* 0 -> default */
    uint32_t offline_threshold;   /* 0 -> default */
    uint32_t recovery_threshold;  /* 0 -> default */
    uint64_t recovery_interval_ns; /* 0 -> default */
} bh_energy_monitor_config_t;

typedef enum {
    BH_ENERGY_TRANSPORT_TCP = 0, /* default for existing TCP callers */
    BH_ENERGY_TRANSPORT_RTU = 1
} bh_energy_transport_t;

typedef struct {
    bh_modbus_client_t client;
    bh_energy_monitor_config_t config;
    bh_energy_transport_t transport;
    uint64_t clock_errors;       /* observed monotonic clock regressions */
    uint64_t successful_polls;   /* valid samples produced */
    uint64_t failed_polls;       /* transport, protocol or validation failures */
    uint64_t connection_errors;  /* timeout, transport, session, framing faults */
    uint64_t validation_failures;/* protocol read OK but sample invalid */
    uint64_t crc_failures;       /* CRC failures observed */
    uint64_t timeout_events;     /* timeout events observed */
    uint64_t poll_attempts;      /* total poll attempts */
    uint64_t invalid_measurements; /* alias counter for invalid data */
    uint64_t recovery_events;   /* recovery events */
    uint64_t missed_poll_intervals; /* bounded polling accounting */
    uint64_t last_success_ns;
    uint64_t sequence;
    bool has_sample;
    bh_energy_sample_t last_sample;
    bh_modbus_status_t last_error;
    bh_device_health_t health;
} bh_energy_monitor_t;

/* Scaled integer helper conversions for structured output and telemetry. */
static inline uint32_t bh_energy_voltage_mv(uint16_t voltage_dv) {
    return (uint32_t)voltage_dv * 100u;
}

static inline uint32_t bh_energy_current_ua(uint16_t current_ma) {
    return (uint32_t)current_ma * 1000u;
}

static inline uint32_t bh_energy_frequency_mhz(uint16_t freq_chz) {
    return (uint32_t)freq_chz * 10u;
}

static inline int32_t bh_energy_temperature_mc(int16_t temp_dc) {
    return (int32_t)temp_dc * 100;
}

static inline uint32_t bh_energy_pf_milli(uint16_t pf_centi) {
    return (uint32_t)pf_centi * 10u;
}

/* Initialise with transport-independent client state (Modbus TCP, unchanged
 * backward-compatible entry point). timeout_ns and poll_interval_ns must be
 * non-zero; stale_timeout_ns=0 selects 3 intervals (saturating on overflow). */
bh_modbus_status_t bh_energy_monitor_init(bh_energy_monitor_t *monitor,
                                          const bh_energy_monitor_config_t *config,
                                          const bh_modbus_transport_t *transport);

/* Extended initializer selecting the Modbus transport. For RTU, rtu_config
 * must be non-NULL and valid; the client uses the bounded RTU stream path
 * (t1.5/t3.5 framing). For TCP, rtu_config is ignored. */
bh_modbus_status_t bh_energy_monitor_init_ex(bh_energy_monitor_t *monitor,
                                             const bh_energy_monitor_config_t *config,
                                             bh_energy_transport_t transport_kind,
                                             const bh_modbus_rtu_config_t *rtu_config,
                                             const bh_modbus_transport_t *transport);

/* Poll the input registers once. Returns BH_MODBUS_OK when the protocol read
 * succeeded, even if the sample is invalid (check sample->valid and quality).
 * Transport/protocol failures increment failed_polls and connection_errors.
 * Validation failures increment failed_polls and validation_failures.
 * On failure, *out holds the last known sample marked stale/invalid when one
 * exists, or is zeroed otherwise. */
bh_modbus_status_t bh_energy_monitor_poll(bh_energy_monitor_t *monitor,
                                          bh_energy_sample_t *out);

/* Stale detection: true when no valid sample exists, or the last valid sample
 * is at least stale_timeout_ns old. */
bool bh_energy_monitor_is_stale(const bh_energy_monitor_t *monitor, uint64_t now_ns);

/* Copy the last valid sample with stale state evaluated at now_ns. Returns
 * false when no valid sample exists. */
bool bh_energy_monitor_last_sample(const bh_energy_monitor_t *monitor,
                                   uint64_t now_ns,
                                   bh_energy_sample_t *out);

/* Device health helpers. */
bh_energy_health_state_t bh_energy_monitor_health_state(const bh_energy_monitor_t *monitor);
bool bh_energy_monitor_should_poll(const bh_energy_monitor_t *monitor, uint64_t now_ns);
uint64_t bh_energy_monitor_account_missed(bh_energy_monitor_t *monitor,
                                          uint64_t last_scheduled_ns,
                                          uint64_t now_ns);
void bh_energy_monitor_note_missed_poll(bh_energy_monitor_t *monitor, uint64_t count);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_MODBUS_ENERGY_MONITOR_H */
