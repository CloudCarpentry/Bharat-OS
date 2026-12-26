#ifndef BHARAT_IPC_H
#define BHARAT_IPC_H

#include <stdint.h>
#include <stdbool.h>
#include <bharat/cap/cap.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file ipc.h
 * @brief Higher-level IPC wrapper above raw syscall/URPC.
 */

/* IPC Endpoint Handle Type */
typedef bharat_cap_handle_t bharat_ipc_endpoint_t;

/* Include UAPI contract and status headers for service-level IPC */
#include <bharat/uapi/ipc/contract.h>
#include <bharat/uapi/ipc/status.h>

/* IPC Message Header Struct - compatibility alias */
typedef bharat_ipc_contract_header_t bharat_ipc_msg_header_t;

/* IPC Send Request (data-only; rejects wire authority/reply integers) */
int32_t bharat_ipc_send(bharat_ipc_endpoint_t endpoint, const bharat_ipc_msg_header_t *header, const void *payload);

/* IPC Send Request with explicit kernel-mediated capability transfer */
int32_t bharat_ipc_send_cap(bharat_ipc_endpoint_t endpoint,
                            const bharat_ipc_msg_header_t *header,
                            const void *payload,
                            bharat_cap_handle_t cap_to_send,
                            uint64_t cap_send_rights);
int32_t bharat_ipc_send_cap_ex(bharat_ipc_endpoint_t endpoint,
                               const bharat_ipc_msg_header_t *header,
                               const void *payload,
                               bharat_cap_handle_t cap_to_send,
                               uint64_t cap_send_rights,
                               uint64_t timeout_ticks);

/* Close / release an IPC endpoint capability deterministically */
int32_t bharat_ipc_endpoint_close(bharat_ipc_endpoint_t endpoint);

/* V1 data receive: wire authority/reply integers are cleared. Capability
 * transfers are discarded by the kernel and rejected as unsupported. */
int32_t bharat_ipc_recv(bharat_ipc_endpoint_t endpoint, bharat_ipc_msg_header_t *header, void *payload_buf, uint32_t max_size);

/* Authenticated synchronous RPC using an ephemeral reply endpoint and
 * separate authority/reply capability slots. */
int32_t bharat_ipc_call(bharat_ipc_endpoint_t endpoint, const bharat_ipc_msg_header_t *req_header, const void *req_payload,
                        bharat_ipc_msg_header_t *rep_header, void *rep_payload_buf, uint32_t rep_max_size);

/* Extended timeout-aware APIs (scheduler ticks, UINT64_MAX waits forever,
 * zero polls). These units are not TIME_GET monotonic nanoseconds. */
int32_t bharat_ipc_send_ex(bharat_ipc_endpoint_t endpoint,
                           const bharat_ipc_msg_header_t *header,
                           const void *payload,
                           uint64_t timeout_ticks);
int32_t bharat_ipc_recv_ex(bharat_ipc_endpoint_t endpoint,
                           bharat_ipc_msg_header_t *header,
                           void *payload_buf,
                           uint32_t max_size,
                           uint64_t timeout_ticks);
int32_t bharat_ipc_recv_envelope(bharat_ipc_endpoint_t endpoint,
                                 bharat_ipc_msg_header_t *header,
                                 void *payload_buf,
                                 uint32_t max_size,
                                 bh_ipc_receive_envelope_v1_t *out_envelope);
int32_t bharat_ipc_recv_envelope_ex(bharat_ipc_endpoint_t endpoint,
                                    bharat_ipc_msg_header_t *header,
                                    void *payload_buf,
                                    uint32_t max_size,
                                    uint64_t timeout_ticks,
                                    bh_ipc_receive_envelope_v1_t *out_envelope);

/* What a service answers to one request */
typedef struct {
    bharat_ipc_endpoint_t reply_cap; /* from the envelope of the request; 0: no answer */
    bharat_ipc_msg_header_t header;
    const void *payload;
    bharat_cap_handle_t cap_to_send; /* 0, or a capability that the client gets */
    uint64_t cap_send_rights;
} bharat_ipc_answer_t;

/* Sends the answer, gives up answer->reply_cap and waits for the next request, in one system
 * call. Never waits for the client: an answer that it does not take is lost. Without an answer
 * this is bharat_ipc_recv_envelope_ex(). */
int32_t bharat_ipc_answer_and_recv(const bharat_ipc_answer_t *answer,
                                   bharat_ipc_endpoint_t endpoint,
                                   bharat_ipc_msg_header_t *header,
                                   void *payload_buf,
                                   uint32_t max_size,
                                   uint64_t timeout_ticks,
                                   bh_ipc_receive_envelope_v1_t *out_envelope);

int32_t bharat_ipc_call_ex(bharat_ipc_endpoint_t endpoint,
                           const bharat_ipc_msg_header_t *req_header,
                           const void *req_payload,
                           bharat_ipc_msg_header_t *rep_header,
                           void *rep_payload_buf,
                           uint32_t rep_max_size,
                           uint64_t timeout_ticks);
/* The same, with the rights to give away on req_header->capability_transfer, which
 * may then name any capability that can be shared, not only an endpoint. */
int32_t bharat_ipc_call_cap_ex(bharat_ipc_endpoint_t endpoint,
                               const bharat_ipc_msg_header_t *req_header,
                               const void *req_payload,
                               uint64_t cap_send_rights,
                               bharat_ipc_msg_header_t *rep_header,
                               void *rep_payload_buf,
                               uint32_t rep_max_size,
                               uint64_t timeout_ticks);

#ifdef __cplusplus
}
#endif

#endif // BHARAT_IPC_H
