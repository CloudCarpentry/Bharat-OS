#ifndef NAMESVC_IPC_DISPATCH_H
#define NAMESVC_IPC_DISPATCH_H

#include <bharat/uapi/namesvc/contract.h>
#include <bharat/uapi/ipc/contract.h>
#include <bharat/uapi/ipc/envelope.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The start of a service that sent the message, as the kernel says, or 0 if it is no service */
uint64_t namesvc_registrant(const bh_ipc_receive_envelope_v1_t *env);

/* hdr->capability_transfer is what the kernel delivered with the message. The registry keeps it
 * only if the request was to register and the answer is OK. */
void namesvc_ipc_handle_request(const bharat_ipc_contract_header_t *hdr, const namesvc_ipc_req_t *req,
                                namesvc_ipc_res_t *res, uint64_t registrant);

#ifdef __cplusplus
}
#endif

#endif // NAMESVC_IPC_DISPATCH_H
