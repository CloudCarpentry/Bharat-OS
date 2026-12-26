#ifndef BHARAT_DISPLAY_BROKER_H
#define BHARAT_DISPLAY_BROKER_H

#include <stdbool.h>
#include <stdint.h>
#include <bharat/ipc/ipc.h>
#include <bharat/uapi/display/bharat_display_broker_v2_types.h>

#define BH_DISPLAY_BROKER_NAME "display_broker"
#define BH_DISPLAY_BROKER_SERVICE_ID 23U
#define BH_DISPLAY_BROKER_VERSION 2U

/* The operations that this service answers. The others need a compositor. */
typedef union {
    bharat_display_broker_v2_QueryDisplayModeReq_t mode;
    bharat_display_broker_v2_RequestDisplayLeaseReq_t request_lease;
    bharat_display_broker_v2_ReleaseDisplayLeaseReq_t release_lease;
    bharat_display_broker_v2_ReleaseBufferReq_t release_buffer;
    bharat_display_broker_v2_CreateBufferReq_t create_buffer;
    bharat_display_broker_v2_PresentRegionReq_t present;
    bharat_display_broker_v2_ProvideDisplayReq_t provide;
    uint8_t bytes[BHARAT_IPC_ENDPOINT_PAYLOAD_MAX - sizeof(bharat_ipc_msg_header_t)];
} bh_broker_request_t;

typedef union {
    uint32_t result; /* the first field of every response */
    bharat_display_broker_v2_EnumerateDisplaysResp_t displays;
    bharat_display_broker_v2_QueryDisplayModeResp_t mode;
    bharat_display_broker_v2_RequestDisplayLeaseResp_t request_lease;
    bharat_display_broker_v2_ReleaseDisplayLeaseResp_t release_lease;
    bharat_display_broker_v2_ReleaseBufferResp_t release_buffer;
    bharat_display_broker_v2_CreateBufferResp_t create_buffer;
    bharat_display_broker_v2_PresentRegionResp_t present;
    bharat_display_broker_v2_ProvideDisplayResp_t provide;
} bh_broker_response_t;

typedef struct {
    bharat_status_t status;
    uint32_t size;
    bh_broker_response_t response;
    uint32_t cap_to_send; /* 0, or the memory of a new buffer */
    bool kept_authority;  /* the capability of the request now belongs to the broker */
} bh_broker_answer_t;

void bh_broker_init(void);
void bh_broker_serve(const bharat_ipc_msg_header_t *header, const bh_broker_request_t *request,
                     const bh_ipc_receive_envelope_v1_t *envelope, bh_broker_answer_t *answer);

/* Memory, which a test replaces. slot: which buffer it is for. */
bool bh_broker_memory_open(uint32_t slot, uint64_t length, uint32_t *out_cap, const void **out);
void bh_broker_memory_close(uint32_t cap);
bool bh_broker_map_screen(uint32_t cap, uint64_t length, void **out);

#endif
