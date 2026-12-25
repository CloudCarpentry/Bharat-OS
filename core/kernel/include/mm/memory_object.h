#ifndef BHARAT_MM_MEMORY_OBJECT_H
#define BHARAT_MM_MEMORY_OBJECT_H

#include <stdint.h>
#include "capability.h"

/* Memory that a program allocated for itself. Its pages belong to the CAP_TYPE_MEMORY
 * capabilities that name them, and return to the allocator with the last one. Other
 * memory behind such a capability, for example a framebuffer, is never freed here. */

/* Serves BH_MEMORY_OP_CREATE. request and result are user addresses. */
kstatus_t bh_memory_object_create(capability_table_t *table, uintptr_t request,
                                  uintptr_t result);

/* One reference for each capability. Callable on any CPU. No effect on memory that
 * bh_memory_object_create() did not allocate. */
void bh_memory_object_acquire(uint64_t physical_base);
void bh_memory_object_release(uint64_t physical_base);

#endif /* BHARAT_MM_MEMORY_OBJECT_H */
