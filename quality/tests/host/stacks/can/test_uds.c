#include "stack/can/uds.h"

#include <stdint.h>
#include <stdio.h>

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "CHECK failed at line %d\n", __LINE__); return 1; } } while (0)

static bh_status_t read_voltage(uint16_t did, void *context,
                                uint8_t *output, uint16_t capacity,
                                uint16_t *length)
{
    (void)did;
    (void)context;
    if (capacity < 2U) return BH_ERR_OVERFLOW;
    output[0] = 0x92U;
    output[1] = 0x00U;
    *length = 2U;
    return BH_OK;
}

static bh_status_t read_binary(uint16_t did, void *context,
                               uint8_t *output, uint16_t capacity,
                               uint16_t *length)
{
    (void)context;
    if (capacity < 4U) return BH_ERR_OVERFLOW;
    output[0] = (uint8_t)(did >> 8U);
    output[1] = (uint8_t)did;
    output[2] = 0x12U;
    output[3] = 0x34U;
    *length = 4U;
    return BH_OK;
}

static int test_read_data(void)
{
    bh_uds_did_t entries[4];
    bh_uds_dtc_t dtcs[4];
    bh_uds_did_registry_t dids;
    bh_uds_dtc_registry_t dtcs_registry;
    bh_uds_context_t context;
    CHECK(bh_uds_did_registry_init(&dids, entries, 4U) == BH_OK);
    CHECK(bh_uds_dtc_registry_init(&dtcs_registry, dtcs, 4U) == BH_OK);
    CHECK(bh_uds_context_init(&context, &dids, &dtcs_registry) == BH_OK);

    bh_uds_did_t voltage = {0xF184U, 2U, read_voltage, NULL};
    bh_uds_did_t serial = {0xF190U, 4U, read_binary, NULL};
    CHECK(bh_uds_did_registry_register(&dids, &voltage) == BH_OK);
    CHECK(bh_uds_did_registry_register(&dids, &serial) == BH_OK);
    CHECK(bh_uds_did_registry_register(&dids, &voltage) ==
          BH_ERR_RESOURCE_EXHAUSTED);

    uint8_t request[] = {0x22U, 0xF1U, 0x84U};
    uint8_t response[32];
    uint32_t response_length = 0U;
    bh_uds_error_t error = BH_UDS_ERROR_NONE;
    CHECK(bh_uds_dispatch(&context, request, sizeof(request),
                          response, sizeof(response),
                          &response_length, &error) == BH_OK);
    CHECK(error == BH_UDS_ERROR_NONE);
    CHECK(response_length == 5U);
    CHECK(response[0] == 0x62U);
    CHECK(response[1] == 0xF1U);
    CHECK(response[2] == 0x84U);
    CHECK(response[3] == 0x92U);
    CHECK(response[4] == 0x00U);

    uint8_t two_request[] = {0x22U, 0xF1U, 0x84U, 0xF1U, 0x90U};
    CHECK(bh_uds_dispatch(&context, two_request, sizeof(two_request),
                          response, sizeof(response),
                          &response_length, &error) == BH_OK);
    CHECK(error == BH_UDS_ERROR_NONE);
    CHECK(response_length == 11U);

    uint8_t unknown[] = {0x22U, 0xFFU, 0xFFU};
    CHECK(bh_uds_dispatch(&context, unknown, sizeof(unknown),
                          response, sizeof(response),
                          &response_length, &error) == BH_OK);
    CHECK(error == BH_UDS_ERROR_UNSUPPORTED_IDENTIFIER);
    CHECK(response_length == 3U);
    CHECK(response[0] == 0x7FU && response[1] == 0x22U &&
          response[2] == 0x31U);

    uint8_t unsupported[] = {0x10U, 0x03U};
    CHECK(bh_uds_dispatch(&context, unsupported, sizeof(unsupported),
                          response, sizeof(response),
                          &response_length, &error) == BH_OK);
    CHECK(error == BH_UDS_ERROR_UNSUPPORTED_SERVICE);
    CHECK(response_length == 3U &&
          response[0] == 0x7FU &&
          response[1] == 0x10U &&
          response[2] == 0x11U);

    uint8_t malformed[] = {0x22U, 0xF1U};
    CHECK(bh_uds_dispatch(&context, malformed, sizeof(malformed),
                          response, sizeof(response),
                          &response_length, &error) == BH_OK);
    CHECK(error == BH_UDS_ERROR_REQUEST_LENGTH);
    CHECK(response_length == 3U &&
          response[2] == 0x13U);

    CHECK(bh_uds_dispatch(&context, request, sizeof(request),
                          response, 4U,
                          &response_length, &error) == BH_ERR_OVERFLOW);
    CHECK(error == BH_UDS_ERROR_CALLBACK);
    return 0;
}

