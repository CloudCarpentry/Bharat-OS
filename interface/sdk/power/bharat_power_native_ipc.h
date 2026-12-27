#ifndef BHARAT_POWER_NATIVE_IPC_H
#define BHARAT_POWER_NATIVE_IPC_H

#include "bharat_power_sdk.h"

typedef struct bh_power_native_transport {
    uint32_t endpoint_cap;
    uint8_t  connected;
    uint8_t  reserved[3];
} bh_power_native_transport_t;

void bh_power_native_transport_init(bh_power_native_transport_t *tx);
void bh_power_native_transport_close(bh_power_native_transport_t *tx);

bh_pwr_status_t bh_power_native_ipc_call(
    void *ctx,
    const bh_pwr_msg_header_t *req_hdr,
    const void *req_payload,
    uint32_t req_len,
    bh_pwr_msg_header_t *resp_hdr,
    void *resp_payload,
    uint32_t resp_cap,
    uint32_t *resp_len,
    uint32_t timeout_ms
);

#endif /* BHARAT_POWER_NATIVE_IPC_H */
