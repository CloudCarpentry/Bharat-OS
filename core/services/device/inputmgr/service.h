#ifndef BHARAT_INPUTMGR_SERVICE_H
#define BHARAT_INPUTMGR_SERVICE_H

#include <stdbool.h>
#include <stdint.h>
#include <bharat/ipc/ipc.h>
#include <bharat/uapi/input/input_service.h>

typedef union {
    bh_input_service_drain_request_t drain;
    bh_input_service_provide_device_t device;
    uint8_t bytes[BHARAT_IPC_ENDPOINT_PAYLOAD_MAX - sizeof(bharat_ipc_msg_header_t)];
} bh_input_request_t;

typedef struct {
    bharat_status_t status;
    uint32_t size;
    bh_input_service_drain_response_t response;
    bool kept_authority; /* the capability of the request now belongs to the service */
} bh_input_answer_t;

void bh_input_service_init(void);
void bh_input_service_serve(const bharat_ipc_msg_header_t *header,
                            const bh_input_request_t *request,
                            const bh_ipc_receive_envelope_v1_t *envelope,
                            bh_input_answer_t *answer);

/* A device has interrupted */
void bh_input_service_interrupted(void);
/* What the service does without being asked: to be called after each of the two above. True if
 * there is more to do soon, without an interrupt. */
bool bh_input_service_tick(void);

/* What a test replaces. place: a number that no other memory of this service has. */
bool bh_input_map(uint32_t place, uint32_t cap, uint64_t length, void **out);
uint64_t bh_input_now(void);
void bh_input_log(const char *line);
/* bh_input_service_interrupted() is to be called after the next interrupt of the device with
 * these registers. False if it has none. */
bool bh_input_ask_interrupt(uint32_t registers_cap);
/* Sends EVENTS_WAITING, without waiting. False if there was no room. */
bool bh_input_tell_reader(uint32_t reader_cap);

#endif
