#ifndef BHARAT_VM_CLIENT_H
#define BHARAT_VM_CLIENT_H

#include <stdint.h>
#include <bharat/ipc/ipc.h>
#include <bharat/uapi/system/vmm.h>
#include <bharat/uapi/vm_manager/contract_v1.h>

/* Address spaces that vm_manager keeps for this program. Every call returns a
 * bharat_status_t, 0 for success. Only the program that created a space can use it.
 * The spaces end with bh_vm_space_destroy(), at the latest when the program ends. */
typedef struct {
    bharat_ipc_endpoint_t service;
} bh_vm_client_t;

/* timeout_ticks for every request, in scheduler ticks */
#define BH_VM_CLIENT_TIMEOUT_TICKS 5000U

bharat_status_t bh_vm_client_open(bh_vm_client_t *client);
/* Closes only the connection. Spaces that were not destroyed stay until the program ends. */
void bh_vm_client_close(bh_vm_client_t *client);

/* profile: BH_VM_PROFILE_* */
bharat_status_t bh_vm_space_create(const bh_vm_client_t *client, uint32_t profile,
                                   bh_vm_space_handle_t *out_space);
/* Lends vm_manager the address space that this program runs in, only to change mappings
 * that it makes there itself. Regions mapped into it are memory of this program. They end
 * with bh_vm_space_destroy(), which leaves the program's other memory alone. */
bharat_status_t bh_vm_space_attach_own(const bh_vm_client_t *client,
                                       bh_vm_space_handle_t *out_space);
bharat_status_t bh_vm_space_destroy(const bh_vm_client_t *client, bh_vm_space_handle_t space);

/* memory_cap needs MEMORY_MAP and DELEGATE rights. protection: BH_VM_PROT_*.
 * Closing memory_cap ends the mapping. */
bharat_status_t bh_vm_region_map(const bh_vm_client_t *client, bh_vm_space_handle_t space,
                                 uint64_t address, uint64_t length, uint64_t protection,
                                 uint32_t memory_cap, bh_vm_region_handle_t *out_region);
bharat_status_t bh_vm_region_unmap(const bh_vm_client_t *client, bh_vm_space_handle_t space,
                                   bh_vm_region_handle_t region);
bharat_status_t bh_vm_region_protect(const bh_vm_client_t *client, bh_vm_space_handle_t space,
                                     bh_vm_region_handle_t region, uint64_t protection);
bharat_status_t bh_vm_region_query(const bh_vm_client_t *client, bh_vm_space_handle_t space,
                                   bh_vm_region_handle_t region,
                                   bh_vm_query_response_v1_t *out);

/* Zeroed memory of this program, as a capability. length: whole pages. */
bharat_status_t bh_memory_create(uint64_t length, uint32_t *out_memory_cap);
bharat_status_t bh_memory_close(uint32_t memory_cap);

#endif /* BHARAT_VM_CLIENT_H */
