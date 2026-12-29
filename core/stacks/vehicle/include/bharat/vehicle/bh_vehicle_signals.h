#ifndef BHARAT_VEHICLE_SIGNALS_H
#define BHARAT_VEHICLE_SIGNALS_H

#include <stdbool.h>
#include <stdint.h>

#include <stack/can/can_frame.h>
#include <bharat/uapi/syscall/bh_syscall_status.h>

#define BH_VEHICLE_SIGNAL_MAX_DEFINITIONS 256U

typedef enum {
    BH_VEHICLE_SIGNAL_LITTLE_ENDIAN = 0,
    BH_VEHICLE_SIGNAL_MOTOROLA_MSB_FIRST = 1
} bh_vehicle_signal_byte_order_t;

typedef enum {
    BH_VEHICLE_SIGNAL_NEVER_RECEIVED = 0,
    BH_VEHICLE_SIGNAL_VALID,
    BH_VEHICLE_SIGNAL_STALE,
    BH_VEHICLE_SIGNAL_OUT_OF_RANGE,
    BH_VEHICLE_SIGNAL_MALFORMED,
    BH_VEHICLE_SIGNAL_UNSUPPORTED
} bh_vehicle_signal_validity_t;

typedef struct {
    uint16_t signal_id;
    uint8_t source_bus_id;
    uint32_t can_id;
    bool can_id_extended;
    uint8_t start_bit;
    uint8_t bit_length;
    bool is_signed;
    bh_vehicle_signal_byte_order_t byte_order;
    int32_t scale_numerator;
    uint32_t scale_denominator;
    int64_t physical_offset;
    int64_t minimum_value_numerator;
    int64_t maximum_value_numerator;
    uint16_t unit_id;
    uint64_t max_sample_age_us;
} bh_vehicle_signal_definition_t;

typedef struct {
    const bh_vehicle_signal_definition_t *definitions;
    uint16_t count;
} bh_vehicle_signal_catalogue_t;

typedef struct {
    uint16_t signal_id;
    int64_t value_numerator;
    uint32_t value_denominator;
    uint64_t timestamp_us;
    bh_vehicle_signal_validity_t validity;
} bh_vehicle_signal_sample_t;

typedef struct {
    bh_vehicle_signal_sample_t *samples;
    uint16_t count;
    uint16_t capacity;
} bh_vehicle_signal_store_t;

bh_status_t bh_vehicle_signal_catalogue_init(
    bh_vehicle_signal_catalogue_t *catalogue,
    const bh_vehicle_signal_definition_t *definitions,
    uint16_t count);

bh_status_t bh_vehicle_signal_store_init(
    bh_vehicle_signal_store_t *store,
    const bh_vehicle_signal_catalogue_t *catalogue,
    bh_vehicle_signal_sample_t *samples,
    uint16_t capacity);

bh_status_t bh_vehicle_signal_decode_frame(
    const bh_vehicle_signal_catalogue_t *catalogue,
    bh_vehicle_signal_store_t *store,
    const can_frame_t *frame,
    uint64_t now_us);

bh_status_t bh_vehicle_signal_store_get(
    const bh_vehicle_signal_catalogue_t *catalogue,
    bh_vehicle_signal_store_t *store,
    uint16_t signal_id,
    uint64_t now_us,
    const bh_vehicle_signal_sample_t **sample);

const bh_vehicle_signal_definition_t *bh_vehicle_signal_find(
    const bh_vehicle_signal_catalogue_t *catalogue,
    uint16_t signal_id);

#endif
