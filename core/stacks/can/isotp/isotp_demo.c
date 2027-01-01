#include "stack/can/isotp.h"
#include "stack/can/uds.h"

#include <stdio.h>

#define DEMO_QUEUE_CAPACITY 64U

typedef struct {
    can_frame_t frames[DEMO_QUEUE_CAPACITY];
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    bh_isotp_session_t *target;
} demo_bus_t;

static bh_status_t demo_tx(const can_frame_t *frame, void *context)
{
    demo_bus_t *bus = (demo_bus_t *)context;
    if (bus->count >= DEMO_QUEUE_CAPACITY) {
        return BH_ERR_BUFFER_FULL;
    }
    bus->frames[bus->tail] = *frame;
    bus->tail = (bus->tail + 1U) % DEMO_QUEUE_CAPACITY;
    bus->count++;
    return BH_OK;
}

static bh_status_t demo_pump(demo_bus_t *bus, uint64_t now_us)
{
    uint32_t processed = 0U;
    while (bus->count != 0U && processed < DEMO_QUEUE_CAPACITY) {
        can_frame_t frame = bus->frames[bus->head];
        bus->head = (bus->head + 1U) % DEMO_QUEUE_CAPACITY;
        bus->count--;
        bh_status_t status = bh_isotp_rx_feed(bus->target, &frame, now_us);
        if (status != BH_OK) {
            return status;
        }
        processed++;
    }
    return BH_OK;
}

static bh_status_t read_binary(uint16_t did, void *context,
                               uint8_t *output, uint16_t capacity,
                               uint16_t *length)
{
    const uint8_t *value = (const uint8_t *)context;
    uint32_t value_length;
    if (did == 0xF190U) {
        value_length = 11U;
        if (capacity < value_length) return BH_ERR_OVERFLOW;
        output[0] = 'B';
        output[1] = 'H';
        output[2] = '-';
        output[3] = 'B';
        output[4] = 'M';
        output[5] = 'S';
        output[6] = '-';
        output[7] = '0';
        output[8] = '0';
        output[9] = '1';
        output[10] = 0U;
    } else {
        (void)value;
        value_length = 4U;
        if (capacity < value_length) return BH_ERR_OVERFLOW;
        output[0] = (uint8_t)(did >> 8U);
        output[1] = (uint8_t)did;
        output[2] = 0x12U;
        output[3] = 0x34U;
    }
    *length = (uint16_t)value_length;
    return BH_OK;
}

