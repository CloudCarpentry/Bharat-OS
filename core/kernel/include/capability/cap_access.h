#ifndef BHARAT_CAPABILITY_CAP_ACCESS_H
#define BHARAT_CAPABILITY_CAP_ACCESS_H

#include "capability.h"
#include <stdbool.h>
#include <stdint.h>

/*
 * Memory or device access that was set up through a capability and stays in place
 * without looking at the capability again: a page mapping or a DMA mapping.
 *
 * Whoever sets up such access records it here first. Revoking the capability then
 * ends the access before the revoke reports success.
 *
 * Records belong to the CPU that owns the CSpace. Every call must run on that CPU,
 * outside interrupt context and without holding a lock.
 */
typedef struct cap_access cap_access_t;

/* Takes the access away on every CPU and device. If it fails the access counts as
 * still in place, and the same record is passed again on the next attempt. */
typedef kstatus_t (*cap_access_end_fn)(cap_access_t *access);

struct cap_access {
    cap_access_end_fn end;
    void *object;     /* what holds the mapping: an address space or a DMA buffer */
    void *context;    /* for end() only */
    uint64_t address; /* range inside object */
    uint64_t length;
    bool unmapped;    /* for end(): the mapping is gone, only a later step failed */
};

/* Records access that the caller is about to set up. The capability must be pinned,
 * and stay pinned until the access is in place or cancelled.
 * K_ERR_CAP_REVOKED if a revoke has started, K_ERR_VM_ALREADY_MAPPED if the range
 * overlaps recorded access to the same object. */
kstatus_t cap_access_begin(capability_table_t *table, uint32_t pinned_slot,
                           const cap_access_t *access);

/* Drops the record of access that could not be set up. */
void cap_access_cancel(const void *object, uint64_t address, uint64_t length);

/* Ends all recorded access inside the range. K_ERR_NOT_FOUND if there is none.
 * K_ERR_BUSY, with nothing changed, if a record is only partly inside. */
kstatus_t cap_access_end(const void *object, uint64_t address, uint64_t length);

/* Finds the access with that end function that covers address, and the capability in table
 * that it was set up through. K_ERR_NOT_FOUND if there is none. */
kstatus_t cap_access_find(const void *object, uint64_t address, cap_access_end_fn end,
                          const capability_table_t *table, uint32_t *out_cap_id);

/* Ends all recorded access to an object that is about to go away. */
kstatus_t cap_access_end_object(const void *object);

/* Ends all access that was set up through one capability. */
kstatus_t cap_access_end_capability(const bh_cap_locator_t *capability);

#endif /* BHARAT_CAPABILITY_CAP_ACCESS_H */
