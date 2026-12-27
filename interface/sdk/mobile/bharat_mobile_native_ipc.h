#ifndef BHARAT_MOBILE_NATIVE_IPC_H
#define BHARAT_MOBILE_NATIVE_IPC_H

#include "bharat_mobile_sdk.h"

typedef struct bh_mobile_native_transport {
    uint32_t endpoint_cap;
    uint8_t  connected;
    uint8_t  reserved[3];
} bh_mobile_native_transport_t;

void bh_mobile_native_transport_init(bh_mobile_native_transport_t *tx);
void bh_mobile_native_transport_close(bh_mobile_native_transport_t *tx);

bh_tel_status_t bh_mobile_native_ipc_call(
    void *ctx,
    const bh_tel_msg_header_t *req_hdr,
    const void *req_payload,
    uint32_t req_len,
    bh_tel_msg_header_t *resp_hdr,
    void *resp_payload,
    uint32_t resp_cap,
    uint32_t *resp_len,
    uint32_t timeout_ms
);

#endif /* BHARAT_MOBILE_NATIVE_IPC_H */
