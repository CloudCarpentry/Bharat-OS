#include <stdint.h>
#include <stdio.h>

#include <bharat/vehicle/bh_vehicle_signals.h>
#include "vehicle_signal_catalogue.h"

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "DBC demo assertion failed at line %d\n", __LINE__); \
        return 1; \
    } \
} while (0)

static can_frame_t make_frame(uint8_t controller_id,
                              uint32_t can_id,
                              bool extended,
                              const uint8_t *payload,
                              uint8_t length)
{
    can_frame_t frame = {0};
    frame.controller_id = controller_id;
    frame.id = can_id;
    frame.is_extended = extended;
    frame.dlc = length;
    frame.data_len = length;
    frame.kind = CAN_FRAME_DATA;
    for (uint8_t index = 0U; index < length; index++) {
        frame.data[index] = payload[index];
    }
    return frame;
}

static int check_value(const bh_vehicle_signal_catalogue_t *catalogue,
                       bh_vehicle_signal_store_t *store,
                       uint16_t signal_id,
                       uint64_t now_us,
                       int64_t numerator,
                       uint32_t denominator)
{
    const bh_vehicle_signal_sample_t *sample = NULL;
    if (bh_vehicle_signal_store_get(catalogue, store, signal_id,
                                    now_us, &sample) != BH_OK ||
        sample == NULL ||
        sample->value_numerator != numerator ||
        sample->value_denominator != denominator) {
        return 1;
    }
    return 0;
}

int main(void)
{
    bh_vehicle_signal_catalogue_t catalogue;
    bh_vehicle_signal_store_t store;
    bh_vehicle_signal_sample_t samples[BH_VEHICLE_GENERATED_SIGNAL_COUNT];
    CHECK(bh_vehicle_signal_generated_definition_count ==
          BH_VEHICLE_GENERATED_SIGNAL_COUNT);
    CHECK(bh_vehicle_signal_catalogue_init(
              &catalogue,
              bh_vehicle_signal_generated_definitions,
              bh_vehicle_signal_generated_definition_count) == BH_OK);
    CHECK(bh_vehicle_signal_store_init(
              &store,
              &catalogue,
              samples,
              BH_VEHICLE_GENERATED_SIGNAL_COUNT) == BH_OK);

    const uint8_t battery_payload[8] = {
        0xA0U, 0x0FU, 0x83U, 0xFFU, 0xC2U, 0x01U, 0U, 0U
    };
    const uint8_t vehicle_payload[8] = {
        75U, 98U, 176U, 0U, 5U, 0U, 0U, 0U
    };
    const uint8_t intel_payload[2] = {0x34U, 0x12U};
    const uint8_t motorola_payload[2] = {0xABU, 0xCDU};
    const uint8_t extended_payload[1] = {0x5AU};
    const can_frame_t frames[] = {
        make_frame(1U, 384U, false, battery_payload, 8U),
        make_frame(2U, 385U, false, vehicle_payload, 8U),
        make_frame(3U, 512U, false, intel_payload, 2U),
        make_frame(3U, 513U, false, motorola_payload, 2U),
        make_frame(4U, 0x123U, true, extended_payload, 1U),
    };
    for (uint8_t index = 0U; index < (uint8_t)(sizeof(frames) / sizeof(frames[0])); index++) {
        CHECK(bh_vehicle_signal_decode_frame(
                  &catalogue, &store, &frames[index], 1000U) == BH_OK);
    }

    CHECK(check_value(&catalogue, &store,
                      BH_VEHICLE_SIGNAL_ID_BATTERYMEASUREMENTS_VOLTAGE,
                      1000U, 4000, 10U) == 0);
    CHECK(check_value(&catalogue, &store,
                      BH_VEHICLE_SIGNAL_ID_BATTERYMEASUREMENTS_CURRENT,
                      1000U, -125, 10U) == 0);
    CHECK(check_value(&catalogue, &store,
                      BH_VEHICLE_SIGNAL_ID_BATTERYMEASUREMENTS_TEMPERATURE,
                      1000U, 250, 10U) == 0);
    CHECK(check_value(&catalogue, &store,
                      BH_VEHICLE_SIGNAL_ID_VEHICLEMEASUREMENTS_STATEOFCHARGE,
                      1000U, 75, 1U) == 0);
    CHECK(check_value(&catalogue, &store,
                      BH_VEHICLE_SIGNAL_ID_VEHICLEMEASUREMENTS_STATEOFHEALTH,
                      1000U, 98, 1U) == 0);
    CHECK(check_value(&catalogue, &store,
                      BH_VEHICLE_SIGNAL_ID_VEHICLEMEASUREMENTS_VEHICLESPEED,
                      1000U, 176, 2U) == 0);
    CHECK(check_value(&catalogue, &store,
                      BH_VEHICLE_SIGNAL_ID_VEHICLEMEASUREMENTS_DEVICESTATUS,
                      1000U, 5, 1U) == 0);
    CHECK(check_value(&catalogue, &store,
                      BH_VEHICLE_SIGNAL_ID_INTELGOLDEN_INTELCROSSBYTE,
                      1000U, 0x123, 1U) == 0);
    CHECK(check_value(&catalogue, &store,
                      BH_VEHICLE_SIGNAL_ID_MOTOROLAGOLDEN_MOTOROLACROSSBYTE,
                      1000U, 0xABC, 1U) == 0);
    CHECK(check_value(&catalogue, &store,
                      BH_VEHICLE_SIGNAL_ID_EXTENDEDSTATUS_EXTENDEDFLAG,
                      1000U, 0x5A, 1U) == 0);

    puts("Generated DBC catalogue decoded battery, vehicle, Intel, Motorola, and extended-ID vectors.");
    return 0;
}