static int test_dtc_and_capacity(void)
{
    bh_uds_did_t entries[1];
    bh_uds_dtc_t dtcs[2];
    bh_uds_did_registry_t dids;
    bh_uds_dtc_registry_t dtcs_registry;
    bh_uds_context_t context;
    CHECK(bh_uds_did_registry_init(&dids, entries, 1U) == BH_OK);
    CHECK(bh_uds_dtc_registry_init(&dtcs_registry, dtcs, 2U) == BH_OK);
    CHECK(bh_uds_context_init(&context, &dids, &dtcs_registry) == BH_OK);

    bh_uds_dtc_t first = {0xC12001U, 0x09U};
    bh_uds_dtc_t second = {0xD53004U, 0x08U};
    CHECK(bh_uds_dtc_registry_add(&dtcs_registry, &first) == BH_OK);
    CHECK(bh_uds_dtc_registry_add(&dtcs_registry, &second) == BH_OK);
    CHECK(bh_uds_dtc_registry_add(&dtcs_registry, &first) ==
          BH_ERR_RESOURCE_EXHAUSTED);
    CHECK(bh_uds_dtc_registry_count(&dtcs_registry) == 2U);

    uint8_t request[] = {0x19U, 0x02U, 0x09U};
    uint8_t response[32];
    uint32_t response_length = 0U;
    bh_uds_error_t error = BH_UDS_ERROR_NONE;
    CHECK(bh_uds_dispatch(&context, request, sizeof(request),
                          response, sizeof(response),
                          &response_length, &error) == BH_OK);
    CHECK(error == BH_UDS_ERROR_NONE);
    CHECK(response_length == 11U);
    CHECK(response[0] == 0x59U);
    CHECK(response[1] == 0x02U);
    CHECK(response[2] == 0x09U);
    CHECK(response[3] == 0xC1U);
    CHECK(response[4] == 0x20U);
    CHECK(response[5] == 0x01U);
    CHECK(response[6] == 0x09U);

    bh_uds_dtc_registry_t empty;
    bh_uds_dtc_t empty_entries[1];
    CHECK(bh_uds_dtc_registry_init(&empty, empty_entries, 1U) == BH_OK);
    bh_uds_context_t empty_context;
    CHECK(bh_uds_context_init(&empty_context, &dids, &empty) == BH_OK);
    CHECK(bh_uds_dispatch(&empty_context, request, sizeof(request),
                          response, sizeof(response),
                          &response_length, &error) == BH_OK);
    CHECK(response_length == 3U);

    uint8_t unsupported_subfn[] = {0x19U, 0x01U, 0x09U};
    CHECK(bh_uds_dispatch(&context, unsupported_subfn,
                          sizeof(unsupported_subfn),
                          response, sizeof(response),
                          &response_length, &error) == BH_OK);
    CHECK(error == BH_UDS_ERROR_UNSUPPORTED_SUB_FUNCTION);
    CHECK(response_length == 3U &&
          response[2] == BH_UDS_NRC_SUB_FUNCTION_NOT_SUPPORTED);

    uint8_t truncated[] = {0x19U, 0x02U};
    CHECK(bh_uds_dispatch(&context, truncated, sizeof(truncated),
                          response, sizeof(response),
                          &response_length, &error) == BH_OK);
    CHECK(error == BH_UDS_ERROR_REQUEST_LENGTH);
    return 0;
}

