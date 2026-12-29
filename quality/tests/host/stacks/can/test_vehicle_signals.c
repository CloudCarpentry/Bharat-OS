#include <bharat/vehicle/bh_vehicle_signals.h>

#include <stdio.h>

#define CHECK(condition) do { if (!(condition)) { fprintf(stderr, "check failed line %d\n", __LINE__); return 1; } } while (0)

static bh_vehicle_signal_definition_t definition(uint16_t id)
{
    bh_vehicle_signal_definition_t item = {
        .signal_id = id,
        .source_bus_id = 1U,
        .can_id = 0x123U,
        .can_id_extended = false,
        .start_bit = 0U,
        .bit_length = 8U,
        .is_signed = false,
        .byte_order = BH_VEHICLE_SIGNAL_LITTLE_ENDIAN,
        .scale_numerator = 1,
        .scale_denominator = 1U,
        .physical_offset = 0,
        .minimum_value_numerator = INT64_MIN,
        .maximum_value_numerator = INT64_MAX,
        .unit_id = 0U,
        .max_sample_age_us = 100U,
    };
    return item;
}

static can_frame_t frame(uint8_t bus_id, uint32_t id, uint8_t length)
{
    can_frame_t value = {0};
    value.id = id;
    value.controller_id = bus_id;
    value.dlc = length;
    value.data_len = length;
    value.kind = CAN_FRAME_DATA;
    return value;
}

static int decode_one(const bh_vehicle_signal_definition_t *item,
                      const can_frame_t *input,
                      uint64_t now,
                      bh_vehicle_signal_sample_t *sample,
                      bh_status_t expected_status,
                      bh_vehicle_signal_validity_t expected_validity)
{
    bh_vehicle_signal_catalogue_t catalogue;
    bh_vehicle_signal_store_t store;
    bh_vehicle_signal_sample_t samples[1];
    if (bh_vehicle_signal_catalogue_init(&catalogue, item, 1U) != BH_OK ||
        bh_vehicle_signal_store_init(&store, &catalogue, samples, 1U) != BH_OK) {
        return 1;
    }
    bh_status_t status = bh_vehicle_signal_decode_frame(
        &catalogue, &store, input, now);
    if (status != expected_status ||
        samples[0].validity != expected_validity) {
        return 1;
    }
    *sample = samples[0];
    return 0;
}

static int test_unsigned_signed_and_scaling(void)
{
    bh_vehicle_signal_definition_t item = definition(1U);
    can_frame_t input = frame(1U, 0x123U, 1U);
    bh_vehicle_signal_sample_t sample;
    input.data[0] = 0xF6U;
    CHECK(decode_one(&item, &input, 10U, &sample, BH_OK,
                     BH_VEHICLE_SIGNAL_VALID) == 0);
    CHECK(sample.value_numerator == 246);

    item.is_signed = true;
    item.scale_numerator = 2;
    item.scale_denominator = 4U;
    item.physical_offset = 3;
    item.minimum_value_numerator = -100;
    item.maximum_value_numerator = 100;
    CHECK(decode_one(&item, &input, 11U, &sample, BH_OK,
                     BH_VEHICLE_SIGNAL_VALID) == 0);
    CHECK(sample.value_numerator == -8);
    CHECK(sample.value_denominator == 4U);

    input.data[0] = 0x80U;
    item.scale_numerator = 1;
    item.scale_denominator = 1U;
    item.physical_offset = 0;
    item.minimum_value_numerator = -128;
    item.maximum_value_numerator = 127;
    CHECK(decode_one(&item, &input, 12U, &sample, BH_OK,
                     BH_VEHICLE_SIGNAL_VALID) == 0);
    CHECK(sample.value_numerator == -128);
    return 0;
}

