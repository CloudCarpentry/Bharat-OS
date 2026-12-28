#ifndef BHARAT_MM_MEMORY_OBJECT_H
#define BHARAT_MM_MEMORY_OBJECT_H

#include <stdint.h>
#include "capability.h"
#include "mm/mem_account.h"

/* Memory that a program allocated for itself. Its pages belong to the CAP_TYPE_MEMORY
 * capabilities that name them, and return to the allocator with the last one. Other
 * memory behind such a capability, for example a framebuffer, is never freed here. */

/* Zeroed memory with one reference, which account pays for. length: whole pages. */
kstatus_t bh_memory_object_alloc(mem_account_t *account, size_t length, uint64_t *out_base);

/* Where the kernel finds memory that bh_memory_object_alloc() returned */
void *bh_memory_object_address(uint64_t physical_base);

/* Serves BH_MEMORY_OP_CREATE. request and result are user addresses. */
kstatus_t bh_memory_object_create(capability_table_t *table, uintptr_t request,
                                  uintptr_t result);

/* Serves BH_MEMORY_OP_DERIVE. memory is the entry of memory_cap in table. */
kstatus_t bh_memory_object_derive(capability_table_t *table, const capability_entry_t *memory,
                                  uint32_t memory_cap, uintptr_t flags, uintptr_t result);

/* Serve BH_MEMORY_OP_WAIT and BH_MEMORY_OP_WAKE for the calling program, on any CPU. request is
 * a user address. */
kstatus_t bh_memory_object_wait(const bh_process_t *self, uint32_t cap_id, uintptr_t request);
kstatus_t bh_memory_object_wake(const bh_process_t *self, uint32_t cap_id, uintptr_t position,
                                uint32_t threads);

/* One reference for each capability. Callable on any CPU. No effect on memory that
 * bh_memory_object_create() did not allocate. */
void bh_memory_object_acquire(uint64_t physical_base);
void bh_memory_object_release(uint64_t physical_base);

#endif /* BHARAT_MM_MEMORY_OBJECT_H */
