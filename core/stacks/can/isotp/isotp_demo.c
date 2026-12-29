#include "stack/can/isotp.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    bh_isotp_session_t *target;
} demo_bus_t;

static bh_status_t demo_tx(const can_frame_t *frame, void *context)
{
    demo_bus_t *bus = (demo_bus_t *)context;
    return bh_isotp_rx_feed(bus->target, frame, 0U);
}

int main(void)
{
    uint8_t app_rx[128];
    uint8_t ecu_rx[128];
    uint8_t request[] = {0x22, 0xF1, 0x90};
    uint8_t ecu_response[96];
    bh_isotp_session_t app;
    bh_isotp_session_t ecu;
    demo_bus_t app_bus;
    demo_bus_t ecu_bus;

    bh_isotp_config_t app_config = {
        .tx_can_id = 0x7E0U,
        .rx_can_id = 0x7E8U,
        .tx_is_extended = false,
        .rx_is_extended = false,
        .block_size = 4U,
        .stmin_us = 1000U,
        .rx_timeout_us = 100000U,
        .tx_timeout_us = 100000U,
        .max_wait_frames = 2U,
        .max_message_length = sizeof(app_rx),
    };
    bh_isotp_config_t ecu_config = {
        .tx_can_id = 0x7E8U,
        .rx_can_id = 0x7E0U,
        .tx_is_extended = false,
        .rx_is_extended = false,
        .block_size = 4U,
        .stmin_us = 1000U,
        .rx_timeout_us = 100000U,
        .tx_timeout_us = 100000U,
        .max_wait_frames = 2U,
        .max_message_length = sizeof(ecu_rx),
    };
    app_bus.target = &ecu;
    ecu_bus.target = &app;
    app_config.transmit = demo_tx;
    app_config.transmit_context = &app_bus;
    ecu_config.transmit = demo_tx;
    ecu_config.transmit_context = &ecu_bus;

    if (bh_isotp_init(&app, &app_config, app_rx, sizeof(app_rx)) != BH_OK ||
        bh_isotp_init(&ecu, &ecu_config, ecu_rx, sizeof(ecu_rx)) != BH_OK) {
        puts("demo initialization failed");
        return 1;
    }

    if (bh_isotp_tx_send(&app, request, sizeof(request), 0U) != BH_OK) {
        puts("diagnostic request transmission failed");
        return 1;
    }

    memcpy(ecu_response,
           "62F190BHARAT-OS-SIMULATED-ECU-DEVICE-INFORMATION",
           sizeof("62F190BHARAT-OS-SIMULATED-ECU-DEVICE-INFORMATION"));
    uint32_t response_length =
        (uint32_t)sizeof("62F190BHARAT-OS-SIMULATED-ECU-DEVICE-INFORMATION");
    if (bh_isotp_tx_send(&ecu, ecu_response, response_length, 1000U) != BH_OK) {
        puts("simulated ECU response transmission failed");
        return 1;
    }

    for (uint32_t us = 2000U; us <= 100000U; us += 1000U) {
        bh_status_t app_status = bh_isotp_tx_poll(&app, us);
        bh_status_t ecu_status = bh_isotp_tx_poll(&ecu, us);
        bh_isotp_rx_poll(&app, us);
        bh_isotp_rx_poll(&ecu, us);
        if (app_status == BH_ERR_TIMEOUT || ecu_status == BH_ERR_TIMEOUT) {
            puts("demo timeout handled");
            return 2;
        }
    }

    if (!bh_isotp_rx_is_complete(&app)) {
        puts("demo response reconstruction incomplete");
        return 1;
    }
    printf("demo response length=%u\n",
           bh_isotp_rx_length(&app));

    bh_isotp_reset(&app);
    bh_isotp_reset(&ecu);
    can_frame_t missing_ff;
    memset(&missing_ff, 0, sizeof(missing_ff));
    missing_ff.id = 0x7E8U;
    missing_ff.dlc = 8U;
    missing_ff.data_len = 8U;
    missing_ff.kind = CAN_FRAME_DATA;
    missing_ff.data[0] = 0x10U;
    missing_ff.data[1] = 100U;
    app.config.transmit = NULL;
    bh_isotp_rx_feed(&app, &missing_ff, 0U);
    if (bh_isotp_rx_poll(&app, 100001U) == BH_ERR_TIMEOUT) {
        puts("demo missing-frame timeout handled");
    }

    bh_isotp_reset(&app);
    can_frame_t malformed;
    memset(&malformed, 0, sizeof(malformed));
    malformed.id = 0x7E8U;
    malformed.dlc = 8U;
    malformed.data_len = 8U;
    malformed.kind = CAN_FRAME_REMOTE;
    malformed.data[0] = 0x00U;
    if (bh_isotp_rx_feed(&app, &malformed, 0U) != BH_OK &&
        bh_isotp_last_error(&app) == BH_ISOTP_ERROR_INVALID_FRAME) {
        puts("demo malformed-frame rejection handled");
    }

    bh_isotp_cancel(&ecu);
    bh_isotp_reset(&app);
    puts("demo complete");
    return 0;
}
