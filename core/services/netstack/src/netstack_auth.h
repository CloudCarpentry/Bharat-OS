#ifndef NETSTACK_AUTH_H
#define NETSTACK_AUTH_H

#include <stdint.h>
#include <bharat/uapi/ipc/contract.h>
#include <bharat/uapi/ipc/envelope.h>
#include <bharat/uapi/capability/rights.h>
#include <bharat/cap/cap_validate.h>
#include "netstack_ipc.h"

/* Explicit network-service capability rights.
 *
 * These are NOT the generic kernel rights bits and are NOT equal to the
 * NETSTACK_RIGHT_* wire/status bits. A capability descriptor must carry
 * these service-specific right bits, and netstack_auth_map_rights() is the
 * single explicit translation to NETSTACK_RIGHT_* permissions. */
#define NETSTACK_CAP_RIGHT_CREATE    (1ULL << 48)
#define NETSTACK_CAP_RIGHT_BIND      (1ULL << 49)
#define NETSTACK_CAP_RIGHT_CONNECT   (1ULL << 50)
#define NETSTACK_CAP_RIGHT_SEND      (1ULL << 51)
#define NETSTACK_CAP_RIGHT_RECV      (1ULL << 52)
#define NETSTACK_CAP_RIGHT_CLOSE     (1ULL << 53)
#define NETSTACK_CAP_RIGHT_PRIV_PORT (1ULL << 54)

#define NETSTACK_CAP_RIGHT_ALL                                                \
    (NETSTACK_CAP_RIGHT_CREATE | NETSTACK_CAP_RIGHT_BIND |                    \
     NETSTACK_CAP_RIGHT_CONNECT | NETSTACK_CAP_RIGHT_SEND |                   \
     NETSTACK_CAP_RIGHT_RECV | NETSTACK_CAP_RIGHT_CLOSE |                     \
     NETSTACK_CAP_RIGHT_PRIV_PORT)

/* Trusted service identity supplied by the startup adapter. */
typedef struct {
    uint64_t boot_session_id;       /* required non-zero */
    uint64_t service_incarnation_id; /* 0 = not supplied by startup ABI */
    uint32_t service_id;            /* must be BHARAT_SERVICE_NETSTACK */
} netstack_service_identity_t;

/* Translate verified service capability rights to NETSTACK_RIGHT_* bits.
 * Generic rights bits (READ/WRITE/ENDPOINT_SEND/etc.) contribute nothing. */
uint32_t netstack_auth_map_rights(uint64_t authority_rights);

/* Capability rights mask required from the kernel descriptor for a given
 * NETSTACK_RIGHT_* combination. Returns 0 for an empty/unknown mask. */
uint64_t netstack_auth_cap_rights_for(uint32_t net_rights);

/* Validate the kernel-delivered authenticated receive envelope and map its
 * verified authority to a caller identity and NETSTACK_RIGHT_* mask.
 *
 * Fails closed on: malformed/absent envelope, missing required fields,
 * mismatched boot session or service incarnation, zero sender identity,
 * missing/invalid authority capability, wrong object type/scope, missing
 * required service right, owner mismatch, or missing/invalid reply capability
 * when a reply is required. The caller identity stays 64-bit. */
int32_t netstack_auth_verify_envelope(const netstack_service_identity_t *service,
                                      const bh_ipc_receive_envelope_v1_t *env,
                                      uint32_t opcode,
                                      uint32_t required_netstack_rights,
                                      int require_reply,
                                      uint64_t *out_caller_id,
                                      uint32_t *out_rights);

#endif /* NETSTACK_AUTH_H */
