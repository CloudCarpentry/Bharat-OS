#ifndef BHARAT_DISPLAY_BROKER_H
#define BHARAT_DISPLAY_BROKER_H

#include <stdbool.h>
#include <stdint.h>
#include <bharat/ipc/ipc.h>
#include <bharat/uapi/display/bharat_display_broker_v2_types.h>
#include <bharat/uapi/input/input_service.h>

#define BH_DISPLAY_BROKER_NAME "display_broker"
#define BH_DISPLAY_BROKER_SERVICE_ID 23U
#define BH_DISPLAY_BROKER_VERSION 2U
/* The most pixels that a window can have, times 4 */
#define BH_BROKER_CONTENT_MAX (16U * 1024U * 1024U)

/* The operations that this service answers */
typedef union {
    bharat_display_broker_v2_QueryDisplayModeReq_t mode;
    bharat_display_broker_v2_CreateBufferReq_t create_buffer;
    bharat_display_broker_v2_PresentRegionReq_t present;
    bharat_display_broker_v2_ProvideDisplayReq_t provide;
    bharat_display_broker_v2_CreateWindowReq_t create_window;
    bharat_display_broker_v2_DestroyWindowReq_t destroy_window;
    bharat_display_broker_v2_NextWindowEventsReq_t events;
    bharat_display_broker_v2_SetTextInputReq_t text_input;
    bharat_display_broker_v2_QueryWindowReq_t query_window;
    bharat_display_broker_v2_ControlWindowReq_t control;
    bharat_display_broker_v2_SetDesktopFrontReq_t front;
    bharat_display_broker_v2_SetThemeReq_t theme;
    bharat_display_broker_v2_ProvideGpuReq_t gpu;
    bharat_display_broker_v2_ProvideGpuMemoryReq_t gpu_memory;
    uint8_t bytes[BHARAT_IPC_ENDPOINT_PAYLOAD_MAX - sizeof(bharat_ipc_msg_header_t)];
} bh_broker_request_t;

typedef union {
    uint32_t result; /* the first field of every response */
    bharat_display_broker_v2_EnumerateDisplaysResp_t displays;
    bharat_display_broker_v2_QueryDisplayModeResp_t mode;
    bharat_display_broker_v2_CreateBufferResp_t create_buffer;
    bharat_display_broker_v2_PresentRegionResp_t present;
    bharat_display_broker_v2_ProvideDisplayResp_t provide;
    bharat_display_broker_v2_CreateWindowResp_t create_window;
    bharat_display_broker_v2_DestroyWindowResp_t destroy_window;
    bharat_display_broker_v2_NextWindowEventsResp_t events;
    bharat_display_broker_v2_SetTextInputResp_t text_input;
    bharat_display_broker_v2_QueryWindowResp_t query_window;
    bharat_display_broker_v2_ControlWindowResp_t control;
    bharat_display_broker_v2_SetDesktopFrontResp_t front;
    bharat_display_broker_v2_SetThemeResp_t theme;
    bharat_display_broker_v2_ProvideGpuResp_t gpu;
    bharat_display_broker_v2_ProvideGpuMemoryResp_t gpu_memory;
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
/* What the broker does without being asked: it reads the input devices, and takes
 * away the windows of programs that have ended. To be called often. */
void bh_broker_tick(void);
/* Makes visible on a GPU what was drawn since the last call. True if some of it has to wait
 * for the GPU: then this must be called again soon. Memory that is a screen needs nothing. */
bool bh_broker_show(void);

/* Whether bh_broker_tick() has to be called from time to time also when nothing happens */
bool bh_broker_has_windows(void);
/* Tells the programs that have new events. To be called after the two above. */
void bh_broker_tell_clients(void);

/* What a test replaces. slot: the number of a window. */
bool bh_broker_buffer_open(uint32_t slot, uint64_t length, uint32_t *out_cap, const void **out);
void bh_broker_buffer_close(uint32_t slot, uint32_t cap, uint64_t length);
uint32_t *bh_broker_content_open(uint32_t slot, uint64_t length);
void bh_broker_content_close(uint32_t slot);
bool bh_broker_map_screen(uint32_t cap, uint64_t length, void **out);
bool bh_broker_map_gpu_registers(uint32_t cap, uint64_t length, void **out);
bool bh_broker_client_has_ended(uint32_t life_cap);
/* Sends WINDOW_EVENTS_WAITING, without waiting */
void bh_broker_tell_client(uint32_t life_cap);
void bh_broker_close_life(uint32_t life_cap);
/* Up to BH_INPUT_SERVICE_MAX_EVENTS events. Fewer mean that there are no more now. */
uint32_t bh_broker_read_input(bh_input_service_event_t *out);
uint64_t bh_broker_now_ns(void);
void bh_broker_log(const char *line);

#endif