static int test_cross_byte_byte_orders_and_bit_limits(void)
{
    bh_vehicle_signal_definition_t item = definition(2U);
    can_frame_t input = frame(1U, 0x123U, 8U);
    bh_vehicle_signal_sample_t sample;

    item.start_bit = 4U;
    item.bit_length = 12U;
    input.data[0] = 0x34U;
    input.data[1] = 0x12U;
    CHECK(decode_one(&item, &input, 0U, &sample, BH_OK,
                     BH_VEHICLE_SIGNAL_VALID) == 0);
    CHECK(sample.value_numerator == 0x123);

    item.byte_order = BH_VEHICLE_SIGNAL_MOTOROLA_MSB_FIRST;
    item.start_bit = 7U;
    item.minimum_value_numerator = 0;
    item.maximum_value_numerator = 0xFFF;
    input.data[0] = 0xABU;
    input.data[1] = 0xCDU;
    CHECK(decode_one(&item, &input, 0U, &sample, BH_OK,
                     BH_VEHICLE_SIGNAL_VALID) == 0);
    CHECK(sample.value_numerator == 0xABCU);

    item.byte_order = BH_VEHICLE_SIGNAL_LITTLE_ENDIAN;
    item.start_bit = 0U;
    item.bit_length = 1U;
    item.minimum_value_numerator = 0;
    item.maximum_value_numerator = 1;
    input.data[0] = 1U;
    CHECK(decode_one(&item, &input, 0U, &sample, BH_OK,
                     BH_VEHICLE_SIGNAL_VALID) == 0);
    CHECK(sample.value_numerator == 1);

    item.bit_length = 64U;
    item.minimum_value_numerator = 0;
    item.maximum_value_numerator = INT64_MAX;
    item.scale_numerator = 1;
    item.scale_denominator = 1U;
    input.data[0] = 0xFFU;
    input.data[1] = 0xFFU;
    input.data[2] = 0xFFU;
    input.data[3] = 0xFFU;
    input.data[4] = 0xFFU;
    input.data[5] = 0xFFU;
    input.data[6] = 0xFFU;
    input.data[7] = 0x7FU;
    CHECK(decode_one(&item, &input, 0U, &sample, BH_OK,
                     BH_VEHICLE_SIGNAL_VALID) == 0);
    CHECK(sample.value_numerator == INT64_MAX);
    return 0;
}

static int test_invalid_definitions_and_overflow(void)
{
    bh_vehicle_signal_definition_t items[2];
    bh_vehicle_signal_catalogue_t catalogue;
    items[0] = definition(1U);
    items[1] = definition(1U);
    CHECK(bh_vehicle_signal_catalogue_init(&catalogue, items, 2U) ==
          BH_ERR_INVALID_ARGUMENT);
    items[1].signal_id = 2U;

    items[0].scale_denominator = 0U;
    CHECK(bh_vehicle_signal_catalogue_init(&catalogue, items, 2U) ==
          BH_ERR_INVALID_ARGUMENT);
    items[0] = definition(1U);
    items[0].start_bit = 64U;
    CHECK(bh_vehicle_signal_catalogue_init(&catalogue, items, 1U) ==
          BH_ERR_INVALID_ARGUMENT);
    items[0] = definition(1U);
    items[0].byte_order = (bh_vehicle_signal_byte_order_t)99;
    CHECK(bh_vehicle_signal_catalogue_init(&catalogue, items, 1U) ==
          BH_ERR_INVALID_ARGUMENT);
    items[0] = definition(1U);
    items[0].can_id = 0x800U;
    CHECK(bh_vehicle_signal_catalogue_init(&catalogue, items, 1U) ==
          BH_ERR_INVALID_ARGUMENT);

    items[0] = definition(1U);
    items[0].bit_length = 64U;
    items[0].scale_numerator = 2;
    items[0].minimum_value_numerator = INT64_MIN;
    items[0].maximum_value_numerator = INT64_MAX;
    can_frame_t input = frame(1U, 0x123U, 8U);
    for (uint8_t i = 0U; i < 8U; i++) input.data[i] = 0xFFU;
    bh_vehicle_signal_sample_t sample;
    CHECK(decode_one(&items[0], &input, 1U, &sample, BH_ERR_OVERFLOW,
                     BH_VEHICLE_SIGNAL_MALFORMED) == 0);

    items[0] = definition(1U);
    items[0].maximum_value_numerator = 10;
    input.data[0] = 11U;
    CHECK(decode_one(&items[0], &input, 1U, &sample, BH_ERR_INVALID_ARGUMENT,
                     BH_VEHICLE_SIGNAL_OUT_OF_RANGE) == 0);
    return 0;
}

