#ifndef BHARAT_MM_VM_MEMORY_CAP_H
#define BHARAT_MM_VM_MEMORY_CAP_H

#include "capability.h"
#include "mm.h"

extern address_space_t kernel_space;

/* Maps the page that a memory capability names. Revoking the capability removes the
 * mapping again, from every CPU, before the revoke reports success. */
kstatus_t vm_memory_cap_map_page(capability_table_t *table, uint32_t cap_id,
                                 address_space_t *space, virt_addr_t va, uint32_t flags);

/* Removes such a mapping. K_ERR_VM_UNMAPPED if va was not mapped that way. */
kstatus_t vm_memory_cap_unmap_page(capability_table_t *table, uint32_t cap_id,
                                   address_space_t *space, virt_addr_t va);

#endif /* BHARAT_MM_VM_MEMORY_CAP_H */