static int test_independent_ecu_and_malformed(void)
{
    bh_uds_did_t entries_a[2];
    bh_uds_did_t entries_b[2];
    bh_uds_dtc_t dtcs_a[2];
    bh_uds_dtc_t dtcs_b[2];
    bh_uds_did_registry_t dids_a;
    bh_uds_did_registry_t dids_b;
    bh_uds_dtc_registry_t dtcs_a_registry;
    bh_uds_dtc_registry_t dtcs_b_registry;
    bh_uds_context_t ecu_a;
    bh_uds_context_t ecu_b;

    CHECK(bh_uds_did_registry_init(&dids_a, entries_a, 2U) == BH_OK);
    CHECK(bh_uds_did_registry_init(&dids_b, entries_b, 2U) == BH_OK);
    CHECK(bh_uds_dtc_registry_init(&dtcs_a_registry, dtcs_a, 2U) == BH_OK);
    CHECK(bh_uds_dtc_registry_init(&dtcs_b_registry, dtcs_b, 2U) == BH_OK);
    CHECK(bh_uds_context_init(&ecu_a, &dids_a, &dtcs_a_registry) == BH_OK);
    CHECK(bh_uds_context_init(&ecu_b, &dids_b, &dtcs_b_registry) == BH_OK);

    bh_uds_did_t did_a = {0xF190U, 4U, read_binary, NULL};
    bh_uds_did_t did_b = {0xF195U, 4U, read_binary, NULL};
    CHECK(bh_uds_did_registry_register(&dids_a, &did_a) == BH_OK);
    CHECK(bh_uds_did_registry_register(&dids_b, &did_b) == BH_OK);

    uint8_t request_a[] = {0x22U, 0xF1U, 0x90U};
    uint8_t request_b[] = {0x22U, 0xF1U, 0x95U};
    uint8_t response_a[32];
    uint8_t response_b[32];
    uint32_t length_a = 0U;
    uint32_t length_b = 0U;
    bh_uds_error_t error_a = BH_UDS_ERROR_NONE;
    bh_uds_error_t error_b = BH_UDS_ERROR_NONE;
    CHECK(bh_uds_dispatch(&ecu_a, request_a, sizeof(request_a),
                          response_a, sizeof(response_a),
                          &length_a, &error_a) == BH_OK);
    CHECK(bh_uds_dispatch(&ecu_b, request_b, sizeof(request_b),
                          response_b, sizeof(response_b),
                          &length_b, &error_b) == BH_OK);
    CHECK(error_a == BH_UDS_ERROR_NONE &&
          error_b == BH_UDS_ERROR_NONE &&
          length_a == 7U && length_b == 7U);

    uint32_t seed = 0x12345678U;
    for (uint32_t i = 0U; i < 10000U; i++) {
        seed = seed * 1664525U + 1013904223U;
        uint8_t malformed[8];
        for (uint32_t j = 0U; j < sizeof(malformed); j++) {
            seed = seed * 1664525U + 1013904223U;
            malformed[j] = (uint8_t)seed;
        }
        uint8_t random_response[16];
        uint32_t random_length = 0U;
        bh_uds_error_t random_error = BH_UDS_ERROR_NONE;
        bh_status_t status = bh_uds_dispatch(
            &ecu_a, malformed, sizeof(malformed),
            random_response, sizeof(random_response),
            &random_length, &random_error);
        (void)status;
        CHECK(random_length <= sizeof(random_response));
    }
    return 0;
}

int main(void)
{
    if (test_read_data()) return 1;
    if (test_dtc_and_capacity()) return 1;
    if (test_independent_ecu_and_malformed()) return 1;
    puts("test_uds passed.");
    return 0;
}