int main(void)
{
    uint8_t app_rx[256];
    uint8_t ecu_rx[256];
    bh_isotp_session_t app;
    bh_isotp_session_t ecu;
    demo_bus_t app_to_ecu;
    demo_bus_t ecu_to_app;
    bh_uds_did_t did_entries[8];
    bh_uds_dtc_t dtc_entries[8];
    bh_uds_did_registry_t did_registry;
    bh_uds_dtc_registry_t dtc_registry;
    bh_uds_context_t uds;

    for (uint32_t i = 0U; i < DEMO_QUEUE_CAPACITY; i++) {
        app_to_ecu.frames[i] = (can_frame_t){0};
        ecu_to_app.frames[i] = (can_frame_t){0};
    }
    app_to_ecu.head = app_to_ecu.tail = app_to_ecu.count = 0U;
    ecu_to_app.head = ecu_to_app.tail = ecu_to_app.count = 0U;

    bh_isotp_config_t app_config = {
        .tx_can_id=0x7E0U, .rx_can_id=0x7E8U,
        .tx_is_extended=false, .rx_is_extended=false,
        .block_size=4U, .stmin_us=100U,
        .rx_timeout_us=100000U, .tx_timeout_us=100000U,
        .max_wait_frames=2U, .max_message_length=sizeof(app_rx),
    };
    bh_isotp_config_t ecu_config = {
        .tx_can_id=0x7E8U, .rx_can_id=0x7E0U,
        .tx_is_extended=false, .rx_is_extended=false,
        .block_size=4U, .stmin_us=100U,
        .rx_timeout_us=100000U, .tx_timeout_us=100000U,
        .max_wait_frames=2U, .max_message_length=sizeof(ecu_rx),
    };

    app_to_ecu.target = &ecu;
    ecu_to_app.target = &app;
    app_config.transmit = demo_tx;
    app_config.transmit_context = &app_to_ecu;
    ecu_config.transmit = demo_tx;
    ecu_config.transmit_context = &ecu_to_app;
    if (bh_isotp_init(&app, &app_config, app_rx, sizeof(app_rx)) != BH_OK ||
        bh_isotp_init(&ecu, &ecu_config, ecu_rx, sizeof(ecu_rx)) != BH_OK) {
        puts("demo initialization failed");
        return 1;
    }

    if (bh_uds_did_registry_init(&did_registry, did_entries, 8U) != BH_OK ||
        bh_uds_dtc_registry_init(&dtc_registry, dtc_entries, 8U) != BH_OK ||
        bh_uds_context_init(&uds, &did_registry, &dtc_registry) != BH_OK) {
        puts("UDS context initialization failed");
        return 1;
    }
    const uint16_t ids[] = {0xF190U, 0xF195U, 0xF184U, 0xF193U};
    for (uint32_t i = 0U; i < 4U; i++) {
        bh_uds_did_t entry = {
            .did=ids[i], .max_response_length=64U,
            .read=read_binary, .context=NULL,
        };
        if (bh_uds_did_registry_register(&did_registry, &entry) != BH_OK) {
            puts("DID registry registration failed");
            return 1;
        }
    }
    bh_uds_dtc_t faults[2] = {
        {.dtc_identifier=0xC12001U, .status=0x09U},
        {.dtc_identifier=0xD53004U, .status=0x08U},
    };
    if (bh_uds_dtc_registry_add(&dtc_registry, &faults[0]) != BH_OK ||
        bh_uds_dtc_registry_add(&dtc_registry, &faults[1]) != BH_OK) {
        puts("DTC registration failed");
        return 1;
    }

    uint8_t request[] = {0x22U, 0xF1U, 0x90U};
    uint64_t now_us = 0U;
    if (bh_isotp_tx_send(&app, request, sizeof(request), now_us) != BH_OK) {
        puts("diagnostic request transmission failed");
        return 1;
    }

    while (bh_isotp_rx_is_complete(&ecu) == false && now_us <= 100000U) {
        now_us += 1000U;
        bh_status_t pump_status = demo_pump(&app_to_ecu, now_us);
        bh_status_t app_status = bh_isotp_tx_poll(&app, now_us);
        bh_status_t ecu_status = bh_isotp_tx_poll(&ecu, now_us);
        bh_isotp_rx_poll(&ecu, now_us);
        if (pump_status != BH_OK || app_status == BH_ERR_TIMEOUT ||
            ecu_status == BH_ERR_TIMEOUT) {
            puts("demo ISO-TP timeout or queue failure");
            return 1;
        }
    }
    if (!bh_isotp_rx_is_complete(&ecu)) {
        puts("diagnostic request was not reconstructed");
        return 1;
    }

    uint8_t ecu_response[256];
    uint32_t ecu_response_length = 0U;
    bh_uds_error_t uds_error = BH_UDS_ERROR_NONE;
    bh_status_t uds_status = bh_uds_dispatch(
        &uds,
        bh_isotp_rx_buffer(&ecu),
        bh_isotp_rx_length(&ecu),
        ecu_response,
        sizeof(ecu_response),
        &ecu_response_length,
        &uds_error);
    if (uds_status != BH_OK || uds_error != BH_UDS_ERROR_NONE ||
        ecu_response_length < 5U ||
        ecu_response[0] != 0x62U ||
        ecu_response[1] != 0xF1U ||
        ecu_response[2] != 0x90U) {
        puts("UDS request response assertion failed");
        return 1;
    }

    bh_isotp_cancel(&ecu);
    bh_isotp_reset(&ecu);
    if (bh_isotp_tx_send(&ecu, ecu_response, ecu_response_length, now_us) != BH_OK) {
        puts("ECU response transmission failed");
        return 1;
    }
    while (bh_isotp_rx_is_complete(&app) == false && now_us <= 200000U) {
        now_us += 1000U;
        bh_status_t ecu_to_app_status = demo_pump(&ecu_to_app, now_us);
        bh_status_t app_to_ecu_status = demo_pump(&app_to_ecu, now_us);
        bh_status_t ecu_tx_status = bh_isotp_tx_poll(&ecu, now_us);
        bh_status_t app_rx_status = bh_isotp_rx_poll(&app, now_us);
        bh_status_t ecu_to_app_status2 = demo_pump(&ecu_to_app, now_us);
        if (ecu_to_app_status != BH_OK ||
            app_to_ecu_status != BH_OK ||
            ecu_to_app_status2 != BH_OK ||
            ecu_tx_status == BH_ERR_TIMEOUT ||
            app_rx_status == BH_ERR_TIMEOUT) {
            puts("demo response timeout or queue failure");
            return 1;
        }
    }
    if (!bh_isotp_rx_is_complete(&app) ||
        bh_isotp_rx_length(&app) != ecu_response_length) {
        puts("demo response reconstruction failed");
        return 1;
    }
    puts("demo complete: binary UDS response reconstructed");

    uint8_t malformed[] = {0x22U};
    uint8_t negative[32];
    uint32_t negative_length = 0U;
    bh_uds_error_t malformed_error = BH_UDS_ERROR_NONE;
    if (bh_uds_dispatch(&uds, malformed, sizeof(malformed),
                        negative, sizeof(negative),
                        &negative_length, &malformed_error) != BH_OK ||
        malformed_error != BH_UDS_ERROR_REQUEST_LENGTH ||
        negative_length != 3U ||
        negative[0] != 0x7FU ||
        negative[1] != 0x22U ||
        negative[2] != BH_UDS_NRC_INCORRECT_MESSAGE_LENGTH) {
        puts("malformed-request rejection assertion failed");
        return 1;
    }
    puts("demo complete: malformed request rejected");

    uint8_t unsupported_request[] = {0x22U, 0xFFU, 0xFFU};
    uint8_t unsupported_response[32];
    uint32_t unsupported_length = 0U;
    bh_uds_error_t unsupported_error = BH_UDS_ERROR_NONE;
    if (bh_uds_dispatch(&uds, unsupported_request, sizeof(unsupported_request),
                        unsupported_response, sizeof(unsupported_response),
                        &unsupported_length, &unsupported_error) != BH_OK ||
        unsupported_error != BH_UDS_ERROR_UNSUPPORTED_IDENTIFIER ||
        unsupported_length != 3U ||
        unsupported_response[2] != BH_UDS_NRC_REQUEST_OUT_OF_RANGE) {
        puts("unsupported-DID rejection assertion failed");
        return 1;
    }

    uint8_t insufficient_request[] = {0x22U, 0xF1U, 0x90U};
    uint8_t insufficient_response[4];
    uint32_t insufficient_length = 0U;
    bh_uds_error_t insufficient_error = BH_UDS_ERROR_NONE;
    if (bh_uds_dispatch(&uds, insufficient_request, sizeof(insufficient_request),
                        insufficient_response, sizeof(insufficient_response),
                        &insufficient_length, &insufficient_error) != BH_ERR_OVERFLOW ||
        insufficient_error != BH_UDS_ERROR_CALLBACK ||
        insufficient_length != 0U) {
        puts("insufficient-response-buffer assertion failed");
        return 1;
    }

    bh_isotp_reset(&app);
    can_frame_t missing_ff = {0};
    missing_ff.id = 0x7E8U;
    missing_ff.dlc = 8U;
    missing_ff.data_len = 8U;
    missing_ff.kind = CAN_FRAME_DATA;
    missing_ff.data[0] = 0x10U;
    missing_ff.data[1] = 100U;
    if (bh_isotp_rx_feed(&app, &missing_ff, 300000U) != BH_OK ||
        bh_isotp_rx_poll(&app, 400001U) != BH_ERR_TIMEOUT ||
        bh_isotp_last_error(&app) != BH_ISOTP_ERROR_TIMEOUT) {
        puts("transport timeout assertion failed");
        return 1;
    }
    puts("demo complete: unsupported DID, small buffer, and timeout handled");
    return 0;
}
