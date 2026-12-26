#ifndef VM_MANAGER_H
#define VM_MANAGER_H

#include <stdint.h>
#include <stdbool.h>
#include <bharat/uapi/vm_manager/contract.h>
#include <bharat/ipc/ipc.h>
#include <handle_table.h>
#include <bharat/uapi/service_status.h>

#define MAX_REGIONS 256
#define MAX_SPACES 64

// Legacy region entry
typedef struct {
    uint32_t region_id;
    uint32_t aspace_id;
    uint64_t vaddr;
    uint64_t size;
    uint32_t flags;
    vm_region_state_t state;
    bool in_use;
} region_entry_t;

// v1 authority types
typedef enum {
    BH_VM_RELEASE_DONE = 0, /* the kernel confirmed that the capability is gone */
    BH_VM_RELEASE_RETRY,    /* a CPU has not answered: it may still be held somewhere */
    BH_VM_RELEASE_FAILED    /* trying again does not help */
} bh_vm_release_t;

typedef struct {
    uint64_t space_id;
    bool is_process; /* the space that a client runs in, named by its process capability */
} bh_vm_kernel_space_ref_t;

typedef struct {
    uint32_t state;
    uint64_t vaddr;
    uint64_t size;
    uint64_t protection;
    uint64_t memory_type;
} bh_vm_kernel_query_result_t;

typedef struct {
    void *ctx;

    bharat_status_t (*space_create)(void *ctx, const bh_vm_create_space_request_v1_t *req,
                            bh_vm_kernel_space_ref_t *out_ref);

    bharat_status_t (*space_destroy)(void *ctx, bh_vm_kernel_space_ref_t space_ref);

    /* memory_cap names the memory to map. The mapping ends when it is revoked. */
    bharat_status_t (*map)(void *ctx, bh_vm_kernel_space_ref_t space_ref,
                   const bh_vm_map_request_v1_t *req, uint32_t memory_cap);

    bharat_status_t (*unmap)(void *ctx, bh_vm_kernel_space_ref_t space_ref,
                     uint64_t vaddr, uint64_t length);

    bharat_status_t (*protect)(void *ctx, bh_vm_kernel_space_ref_t space_ref,
                       uint64_t vaddr, uint64_t length,
                       uint64_t protection, uint64_t memory_type);

    bharat_status_t (*query)(void *ctx, bh_vm_kernel_space_ref_t space_ref,
                     uint64_t vaddr, bh_vm_kernel_query_result_t *out_res);

    /* Whether process_cap names the process with this identity, and that still exists. */
    bool (*client_alive)(void *ctx, uint32_t process_cap, uint64_t process_object_id);

    bh_vm_release_t (*release_cap)(void *ctx, uint32_t cap);
} bh_vm_authority_ops_t;

// v1 Region Service Record
typedef struct {
    bh_vm_region_handle_t public_handle;
    bh_vm_space_handle_t parent_space;
    uint64_t kernel_space_id;
    uint64_t kernel_space_generation;
    uint64_t vaddr;
    uint64_t length;
    uint64_t protection;
    uint64_t memory_type;
    uint32_t state; // bh_vm_region_state_v1_t
    uint32_t memory_cap; // kept as long as the region
    bool in_use;
} bh_vm_region_v1_t;

// v1 Space Service Record
typedef struct {
    bh_vm_space_handle_t public_handle;
    uint64_t kernel_space_id;
    uint32_t memory_profile;
    uint32_t timing_class;
    uint64_t owner_process; // kernel-attested identity of the client that created it
    uint32_t process_cap;   // names that client; ends with it
    bool attached;          // the space that the client runs in, used through process_cap
    bool in_use;
} bh_vm_space_v1_t;

// Global interfaces
void vm_manager_init(void);
/* Every space holds two kernel capabilities, an attached one and every region one. These
 * limits, not that of the kernel, keep one client from taking the room of the others. */
#define BH_VM_MAX_HELD_CAPS 256U
#define BH_VM_MAX_HELD_CAPS_PER_CLIENT 128U
#define BH_VM_MAX_SPACES_PER_CLIENT 8U

void vm_manager_loop(bharat_ipc_endpoint_t endpoint);
/* Receives one request, serves it for the process that the kernel says sent it, and
 * replies. Returns the status of the request, or of the receive if there was none.
 *
 * A client can use only the spaces that it created. CREATE and ATTACH need
 * a capability to the client's own process, and the space is given up when that process
 * ends. MAP needs the capability to the memory. */
bharat_status_t bh_vm_manager_poll_once(bharat_ipc_endpoint_t endpoint);
/* Ends the spaces of clients that are gone, and tries again to release capabilities. */
void bh_vm_manager_sweep(void);
/* Capabilities that the kernel has not confirmed as released. They count as held. */
uint32_t bh_vm_get_unreleased_caps_count(void);
bharat_status_t vm_manager_handle_map(const vm_req_map_t *req, vm_resp_map_t *resp);
bharat_status_t vm_manager_handle_unmap(const vm_req_unmap_t *req, vm_resp_unmap_t *resp);
bharat_status_t vm_manager_handle_protect(const vm_req_protect_t *req, vm_resp_protect_t *resp);
bharat_status_t vm_manager_handle_query(const vm_req_query_t *req, vm_resp_query_t *resp);
bharat_status_t vm_manager_handle_fault(const vm_req_fault_t *req, vm_resp_fault_t *resp);
bharat_status_t vm_manager_authorize(uint32_t opcode, const void *req, bharat_cap_handle_t caller_cap);

// v1 global interfaces
/* Installs one complete adapter. NULL restores fail-closed and returns unsupported. */
bharat_status_t bh_vm_set_authority_ops(const bh_vm_authority_ops_t *ops);
/* Checks that the kernel can create and end address spaces, then installs the adapter
 * that uses it. Only in the service itself, not in host tests. */
bharat_status_t bh_vm_install_native_kernel_ops(void);
bool bh_vm_authority_ops_installed(void);
int bh_vm_get_active_spaces_count(void);
int bh_vm_get_active_regions_count(void);

// Handlers for v1
bharat_status_t bh_vm_handle_create_space_v1(const bh_vm_create_space_request_v1_t *req, bh_vm_create_space_response_v1_t *resp);
/* process_cap is kept if this succeeds. */
bharat_status_t bh_vm_handle_attach_space_v1(const bh_vm_attach_space_request_v1_t *req, bh_vm_create_space_response_v1_t *resp, uint32_t process_cap);
bharat_status_t bh_vm_handle_destroy_space_v1(const bh_vm_destroy_space_request_v1_t *req, bh_vm_destroy_space_response_v1_t *resp);
bharat_status_t bh_vm_handle_map_v1(const bh_vm_map_request_v1_t *req, bh_vm_map_response_v1_t *resp);
bharat_status_t bh_vm_handle_map_with_cap_v1(const bh_vm_map_request_v1_t *req, bh_vm_map_response_v1_t *resp, uint32_t memory_cap);
bharat_status_t bh_vm_handle_unmap_v1(const bh_vm_unmap_request_v1_t *req, bh_vm_unmap_response_v1_t *resp);
bharat_status_t bh_vm_handle_protect_v1(const bh_vm_protect_request_v1_t *req, bh_vm_protect_response_v1_t *resp);
bharat_status_t bh_vm_handle_query_v1(const bh_vm_query_request_v1_t *req, bh_vm_query_response_v1_t *resp);

#endif // VM_MANAGER_H
