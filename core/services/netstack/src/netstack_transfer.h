#ifndef NETSTACK_TRANSFER_H
#define NETSTACK_TRANSFER_H

#include <stdint.h>
#include "netstack_ipc.h"

/* Bounded, capability-backed data transfer slots.
 *
 * Lifecycle:
 *  - A slot is registered with a capability handle delivered by the trusted
 *    runtime/kernel adapter for a client-owned memory object. The adapter
 *    supplies netstack_transfer_cap_check_fn_t to validate that the handle is
 *    still live and belongs to the owner.
 *  - The returned token carries (slot index, slot generation). Stale tokens
 *    are rejected after release or reuse.
 *  - On every service access the capability is revalidated; if it was revoked
 *    the slot is invalidated and the operation fails closed.
 *  - Offsets and lengths are checked for overflow and bounded by the slot size.
 */
#define NETSTACK_TRANSFER_MAX_SLOTS 8u
#define NETSTACK_TRANSFER_MAX_SIZE  1024u

#define NETSTACK_TRANSFER_READ  (1u << 0) /* service may read client buffer (SEND) */
#define NETSTACK_TRANSFER_WRITE (1u << 1) /* service may write client buffer (RECV) */

typedef struct {
    void *ctx;
    /* Return 0 when the capability handle is live for owner_id with rights.
     * Non-zero means denied/revoked/stale. Checked on registration and use. */
    int32_t (*check)(void *ctx, uint32_t cap_handle, uint64_t owner_id, uint32_t rights);
} netstack_transfer_cap_check_t;

void netstack_transfer_init(const netstack_transfer_cap_check_t *check);

/* Register a bounded buffer. Returns a non-zero token or 0 on failure. */
uint32_t netstack_transfer_register(uint64_t owner_id, uint32_t cap_handle,
                                    uint16_t size, uint32_t rights);

/* Release a token owned by caller_id. */
int32_t netstack_transfer_release(uint64_t caller_id, uint32_t token);

/* Client-side access to its own registered buffer (also detects revocation). */
int32_t netstack_transfer_client_write(uint64_t owner_id, uint32_t token,
                                       uint16_t offset, const uint8_t *src, uint16_t len);
int32_t netstack_transfer_client_read(uint64_t owner_id, uint32_t token,
                                      uint16_t offset, uint8_t *dst, uint16_t len);

/* Service-side bounded copy from a client SEND buffer (read access). */
int32_t netstack_transfer_service_read(uint64_t caller_id, uint32_t token,
                                       uint16_t offset, uint8_t *dst, uint16_t len);

/* Service-side bounded copy into a client RECV buffer (write access). */
int32_t netstack_transfer_service_write(uint64_t caller_id, uint32_t token,
                                        uint16_t offset, const uint8_t *src, uint16_t len);

/* Validate token/owner/rights/bounds without copying (used before consuming
 * socket receive data so a bad buffer cannot silently drop stream bytes). */
int32_t netstack_transfer_validate(uint64_t caller_id, uint32_t token,
                                   uint16_t offset, uint16_t len, uint32_t required_rights);

#endif /* NETSTACK_TRANSFER_H */