static int test_bus_identifier_length_and_freshness(void)
{
    bh_vehicle_signal_definition_t item = definition(3U);
    bh_vehicle_signal_catalogue_t catalogue;
    bh_vehicle_signal_store_t store;
    bh_vehicle_signal_sample_t samples[1];
    CHECK(bh_vehicle_signal_catalogue_init(&catalogue, &item, 1U) == BH_OK);
    CHECK(bh_vehicle_signal_store_init(&store, &catalogue, samples, 1U) == BH_OK);
    can_frame_t input = frame(2U, 0x123U, 1U);
    input.data[0] = 7U;
    CHECK(bh_vehicle_signal_decode_frame(&catalogue, &store, &input, 0U) ==
          BH_ERR_NOT_FOUND);
    input.controller_id = 1U;
    CHECK(bh_vehicle_signal_decode_frame(&catalogue, &store, &input, 0U) == BH_OK);
    const bh_vehicle_signal_sample_t *sample = NULL;
    CHECK(bh_vehicle_signal_store_get(&catalogue, &store, 3U, 101U,
                                      &sample) == BH_ERR_TRY_AGAIN);
    CHECK(sample != NULL &&
          sample->validity == BH_VEHICLE_SIGNAL_STALE);

    input.data_len = 0U;
    CHECK(bh_vehicle_signal_decode_frame(&catalogue, &store, &input, 102U) ==
          BH_ERR_INVALID_ARGUMENT);
    CHECK(samples[0].validity == BH_VEHICLE_SIGNAL_MALFORMED);

    input.data_len = 1U;
    input.is_fd = true;
    CHECK(bh_vehicle_signal_decode_frame(&catalogue, &store, &input, 103U) ==
          BH_ERR_NOT_SUPPORTED);
    CHECK(samples[0].validity == BH_VEHICLE_SIGNAL_UNSUPPORTED);

    input.is_fd = false;
    input.kind = CAN_FRAME_REMOTE;
    CHECK(bh_vehicle_signal_decode_frame(&catalogue, &store, &input, 104U) ==
          BH_ERR_INVALID_ARGUMENT);
    return 0;
}

static int test_extended_id_and_store_capacity(void)
{
    bh_vehicle_signal_definition_t item = definition(4U);
    item.can_id = 0x1ABCDEU;
    item.can_id_extended = true;
    bh_vehicle_signal_catalogue_t catalogue;
    CHECK(bh_vehicle_signal_catalogue_init(&catalogue, &item, 1U) == BH_OK);
    bh_vehicle_signal_sample_t samples[1];
    bh_vehicle_signal_store_t store;
    CHECK(bh_vehicle_signal_store_init(&store, &catalogue, samples, 0U) ==
          BH_ERR_INVALID_ARGUMENT);
    CHECK(bh_vehicle_signal_store_init(&store, &catalogue, samples, 1U) == BH_OK);
    can_frame_t input = frame(1U, item.can_id, 1U);
    input.is_extended = true;
    input.data[0] = 42U;
    CHECK(bh_vehicle_signal_decode_frame(&catalogue, &store, &input, 0U) == BH_OK);
    CHECK(samples[0].value_numerator == 42);
    input.is_extended = false;
    CHECK(bh_vehicle_signal_decode_frame(&catalogue, &store, &input, 0U) ==
          BH_ERR_NOT_FOUND);
    return 0;
}

