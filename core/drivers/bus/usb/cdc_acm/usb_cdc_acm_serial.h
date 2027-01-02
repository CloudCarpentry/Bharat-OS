// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_CDC_ACM_SERIAL_H
#define BHARAT_DRIVER_USB_CDC_ACM_SERIAL_H

#include "usb_cdc_acm.h"
#include "usb_transport.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t endpoint_address;
    bh_usb_dir_t direction;
    const uint8_t *out_data;
    uint8_t *in_data;
    size_t length;
} bh_usb_cdc_acm_bulk_request_t;

typedef struct {
    uint64_t transaction_id;
    uint8_t endpoint_address;
    bh_usb_dir_t direction;
    bh_usb_cdc_acm_status_t status;
    size_t bytes_transferred;
    uint32_t generation;
} bh_usb_cdc_acm_completion_t;

typedef struct {
    bh_usb_cdc_acm_status_t (*submit_bulk)(void *ctx, const bh_usb_cdc_acm_bulk_request_t *req,
                                           uint64_t txn_id, size_t *out_transferred);
    bh_usb_cdc_acm_status_t (*cancel)(void *ctx, uint64_t txn_id);
    bh_usb_cdc_acm_status_t (*reset_endpoint)(void *ctx, uint8_t ep);
    uint64_t (*now_ns)(void *ctx);
} bh_usb_cdc_acm_transport_ops_t;

typedef struct {
    uint8_t control_iface;
    uint8_t data_iface;
    bh_usb_endpoint_desc_t bulk_in;
    bh_usb_endpoint_desc_t bulk_out;

    bh_usb_cdc_acm_line_coding_t line_coding;
    bool line_coding_valid;
    uint16_t control_line_state;
    uint16_t break_duration_ms;
    uint16_t serial_state;

    uint8_t *tx_buf;
    size_t tx_cap;
    size_t tx_head;
    size_t tx_tail;
    size_t tx_count;

    uint8_t *rx_buf;
    size_t rx_cap;
    size_t rx_head;
    size_t rx_tail;
    size_t rx_count;

    uint8_t *tx_stage;
    size_t tx_stage_cap;
    uint8_t *rx_stage;
    size_t rx_stage_cap;

    bool connected;
    uint32_t generation;

    const bh_usb_cdc_acm_transport_ops_t *transport;
    void *transport_ctx;

    bool tx_busy;
    uint64_t tx_txn;
    uint32_t tx_gen;
    size_t tx_stage_len;
    uint64_t tx_deadline;
    bool tx_has_deadline;

    bool rx_busy;
    uint64_t rx_txn;
    uint32_t rx_gen;
    size_t rx_req_len;
    uint64_t rx_deadline;
    bool rx_has_deadline;

    uint64_t timeout_ns;

    uint64_t bytes_tx;
    uint64_t bytes_rx;
    uint64_t tx_transfers;
    uint64_t rx_transfers;
} bh_usb_cdc_acm_device_t;

typedef struct {
    uint8_t control_iface;
    uint8_t data_iface;
    bh_usb_endpoint_desc_t bulk_in;
    bh_usb_endpoint_desc_t bulk_out;
    uint8_t *tx_buf;
    size_t tx_cap;
    uint8_t *rx_buf;
    size_t rx_cap;
    uint8_t *tx_stage;
    size_t tx_stage_cap;
    uint8_t *rx_stage;
    size_t rx_stage_cap;
    uint64_t timeout_ns;
} bh_usb_cdc_acm_device_config_t;

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_device_init(
    bh_usb_cdc_acm_device_t *dev,
    const bh_usb_cdc_acm_device_config_t *cfg,
    const bh_usb_cdc_acm_transport_ops_t *transport,
    void *transport_ctx);

void bh_usb_cdc_acm_device_connect(bh_usb_cdc_acm_device_t *dev);
void bh_usb_cdc_acm_device_disconnect(bh_usb_cdc_acm_device_t *dev);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_device_reset(bh_usb_cdc_acm_device_t *dev);

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_set_line_coding(
    bh_usb_cdc_acm_device_t *dev, const bh_usb_cdc_acm_line_coding_t *lc);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_get_line_coding(
    bh_usb_cdc_acm_device_t *dev, bh_usb_cdc_acm_line_coding_t *out);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_set_control_line_state(
    bh_usb_cdc_acm_device_t *dev, uint16_t state);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_send_break(
    bh_usb_cdc_acm_device_t *dev, uint16_t duration_ms);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_update_serial_state(
    bh_usb_cdc_acm_device_t *dev, uint16_t state);

size_t bh_usb_cdc_acm_tx_free(const bh_usb_cdc_acm_device_t *dev);
size_t bh_usb_cdc_acm_rx_available(const bh_usb_cdc_acm_device_t *dev);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_tx_enqueue(
    bh_usb_cdc_acm_device_t *dev, const uint8_t *data, size_t len, size_t *out_enqueued);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_rx_dequeue(
    bh_usb_cdc_acm_device_t *dev, uint8_t *buf, size_t len, size_t *out_dequeued);

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_tx_flush(
    bh_usb_cdc_acm_device_t *dev, uint64_t *out_txn_id);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_rx_request(
    bh_usb_cdc_acm_device_t *dev, size_t len, uint64_t *out_txn_id);

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_on_completion(
    bh_usb_cdc_acm_device_t *dev, const bh_usb_cdc_acm_completion_t *comp);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_tick(
    bh_usb_cdc_acm_device_t *dev, uint64_t now_ns);

/* Manager for multiple devices. */
typedef struct {
    bh_usb_cdc_acm_device_t *devices[BH_USB_CDC_ACM_MAX_DEVICES];
    uint8_t count;
} bh_usb_cdc_acm_manager_t;

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_manager_init(bh_usb_cdc_acm_manager_t *mgr);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_manager_add(bh_usb_cdc_acm_manager_t *mgr,
                                                   bh_usb_cdc_acm_device_t *dev);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_manager_remove(bh_usb_cdc_acm_manager_t *mgr,
                                                      bh_usb_cdc_acm_device_t *dev);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_CDC_ACM_SERIAL_H */
