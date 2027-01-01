#ifndef NETSTACK_TRANSPORT_H
#define NETSTACK_TRANSPORT_H

#include <stdint.h>
#include <bharat/uapi/ipc/contract.h>
#include <bharat/uapi/ipc/envelope.h>
#include "netstack_auth.h"
#include "netstack_ipc.h"

/* PROPOSED / DRAFT native network transport for owner review.
 * This is service-local and NOT a locked interface/ ABI. See
 * docs/reviews/BH-NET-RUNTIME-001A.md for the full design, profile matrix and
 * approval requirements.
 *
 * Control plane: fixed 28-byte request + 24-byte response contract payloads,
 * reusing opcodes 1..8 plus draft buffer registration opcodes 9..10.
 * Endpoint ceilings:
 *   default  128 B endpoint / 72 B contract payload  -> fits (28/24)
 *   NUMA     256 B endpoint / 200 B contract payload -> fits (28/24)
 *   RTOS      64 B endpoint /   8 B contract payload -> does NOT fit; fails
 *                                                        closed (see doc)
 * Data plane: bounded client-owned transfer buffers referenced by token.
 */
#define NETSTACK_COMPACT_ABI_DRAFT 1u

#define NETSTACK_OP_BUFFER_REGISTER 9u
#define NETSTACK_OP_BUFFER_RELEASE  10u

typedef struct {
    uint16_t sock_id;
    uint16_t port;       /* bind/connect/send destination port */
    uint16_t data_len;   /* send/recv length, or register size */
    uint16_t flags;      /* create: protocol; listen: backlog; register: rights */
    uint32_t addr;       /* bind/connect/send destination address */
    uint32_t generation; /* socket generation token */
    uint32_t transfer_id;/* transfer slot token (send/recv/release) */
    uint32_t offset;     /* byte offset into transfer buffer */
    uint32_t buffer_cap; /* memory capability handle (register only) */
} netstack_compact_req_t;

typedef struct {
    int32_t  status;
    int32_t  sock_id;
    uint32_t generation;
    uint32_t peer_addr;
    uint16_t peer_port;
    uint16_t data_len;
    uint32_t transfer_id;
} netstack_compact_resp_t;

_Static_assert(sizeof(netstack_compact_req_t) == 28u,
               "netstack_compact_req_t draft wire size");
_Static_assert(sizeof(netstack_compact_resp_t) == 24u,
               "netstack_compact_resp_t draft wire size");

typedef struct {
    netstack_service_identity_t identity;
} netstack_native_service_t;

void netstack_native_init(netstack_native_service_t *svc,
                          const netstack_service_identity_t *identity);

/* Authenticated entry point: verifies the kernel-delivered envelope, maps
 * authority, validates reply capability, bounds transfer buffers, and routes
 * to the existing netstack IPC socket handler. */
int32_t netstack_native_dispatch(const netstack_native_service_t *svc,
                                 const bh_ipc_receive_envelope_v1_t *env,
                                 const bharat_ipc_contract_header_t *hdr,
                                 const netstack_compact_req_t *creq,
                                 netstack_compact_resp_t *cresp);

#endif /* NETSTACK_TRANSPORT_H */