static int test_catalogue_limit_and_instances(void)
{
    bh_vehicle_signal_definition_t definitions[BH_VEHICLE_SIGNAL_MAX_DEFINITIONS];
    bh_vehicle_signal_sample_t samples_a[BH_VEHICLE_SIGNAL_MAX_DEFINITIONS];
    bh_vehicle_signal_sample_t samples_b[BH_VEHICLE_SIGNAL_MAX_DEFINITIONS];
    for (uint16_t i = 0U; i < BH_VEHICLE_SIGNAL_MAX_DEFINITIONS; i++) {
        definitions[i] = definition(i);
    }
    bh_vehicle_signal_catalogue_t catalogue;
    bh_vehicle_signal_store_t a;
    bh_vehicle_signal_store_t b;
    CHECK(bh_vehicle_signal_catalogue_init(
              &catalogue, definitions, BH_VEHICLE_SIGNAL_MAX_DEFINITIONS) == BH_OK);
    CHECK(bh_vehicle_signal_store_init(&a, &catalogue, samples_a,
                                       BH_VEHICLE_SIGNAL_MAX_DEFINITIONS) == BH_OK);
    CHECK(bh_vehicle_signal_store_init(&b, &catalogue, samples_b,
                                       BH_VEHICLE_SIGNAL_MAX_DEFINITIONS) == BH_OK);

    bh_vehicle_signal_definition_t too_many[BH_VEHICLE_SIGNAL_MAX_DEFINITIONS + 1U];
    for (uint16_t i = 0U; i <= BH_VEHICLE_SIGNAL_MAX_DEFINITIONS; i++) {
        too_many[i] = definition(i);
    }
    CHECK(bh_vehicle_signal_catalogue_init(
              &catalogue, too_many,
              (uint16_t)(BH_VEHICLE_SIGNAL_MAX_DEFINITIONS + 1U)) ==
          BH_ERR_INVALID_ARGUMENT);

    can_frame_t input = frame(1U, 0x123U, 1U);
    input.data[0] = 55U;
    CHECK(bh_vehicle_signal_decode_frame(&catalogue, &a, &input, 1U) == BH_OK);
    CHECK(samples_a[0].value_numerator == 55);
    CHECK(samples_b[0].validity == BH_VEHICLE_SIGNAL_NEVER_RECEIVED);
    samples_b[0].signal_id = 999U;
    CHECK(bh_vehicle_signal_decode_frame(&catalogue, &b, &input, 2U) ==
          BH_ERR_BAD_STATE);
    return 0;
}

static int test_random_malformed_frames(void)
{
    bh_vehicle_signal_definition_t item = definition(5U);
    item.bit_length = 32U;
    bh_vehicle_signal_catalogue_t catalogue;
    bh_vehicle_signal_sample_t sample;
    bh_vehicle_signal_store_t store;
    CHECK(bh_vehicle_signal_catalogue_init(&catalogue, &item, 1U) == BH_OK);
    CHECK(bh_vehicle_signal_store_init(&store, &catalogue, &sample, 1U) == BH_OK);

    uint32_t seed = 0xF00DCAFEU;
    for (uint32_t i = 0U; i < 10000U; i++) {
        seed = seed * 1664525U + 1013904223U;
        can_frame_t input = frame(1U, 0x123U, (uint8_t)(seed & 15U));
        input.data_len = (uint8_t)((seed >> 8U) & 15U);
        input.is_fd = (seed & 0x10000U) != 0U;
        input.kind = (seed & 0x20000U) != 0U
            ? CAN_FRAME_REMOTE : CAN_FRAME_DATA;
        for (uint32_t b = 0U; b < CAN_MAX_DATA_LEN; b++) {
            seed = seed * 1664525U + 1013904223U;
            input.data[b] = (uint8_t)seed;
        }
        bh_vehicle_signal_decode_frame(&catalogue, &store, &input, i);
    }
    return 0;
}

int main(void)
{
    if (test_unsigned_signed_and_scaling()) return 1;
    if (test_cross_byte_byte_orders_and_bit_limits()) return 1;
    if (test_invalid_definitions_and_overflow()) return 1;
    if (test_bus_identifier_length_and_freshness()) return 1;
    if (test_extended_id_and_store_capacity()) return 1;
    if (test_catalogue_limit_and_instances()) return 1;
    if (test_random_malformed_frames()) return 1;
    puts("test_vehicle_signals passed.");
    return 0;
}
