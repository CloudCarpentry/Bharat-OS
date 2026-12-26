#include "vm_manager.h"
#include <stddef.h>
#include <bharat/cap/cap_validate.h>
#include <bharat/cap/cap_authz.h>
#include <bharat/uapi/ipc/status.h>
#include <bharat/uapi/system/vmm.h>

// Handle library
#include <handle_table.h>

int32_t __attribute__((weak)) bharat_service_dispatch_authorize(
    uint32_t service_id,
    uint32_t opcode,
    const bharat_service_authz_desc_t *descs,
    uint32_t desc_count,
    bharat_cap_handle_t caller_cap,
    uint64_t target_object_id) {
    (void)service_id; (void)opcode; (void)descs; (void)desc_count;
    (void)caller_cap; (void)target_object_id;
    return BHARAT_IPC_STATUS_ERR_PERM;
}

// Custom basic mem/string implementations to ensure freestanding compilation
static void *local_memset(void *s, int c, size_t n) {
    unsigned char *p = (unsigned char *)s;
    while (n--) {
        *p++ = (unsigned char)c;
    }
    return s;
}

/* How long the spaces of a client that ended may stay, in scheduler ticks. */
#define VM_SWEEP_INTERVAL_TICKS 1000U
#define VM_SWEEP_INTERVAL_REQUESTS 32U

static region_entry_t region_table[MAX_REGIONS];
static uint32_t next_region_id = 1;

// v1 Storage and Handles
static bh_user_handle_table_t g_vm_space_handle_table;
static bh_user_handle_slot_t g_vm_space_slots[MAX_SPACES];
static bh_vm_space_v1_t g_vm_spaces[MAX_SPACES];

static bh_user_handle_table_t g_vm_region_handle_table;
static bh_user_handle_slot_t g_vm_region_slots[MAX_REGIONS];
static bh_vm_region_v1_t g_vm_regions[MAX_REGIONS];

static const region_entry_t *vm_manager_find_region(uint32_t region_id) {
    for (int i = 0; i < MAX_REGIONS; i++) {
        if (region_table[i].in_use && region_table[i].region_id == region_id) {
            return &region_table[i];
        }
    }
    return NULL;
}

// Fail-closed defaults. Production builds must replace these authority operations.
static bharat_status_t default_space_create(void *ctx, const bh_vm_create_space_request_v1_t *req, bh_vm_kernel_space_ref_t *out_ref) {
    (void)ctx; (void)req;
    (void)out_ref;
    return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
}

static bharat_status_t default_space_destroy(void *ctx, bh_vm_kernel_space_ref_t ref) {
    (void)ctx; (void)ref;
    return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
}

static bharat_status_t default_map(void *ctx, bh_vm_kernel_space_ref_t ref, const bh_vm_map_request_v1_t *req, uint32_t memory_cap) {
    (void)ctx; (void)ref; (void)req; (void)memory_cap;
    return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
}

static bharat_status_t default_unmap(void *ctx, bh_vm_kernel_space_ref_t ref, uint64_t vaddr, uint64_t length) {
    (void)ctx; (void)ref; (void)vaddr; (void)length;
    return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
}

static bharat_status_t default_protect(void *ctx, bh_vm_kernel_space_ref_t ref, uint64_t vaddr, uint64_t length, uint64_t protection, uint64_t memory_type) {
    (void)ctx; (void)ref; (void)vaddr; (void)length; (void)protection; (void)memory_type;
    return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
}

static bharat_status_t default_query(void *ctx, bh_vm_kernel_space_ref_t ref, uint64_t vaddr, bh_vm_kernel_query_result_t *out_res) {
    (void)ctx; (void)ref; (void)vaddr;
    (void)out_res;
    return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
}

static bool default_client_alive(void *ctx, uint32_t process_cap, uint64_t process_object_id) {
    (void)ctx; (void)process_cap; (void)process_object_id;
    return false;
}

static bh_vm_release_t default_release_cap(void *ctx, uint32_t cap) {
    (void)ctx; (void)cap;
    return BH_VM_RELEASE_DONE; /* without an adapter nothing is held */
}

static const bh_vm_authority_ops_t g_default_authority_ops = {
    .ctx = NULL,
    .space_create = default_space_create,
    .space_destroy = default_space_destroy,
    .map = default_map,
    .unmap = default_unmap,
    .protect = default_protect,
    .query = default_query,
    .client_alive = default_client_alive,
    .release_cap = default_release_cap
};

/* Service-local adapter selection; configured during single-threaded startup. */
static bh_vm_authority_ops_t g_authority_ops;
static bool g_authority_ops_installed;

bharat_status_t bh_vm_set_authority_ops(const bh_vm_authority_ops_t *ops) {
    if (!ops) {
        g_authority_ops = g_default_authority_ops;
        g_authority_ops_installed = false;
        return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
    }
    if (!ops->space_create || !ops->space_destroy || !ops->map ||
        !ops->unmap || !ops->protect || !ops->query ||
        !ops->client_alive || !ops->release_cap) {
        g_authority_ops = g_default_authority_ops;
        g_authority_ops_installed = false;
        return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
    }
    g_authority_ops = *ops;
    g_authority_ops_installed = true;
    return BHARAT_IPC_STATUS_OK;
}

bool bh_vm_authority_ops_installed(void) {
    return g_authority_ops_installed;
}

int bh_vm_get_active_spaces_count(void) {
    return (int)g_vm_space_handle_table.count;
}

int bh_vm_get_active_regions_count(void) {
    return (int)g_vm_region_handle_table.count;
}

static const bharat_service_authz_desc_t vm_manager_authz_descs[] = {
    {
        .opcode = VM_OP_MAP,
        .object_type = BHARAT_CAP_OBJ_VM_SPACE,
        .required_rights = BHARAT_CAP_RIGHT_WRITE,
        .required_feature_cap = BHARAT_MEM_CAP_PAGE_MAP,
    },
    {
        .opcode = VM_OP_FAULT,
        .object_type = BHARAT_CAP_OBJ_VM_SPACE,
        .required_rights = BHARAT_CAP_RIGHT_WRITE,
        .required_feature_cap = BHARAT_MEM_CAP_DEMAND_FAULT,
    },
    {
        .opcode = VM_OP_UNMAP,
        .object_type = BHARAT_CAP_OBJ_VM_SPACE,
        .required_rights = BHARAT_CAP_RIGHT_WRITE,
        .required_feature_cap = BHARAT_MEM_CAP_PAGE_MAP,
    },
    {
        .opcode = VM_OP_PROTECT,
        .object_type = BHARAT_CAP_OBJ_VM_SPACE,
        .required_rights = BHARAT_CAP_RIGHT_WRITE,
        .required_feature_cap = BHARAT_MEM_CAP_PAGE_PROTECT,
    },
    {
        .opcode = VM_OP_QUERY,
        .object_type = BHARAT_CAP_OBJ_VM_SPACE,
        .required_rights = BHARAT_CAP_RIGHT_READ,
        .required_feature_cap = BHARAT_MEM_CAP_PAGE_MAP,
    },
    {
        .opcode = BH_VM_OP_CREATE_SPACE_V1,
        .object_type = BHARAT_CAP_OBJ_VM_SPACE,
        .required_rights = BHARAT_CAP_RIGHT_WRITE,
        .required_feature_cap = BHARAT_MEM_CAP_PAGE_MAP,
    },
    {
        .opcode = BH_VM_OP_DESTROY_SPACE_V1,
        .object_type = BHARAT_CAP_OBJ_VM_SPACE,
        .required_rights = BHARAT_CAP_RIGHT_WRITE,
        .required_feature_cap = BHARAT_MEM_CAP_PAGE_MAP,
    },
    {
        .opcode = BH_VM_OP_MAP_V1,
        .object_type = BHARAT_CAP_OBJ_VM_SPACE,
        .required_rights = BHARAT_CAP_RIGHT_WRITE,
        .required_feature_cap = BHARAT_MEM_CAP_PAGE_MAP,
    },
    {
        .opcode = BH_VM_OP_UNMAP_V1,
        .object_type = BHARAT_CAP_OBJ_VM_SPACE,
        .required_rights = BHARAT_CAP_RIGHT_WRITE,
        .required_feature_cap = BHARAT_MEM_CAP_PAGE_MAP,
    },
    {
        .opcode = BH_VM_OP_PROTECT_V1,
        .object_type = BHARAT_CAP_OBJ_VM_SPACE,
        .required_rights = BHARAT_CAP_RIGHT_WRITE,
        .required_feature_cap = BHARAT_MEM_CAP_PAGE_PROTECT,
    },
    {
        .opcode = BH_VM_OP_QUERY_V1,
        .object_type = BHARAT_CAP_OBJ_VM_SPACE,
        .required_rights = BHARAT_CAP_RIGHT_READ,
        .required_feature_cap = BHARAT_MEM_CAP_PAGE_MAP,
    }
};

bharat_status_t vm_manager_authorize(
    uint32_t opcode,
    const void *req,
    bharat_cap_handle_t caller_cap)
{
    if (caller_cap == BHARAT_CAP_INVALID_HANDLE) {
        return BHARAT_IPC_STATUS_ERR_PERM;
    }

    uint64_t target_vm_space = 0;

    switch (opcode) {
        case BH_VM_OP_CREATE_SPACE_V1: {
            target_vm_space = 0;
            break;
        }
        case BH_VM_OP_DESTROY_SPACE_V1: {
            const bh_vm_destroy_space_request_v1_t *typed_req = (const bh_vm_destroy_space_request_v1_t *)req;
            target_vm_space = typed_req->vm_space_handle;
            break;
        }
        case BH_VM_OP_MAP_V1: {
            const bh_vm_map_request_v1_t *typed_req = (const bh_vm_map_request_v1_t *)req;
            target_vm_space = typed_req->vm_space_handle;
            break;
        }
        case BH_VM_OP_UNMAP_V1: {
            const bh_vm_unmap_request_v1_t *typed_req = (const bh_vm_unmap_request_v1_t *)req;
            target_vm_space = typed_req->vm_space_handle;
            break;
        }
        case BH_VM_OP_PROTECT_V1: {
            const bh_vm_protect_request_v1_t *typed_req = (const bh_vm_protect_request_v1_t *)req;
            target_vm_space = typed_req->vm_space_handle;
            break;
        }
        case BH_VM_OP_QUERY_V1: {
            const bh_vm_query_request_v1_t *typed_req = (const bh_vm_query_request_v1_t *)req;
            target_vm_space = typed_req->vm_space_handle;
            break;
        }
        case VM_OP_MAP: {
            const vm_req_map_t *typed_req = (const vm_req_map_t *)req;
            target_vm_space = typed_req->aspace_id;
            break;
        }
        case VM_OP_FAULT: {
            const vm_req_fault_t *typed_req = (const vm_req_fault_t *)req;
            target_vm_space = typed_req->aspace_id;
            break;
        }
        case VM_OP_UNMAP:
        case VM_OP_PROTECT:
        case VM_OP_QUERY: {
            uint32_t region_id = 0;
            if (opcode == VM_OP_UNMAP) {
                const vm_req_unmap_t *typed_req = (const vm_req_unmap_t *)req;
                region_id = typed_req->region_id;
            } else if (opcode == VM_OP_PROTECT) {
                const vm_req_protect_t *typed_req = (const vm_req_protect_t *)req;
                region_id = typed_req->region_id;
            } else {
                const vm_req_query_t *typed_req = (const vm_req_query_t *)req;
                region_id = typed_req->region_id;
            }

            const region_entry_t *region = vm_manager_find_region(region_id);
            if (!region) {
                return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
            }
            target_vm_space = region->aspace_id;
            break;
        }
        default:
            return BHARAT_IPC_STATUS_ERR_OPCODE;
    }

    return bharat_service_dispatch_authorize(
        VM_MANAGER_SERVICE_ID,
        opcode,
        vm_manager_authz_descs,
        sizeof(vm_manager_authz_descs) / sizeof(vm_manager_authz_descs[0]),
        caller_cap,
        target_vm_space
    );
}

void vm_manager_init(void) {
    local_memset(region_table, 0, sizeof(region_table));
    local_memset(g_vm_spaces, 0, sizeof(g_vm_spaces));
    local_memset(g_vm_regions, 0, sizeof(g_vm_regions));

    bh_user_handle_table_init(&g_vm_space_handle_table, g_vm_space_slots, MAX_SPACES);
    bh_user_handle_table_init(&g_vm_region_handle_table, g_vm_region_slots, MAX_REGIONS);
    g_authority_ops = g_default_authority_ops;
    g_authority_ops_installed = false;
}

bharat_status_t vm_manager_handle_map(const vm_req_map_t *req, vm_resp_map_t *resp) {
    for (int i = 0; i < MAX_REGIONS; i++) {
        if (!region_table[i].in_use) {
            region_table[i].in_use = true;
            region_table[i].region_id = next_region_id++;
            region_table[i].aspace_id = req->aspace_id;
            region_table[i].vaddr = req->vaddr;
            region_table[i].size = req->size;
            region_table[i].flags = req->flags;
            region_table[i].state = VM_REGION_DECLARED;

            resp->region_id = region_table[i].region_id;
            resp->status = BHARAT_IPC_STATUS_OK;
            return BHARAT_IPC_STATUS_OK;
        }
    }
    resp->status = BHARAT_IPC_STATUS_ERR_INTERNAL;
    return BHARAT_IPC_STATUS_ERR_INTERNAL;
}

bharat_status_t vm_manager_handle_unmap(const vm_req_unmap_t *req, vm_resp_unmap_t *resp) {
    for (int i = 0; i < MAX_REGIONS; i++) {
        if (region_table[i].in_use && region_table[i].region_id == req->region_id) {
            region_table[i].in_use = false;
            region_table[i].state = VM_REGION_REVOKED;
            resp->status = BHARAT_IPC_STATUS_OK;
            return BHARAT_IPC_STATUS_OK;
        }
    }
    resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
}

bharat_status_t vm_manager_handle_protect(const vm_req_protect_t *req, vm_resp_protect_t *resp) {
    for (int i = 0; i < MAX_REGIONS; i++) {
        if (region_table[i].in_use && region_table[i].region_id == req->region_id) {
            region_table[i].flags = req->new_flags;
            region_table[i].state = VM_REGION_VALIDATED;
            resp->status = BHARAT_IPC_STATUS_OK;
            return BHARAT_IPC_STATUS_OK;
        }
    }
    resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
}

bharat_status_t vm_manager_handle_query(const vm_req_query_t *req, vm_resp_query_t *resp) {
    for (int i = 0; i < MAX_REGIONS; i++) {
        if (region_table[i].region_id == req->region_id) {
            resp->region_id = region_table[i].region_id;
            resp->state = region_table[i].state;
            resp->vaddr = region_table[i].vaddr;
            resp->size = region_table[i].size;
            resp->status = BHARAT_IPC_STATUS_OK;
            return BHARAT_IPC_STATUS_OK;
        }
    }
    resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
}

bharat_status_t vm_manager_handle_fault(const vm_req_fault_t *req, vm_resp_fault_t *resp) {
    // For v0, fallback to metadata checks
    for (int i = 0; i < MAX_REGIONS; i++) {
        if (region_table[i].in_use && region_table[i].aspace_id == req->aspace_id) {
            if (req->fault_vaddr >= region_table[i].vaddr && req->fault_vaddr < (region_table[i].vaddr + region_table[i].size)) {
                region_table[i].state = VM_REGION_ACTIVE;
                resp->action = 0; // Resolved
                return BHARAT_IPC_STATUS_OK;
            }
        }
    }
    resp->action = -1; // Kill
    return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
}

/* Capabilities whose record is gone, but which the kernel has not confirmed as released.
 * More entries than the kernel gives a process capability slots, so it cannot overflow. */
#define MAX_UNRELEASED 1024U
typedef struct {
    uint32_t cap; /* 0 for a free entry */
    bool failed;  /* for good: only its place stays taken */
} unreleased_cap_t;
static unreleased_cap_t g_unreleased[MAX_UNRELEASED];
static uint32_t g_unreleased_count;

static void release_cap(uint32_t cap) {
    if (cap == 0U) return;
    const bh_vm_release_t result = g_authority_ops.release_cap(g_authority_ops.ctx, cap);
    if (result == BH_VM_RELEASE_DONE) return;
    for (uint32_t i = 0; i < MAX_UNRELEASED; ++i) {
        if (g_unreleased[i].cap != 0U) continue;
        g_unreleased[i] = (unreleased_cap_t){.cap = cap, .failed = result == BH_VM_RELEASE_FAILED};
        ++g_unreleased_count;
        return;
    }
}

static void release_again(void) {
    if (g_unreleased_count == 0U) return;
    for (uint32_t i = 0; i < MAX_UNRELEASED; ++i) {
        const unreleased_cap_t entry = g_unreleased[i];
        if (entry.cap == 0U || entry.failed) continue;
        g_unreleased[i] = (unreleased_cap_t){0};
        --g_unreleased_count;
        release_cap(entry.cap); /* finds the entry free if it has to wait again */
    }
}

uint32_t bh_vm_get_unreleased_caps_count(void) {
    return g_unreleased_count;
}

static void forget_region(bh_vm_region_v1_t *region) {
    release_cap(region->memory_cap);
    bh_user_handle_revoke(&g_vm_region_handle_table, region->public_handle);
    local_memset(region, 0, sizeof(*region));
}

static bh_vm_kernel_space_ref_t kernel_space(const bh_vm_space_v1_t *space) {
    return (bh_vm_kernel_space_ref_t){.space_id = space->kernel_space_id,
                                      .is_process = space->attached};
}

static bh_vm_space_v1_t *free_space_record(void) {
    for (int i = 0; i < MAX_SPACES; i++) {
        if (!g_vm_spaces[i].in_use) return &g_vm_spaces[i];
    }
    return NULL;
}

static bool valid_v1_request(uint32_t abi_version, uint32_t struct_size, size_t expected) {
    return abi_version == BH_VM_INTERFACE_VERSION_V1 && struct_size == expected;
}

// -----------------------------------------------------------------------------
// v1 Interfaces Implementation
// -----------------------------------------------------------------------------

bharat_status_t bh_vm_handle_create_space_v1(const bh_vm_create_space_request_v1_t *req, bh_vm_create_space_response_v1_t *resp) {
    if (!req || !resp) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    local_memset(resp, 0, sizeof(bh_vm_create_space_response_v1_t));
    resp->abi_version = BH_VM_INTERFACE_VERSION_V1;
    resp->struct_size = sizeof(bh_vm_create_space_response_v1_t);

    if (req->abi_version != BH_VM_INTERFACE_VERSION_V1 || req->struct_size != sizeof(bh_vm_create_space_request_v1_t)) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    // Allocate Space Record
    bh_vm_space_v1_t *space = free_space_record();
    if (!space) {
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return BHARAT_IPC_STATUS_ERR_LENGTH;
    }

    bh_vm_kernel_space_ref_t k_ref = {0};
    int k_res = g_authority_ops.space_create(g_authority_ops.ctx, req, &k_ref);
    if (k_res != 0) {
        resp->status = k_res;
        return k_res;
    }

    space->in_use = true;
    space->kernel_space_id = k_ref.space_id;
    space->memory_profile = req->memory_profile;
    space->timing_class = req->timing_class;

    bh_handle_t h_space = 0;
    int h_status = bh_user_handle_alloc(&g_vm_space_handle_table, space, BHARAT_CAP_OBJ_VM_SPACE, BHARAT_CAP_RIGHT_WRITE | BHARAT_CAP_RIGHT_READ, &h_space);
    if (h_status != BH_HANDLE_TABLE_SUCCESS) {
        g_authority_ops.space_destroy(g_authority_ops.ctx, k_ref);
        space->in_use = false;
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return BHARAT_IPC_STATUS_ERR_LENGTH;
    }

    space->public_handle = h_space;

    resp->status = BHARAT_IPC_STATUS_OK;
    resp->vm_space_handle = h_space;
    return BHARAT_IPC_STATUS_OK;
}

bharat_status_t bh_vm_handle_attach_space_v1(const bh_vm_attach_space_request_v1_t *req, bh_vm_create_space_response_v1_t *resp, uint32_t process_cap) {
    if (!req || !resp) return BHARAT_IPC_STATUS_ERR_INVALID;
    *resp = (bh_vm_create_space_response_v1_t){.abi_version = BH_VM_INTERFACE_VERSION_V1,
        .struct_size = sizeof(*resp), .status = BHARAT_IPC_STATUS_ERR_INVALID};
    if (!valid_v1_request(req->abi_version, req->struct_size, sizeof(*req)) || process_cap == 0U)
        return resp->status;

    bh_vm_space_v1_t *space = free_space_record();
    bh_handle_t handle = 0;
    if (!space ||
        bh_user_handle_alloc(&g_vm_space_handle_table, space, BHARAT_CAP_OBJ_VM_SPACE,
                             BHARAT_CAP_RIGHT_WRITE | BHARAT_CAP_RIGHT_READ,
                             &handle) != BH_HANDLE_TABLE_SUCCESS) {
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return resp->status;
    }
    /* Programs run in a space with address translation, or could not attach it. */
    *space = (bh_vm_space_v1_t){.public_handle = handle, .kernel_space_id = process_cap,
        .memory_profile = BH_VM_PROFILE_MMU, .process_cap = process_cap,
        .attached = true, .in_use = true};
    resp->vm_space_handle = handle;
    resp->status = BHARAT_IPC_STATUS_OK;
    return resp->status;
}

bharat_status_t bh_vm_handle_destroy_space_v1(const bh_vm_destroy_space_request_v1_t *req, bh_vm_destroy_space_response_v1_t *resp) {
    if (!req || !resp) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    local_memset(resp, 0, sizeof(bh_vm_destroy_space_response_v1_t));
    resp->abi_version = BH_VM_INTERFACE_VERSION_V1;
    resp->struct_size = sizeof(bh_vm_destroy_space_response_v1_t);

    if (!valid_v1_request(req->abi_version, req->struct_size, sizeof(*req))) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return resp->status;
    }

    bh_vm_space_v1_t *space = NULL;
    int h_res = bh_user_handle_lookup(&g_vm_space_handle_table, req->vm_space_handle, BHARAT_CAP_OBJ_VM_SPACE, (void **)&space, NULL);
    if (h_res != BH_HANDLE_TABLE_SUCCESS || !space) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    }

    // Unmap all region mapping records associated with this VM space first
    for (int i = 0; i < MAX_REGIONS; i++) {
        if (g_vm_regions[i].in_use && g_vm_regions[i].parent_space == req->vm_space_handle) {
            bh_vm_kernel_space_ref_t k_space = kernel_space(space);
            int32_t status = g_authority_ops.unmap(g_authority_ops.ctx, k_space, g_vm_regions[i].vaddr, g_vm_regions[i].length);
            if (status != BHARAT_IPC_STATUS_OK) {
                resp->status = status;
                return status;
            }
            forget_region(&g_vm_regions[i]);
        }
    }

    if (!space->attached) {
        int32_t status = g_authority_ops.space_destroy(g_authority_ops.ctx, kernel_space(space));
        if (status != BHARAT_IPC_STATUS_OK) {
            resp->status = status;
            return status;
        }
    }

    release_cap(space->process_cap);
    bh_user_handle_revoke(&g_vm_space_handle_table, req->vm_space_handle);
    local_memset(space, 0, sizeof(bh_vm_space_v1_t));

    resp->status = BHARAT_IPC_STATUS_OK;
    return BHARAT_IPC_STATUS_OK;
}

bharat_status_t bh_vm_handle_map_v1(const bh_vm_map_request_v1_t *req, bh_vm_map_response_v1_t *resp) {
    return bh_vm_handle_map_with_cap_v1(req, resp, 0U);
}

bharat_status_t bh_vm_handle_map_with_cap_v1(const bh_vm_map_request_v1_t *req, bh_vm_map_response_v1_t *resp, uint32_t memory_cap) {
    if (!req || !resp) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    local_memset(resp, 0, sizeof(bh_vm_map_response_v1_t));
    resp->abi_version = BH_VM_INTERFACE_VERSION_V1;
    resp->struct_size = sizeof(bh_vm_map_response_v1_t);

    if (req->abi_version != BH_VM_INTERFACE_VERSION_V1 || req->struct_size != sizeof(bh_vm_map_request_v1_t)) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    // Zero-size validation
    if (req->size == 0) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    // Alignment validation (page size 4KB)
    if ((req->vaddr % 4096 != 0) || (req->size % 4096 != 0)) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    // Overflow validation
    if (req->vaddr + req->size < req->vaddr) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    // Canonical virtual address bounds check
    if (req->vaddr < 0x1000 || (req->vaddr + req->size) > 0x00007FFFFFFFF000) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    // W^X check (2 is write, 4 is execute)
    if ((req->protection & 2) && (req->protection & 4)) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    // Lookup space
    bh_vm_space_v1_t *space = NULL;
    int h_res = bh_user_handle_lookup(&g_vm_space_handle_table, req->vm_space_handle, BHARAT_CAP_OBJ_VM_SPACE, (void **)&space, NULL);
    if (h_res != BH_HANDLE_TABLE_SUCCESS || !space) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    }

    // Unsupported demand paging under constrained profiles (e.g. MPU profile)
    if (space->memory_profile == 0) { // MEM_PROFILE_MPU_ONLY
        // Dynamic map on MPU may be unsupported if timing is hard RT
        if (space->timing_class == 4) { // VM_TIMING_HARD_RT
            resp->status = BHARAT_IPC_STATUS_ERR_INVALID; // UNSUPPORTED
            return BHARAT_IPC_STATUS_ERR_INVALID;
        }
    }

    // Overlap validation
    for (int i = 0; i < MAX_REGIONS; i++) {
        if (g_vm_regions[i].in_use && g_vm_regions[i].parent_space == req->vm_space_handle) {
            uint64_t existing_start = g_vm_regions[i].vaddr;
            uint64_t existing_end = existing_start + g_vm_regions[i].length;

            if (req->vaddr < existing_end && existing_start < req->vaddr + req->size) {
                resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
                return BHARAT_IPC_STATUS_ERR_INVALID;
            }
        }
    }

    // Reserve a region slot
    bh_vm_region_v1_t *region = NULL;
    for (int i = 0; i < MAX_REGIONS; i++) {
        if (!g_vm_regions[i].in_use) {
            region = &g_vm_regions[i];
            break;
        }
    }

    if (!region) {
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return BHARAT_IPC_STATUS_ERR_LENGTH;
    }

    /* Before the mapping, so that no mapping can be left without a record */
    bh_handle_t h_region = 0;
    int h_status = bh_user_handle_alloc(&g_vm_region_handle_table, region, BHARAT_CAP_OBJ_VM_SPACE, BHARAT_CAP_RIGHT_WRITE | BHARAT_CAP_RIGHT_READ, &h_region);
    if (h_status != BH_HANDLE_TABLE_SUCCESS) {
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return BHARAT_IPC_STATUS_ERR_LENGTH;
    }

    // Call canonical authority MAP
    bh_vm_kernel_space_ref_t k_space = kernel_space(space);
    int k_res = g_authority_ops.map(g_authority_ops.ctx, k_space, req, memory_cap);
    if (k_res != 0) {
        bh_user_handle_revoke(&g_vm_region_handle_table, h_region);
        resp->status = k_res;
        return k_res;
    }

    region->in_use = true;
    region->parent_space = req->vm_space_handle;
    region->kernel_space_id = space->kernel_space_id;
    region->vaddr = req->vaddr;
    region->length = req->size;
    region->protection = req->protection;
    region->memory_type = req->memory_type;
    region->state = BH_VM_REGION_STATE_MAPPED_V1;

    region->public_handle = h_region;
    region->memory_cap = memory_cap;

    resp->status = BHARAT_IPC_STATUS_OK;
    resp->region_handle = h_region;
    return BHARAT_IPC_STATUS_OK;
}

bharat_status_t bh_vm_handle_unmap_v1(const bh_vm_unmap_request_v1_t *req, bh_vm_unmap_response_v1_t *resp) {
    if (!req || !resp) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    local_memset(resp, 0, sizeof(bh_vm_unmap_response_v1_t));
    resp->abi_version = BH_VM_INTERFACE_VERSION_V1;
    resp->struct_size = sizeof(bh_vm_unmap_response_v1_t);

    if (!valid_v1_request(req->abi_version, req->struct_size, sizeof(*req))) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return resp->status;
    }

    bh_vm_space_v1_t *space = NULL;
    int h_res = bh_user_handle_lookup(&g_vm_space_handle_table, req->vm_space_handle, BHARAT_CAP_OBJ_VM_SPACE, (void **)&space, NULL);
    if (h_res != BH_HANDLE_TABLE_SUCCESS || !space) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    }

    bh_vm_region_v1_t *region = NULL;
    h_res = bh_user_handle_lookup(&g_vm_region_handle_table, req->region_handle, BHARAT_CAP_OBJ_VM_SPACE, (void **)&region, NULL);
    if (h_res != BH_HANDLE_TABLE_SUCCESS || !region) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    }

    if (region->parent_space != req->vm_space_handle) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    // Call canonical authority UNMAP
    bh_vm_kernel_space_ref_t k_space = kernel_space(space);
    int k_res = g_authority_ops.unmap(g_authority_ops.ctx, k_space, region->vaddr, region->length);
    if (k_res != 0) {
        resp->status = k_res;
        return k_res;
    }

    forget_region(region);

    resp->status = BHARAT_IPC_STATUS_OK;
    return BHARAT_IPC_STATUS_OK;
}

bharat_status_t bh_vm_handle_protect_v1(const bh_vm_protect_request_v1_t *req, bh_vm_protect_response_v1_t *resp) {
    if (!req || !resp) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    local_memset(resp, 0, sizeof(bh_vm_protect_response_v1_t));
    resp->abi_version = BH_VM_INTERFACE_VERSION_V1;
    resp->struct_size = sizeof(bh_vm_protect_response_v1_t);

    if (!valid_v1_request(req->abi_version, req->struct_size, sizeof(*req))) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return resp->status;
    }

    // W^X check
    if ((req->new_protection & 2) && (req->new_protection & 4)) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    bh_vm_space_v1_t *space = NULL;
    int h_res = bh_user_handle_lookup(&g_vm_space_handle_table, req->vm_space_handle, BHARAT_CAP_OBJ_VM_SPACE, (void **)&space, NULL);
    if (h_res != BH_HANDLE_TABLE_SUCCESS || !space) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    }

    bh_vm_region_v1_t *region = NULL;
    h_res = bh_user_handle_lookup(&g_vm_region_handle_table, req->region_handle, BHARAT_CAP_OBJ_VM_SPACE, (void **)&region, NULL);
    if (h_res != BH_HANDLE_TABLE_SUCCESS || !region) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    }

    if (region->parent_space != req->vm_space_handle) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    // Call canonical authority protect
    bh_vm_kernel_space_ref_t k_space = kernel_space(space);
    int k_res = g_authority_ops.protect(g_authority_ops.ctx, k_space, region->vaddr, region->length, req->new_protection, region->memory_type);
    if (k_res != 0) {
        resp->status = k_res;
        return k_res;
    }

    // Updatecached protection only after success
    region->protection = req->new_protection;

    resp->status = BHARAT_IPC_STATUS_OK;
    return BHARAT_IPC_STATUS_OK;
}

bharat_status_t bh_vm_handle_query_v1(const bh_vm_query_request_v1_t *req, bh_vm_query_response_v1_t *resp) {
    if (!req || !resp) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    local_memset(resp, 0, sizeof(bh_vm_query_response_v1_t));
    resp->abi_version = BH_VM_INTERFACE_VERSION_V1;
    resp->struct_size = sizeof(bh_vm_query_response_v1_t);

    if (!valid_v1_request(req->abi_version, req->struct_size, sizeof(*req))) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return resp->status;
    }

    bh_vm_space_v1_t *space = NULL;
    int h_res = bh_user_handle_lookup(&g_vm_space_handle_table, req->vm_space_handle, BHARAT_CAP_OBJ_VM_SPACE, (void **)&space, NULL);
    if (h_res != BH_HANDLE_TABLE_SUCCESS || !space) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    }

    bh_vm_region_v1_t *region = NULL;
    h_res = bh_user_handle_lookup(&g_vm_region_handle_table, req->region_handle, BHARAT_CAP_OBJ_VM_SPACE, (void **)&region, NULL);
    if (h_res != BH_HANDLE_TABLE_SUCCESS || !region) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return BHARAT_IPC_STATUS_ERR_NOT_FOUND;
    }

    if (region->parent_space != req->vm_space_handle) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    bh_vm_kernel_space_ref_t k_space = kernel_space(space);
    bh_vm_kernel_query_result_t result;
    local_memset(&result, 0, sizeof(result));
    int32_t status = g_authority_ops.query(g_authority_ops.ctx, k_space,
                                           region->vaddr, &result);
    if (status != BHARAT_IPC_STATUS_OK) {
        resp->status = status;
        return status;
    }

    resp->status = BHARAT_IPC_STATUS_OK;
    resp->state = result.state;
    resp->vaddr = result.vaddr;
    resp->size = result.size;
    resp->protection = result.protection;
    resp->memory_type = result.memory_type;

    return BHARAT_IPC_STATUS_OK;
}

// -----------------------------------------------------------------------------
// IPC Dispatch Loop for versioned UAPI
// -----------------------------------------------------------------------------

typedef union {
    uint64_t alignment;
    bh_vm_create_space_request_v1_t create;
    bh_vm_attach_space_request_v1_t attach;
    bh_vm_destroy_space_request_v1_t destroy;
    bh_vm_map_request_v1_t map;
    bh_vm_unmap_request_v1_t unmap;
    bh_vm_protect_request_v1_t protect;
    bh_vm_query_request_v1_t query;
    uint8_t bytes[BHARAT_IPC_ENDPOINT_PAYLOAD_MAX];
} vm_request_t;

typedef union {
    bh_vm_create_space_response_v1_t create;
    bh_vm_destroy_space_response_v1_t destroy;
    bh_vm_map_response_v1_t map;
    bh_vm_unmap_response_v1_t unmap;
    bh_vm_protect_response_v1_t protect;
    bh_vm_query_response_v1_t query;
} vm_response_t;

/* Every request but CREATE and ATTACH starts like this */
typedef struct {
    uint32_t abi_version;
    uint32_t struct_size;
    bh_vm_space_handle_t vm_space_handle;
} vm_request_prefix_t;

_Static_assert(offsetof(bh_vm_destroy_space_request_v1_t, vm_space_handle) ==
                   offsetof(vm_request_prefix_t, vm_space_handle), "destroy prefix");
_Static_assert(offsetof(bh_vm_map_request_v1_t, vm_space_handle) ==
                   offsetof(vm_request_prefix_t, vm_space_handle), "map prefix");
_Static_assert(offsetof(bh_vm_unmap_request_v1_t, vm_space_handle) ==
                   offsetof(vm_request_prefix_t, vm_space_handle), "unmap prefix");
_Static_assert(offsetof(bh_vm_protect_request_v1_t, vm_space_handle) ==
                   offsetof(vm_request_prefix_t, vm_space_handle), "protect prefix");
_Static_assert(offsetof(bh_vm_query_request_v1_t, vm_space_handle) ==
                   offsetof(vm_request_prefix_t, vm_space_handle), "query prefix");

static bool client_alive(const bh_vm_space_v1_t *space) {
    return g_authority_ops.client_alive(g_authority_ops.ctx, space->process_cap,
                                        space->owner_process);
}

static void end_space(const bh_vm_space_v1_t *space) {
    const bh_vm_destroy_space_request_v1_t req = {
        .abi_version = BH_VM_INTERFACE_VERSION_V1, .struct_size = sizeof(req),
        .vm_space_handle = space->public_handle};
    bh_vm_destroy_space_response_v1_t resp;
    /* The record stays if this fails, and the next sweep tries again */
    (void)bh_vm_handle_destroy_space_v1(&req, &resp);
}

void bh_vm_manager_sweep(void) {
    release_again();
    for (int i = 0; i < MAX_SPACES; i++) {
        if (g_vm_spaces[i].in_use && !client_alive(&g_vm_spaces[i])) end_space(&g_vm_spaces[i]);
    }
}

static bool has_room_for(uint64_t client, uint32_t new_caps, bool new_space) {
    uint32_t total = bh_vm_get_unreleased_caps_count();
    uint32_t of_client = 0U;
    uint32_t spaces_of_client = 0U;
    for (int i = 0; i < MAX_SPACES; i++) {
        if (!g_vm_spaces[i].in_use) continue;
        uint32_t held = g_vm_spaces[i].attached ? 1U : 2U;
        for (int j = 0; j < MAX_REGIONS; j++) {
            if (g_vm_regions[j].in_use &&
                g_vm_regions[j].parent_space == g_vm_spaces[i].public_handle) held++;
        }
        total += held;
        if (g_vm_spaces[i].owner_process == client) {
            of_client += held;
            ++spaces_of_client;
        }
    }
    if (new_space && spaces_of_client >= BH_VM_MAX_SPACES_PER_CLIENT) return false;
    return total + new_caps <= BH_VM_MAX_HELD_CAPS &&
           of_client + new_caps <= BH_VM_MAX_HELD_CAPS_PER_CLIENT;
}

/* A space of somebody else looks the same as one that does not exist. */
static bool owns_space(uint64_t client, bh_vm_space_handle_t handle) {
    bh_vm_space_v1_t *space = NULL;
    if (bh_user_handle_lookup(&g_vm_space_handle_table, handle, BHARAT_CAP_OBJ_VM_SPACE,
                              (void **)&space, NULL) != BH_HANDLE_TABLE_SUCCESS ||
        space->owner_process != client) return false;
    if (client_alive(space)) return true;
    end_space(space);
    return false;
}

static size_t request_size(uint32_t opcode) {
    switch (opcode) {
    case BH_VM_OP_CREATE_SPACE_V1: return sizeof(bh_vm_create_space_request_v1_t);
    case BH_VM_OP_ATTACH_SPACE_V1: return sizeof(bh_vm_attach_space_request_v1_t);
    case BH_VM_OP_DESTROY_SPACE_V1: return sizeof(bh_vm_destroy_space_request_v1_t);
    case BH_VM_OP_MAP_V1: return sizeof(bh_vm_map_request_v1_t);
    case BH_VM_OP_UNMAP_V1: return sizeof(bh_vm_unmap_request_v1_t);
    case BH_VM_OP_PROTECT_V1: return sizeof(bh_vm_protect_request_v1_t);
    case BH_VM_OP_QUERY_V1: return sizeof(bh_vm_query_request_v1_t);
    default: return 0U;
    }
}

static bharat_status_t check_request(const bharat_ipc_msg_header_t *header,
                                     const bh_ipc_receive_envelope_v1_t *env) {
    const uint64_t identity = BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT;
    if (header->header_version != BHARAT_IPC_HEADER_VERSION_V1)
        return BHARAT_IPC_STATUS_ERR_VERSION;
    if (header->service_id != VM_MANAGER_SERVICE_ID ||
        header->flags & ~BHARAT_IPC_FLAG_NONBLOCK)
        return BHARAT_IPC_STATUS_ERR_INVALID;
    /* Interface 0 names address spaces by number, so nobody can prove a right to one. */
    if (header->interface_version == 0U) return BHARAT_IPC_STATUS_ERR_PERM;
    if (header->interface_version != BH_VM_INTERFACE_VERSION_V1)
        return BHARAT_IPC_STATUS_ERR_VERSION;
    size_t expected = request_size(header->opcode);
    if (expected == 0U) return BHARAT_IPC_STATUS_ERR_OPCODE;
    if (header->payload_size != expected) return BHARAT_IPC_STATUS_ERR_LENGTH;
    if ((env->valid_fields & identity) != identity || env->sender_process_object_id == 0U)
        return BHARAT_IPC_STATUS_ERR_PERM;
    return BHARAT_IPC_STATUS_OK;
}

/* Makes a record for a new space of the client, or for the one that it runs in. */
static bharat_status_t open_for_client(uint32_t opcode, const vm_request_t *req,
                                       vm_response_t *resp,
                                       const bh_ipc_receive_envelope_v1_t *env,
                                       bool *keep_cap) {
    const bool attach = opcode == BH_VM_OP_ATTACH_SPACE_V1;
    if (env->authority_cap == 0U ||
        env->authority_object_type != BH_IPC_AUTHORITY_TYPE_PROCESS ||
        !g_authority_ops.client_alive(g_authority_ops.ctx, env->authority_cap,
                                      env->sender_process_object_id))
        return BHARAT_IPC_STATUS_ERR_PERM;
    bh_vm_manager_sweep();
    if (!has_room_for(env->sender_process_object_id, attach ? 1U : 2U, true))
        return BHARAT_STATUS_ERR_NO_MEMORY;

    bharat_status_t status =
        attach ? bh_vm_handle_attach_space_v1(&req->attach, &resp->create, env->authority_cap)
               : bh_vm_handle_create_space_v1(&req->create, &resp->create);
    if (status != BHARAT_IPC_STATUS_OK) return status;
    bh_vm_space_v1_t *space = NULL;
    (void)bh_user_handle_lookup(&g_vm_space_handle_table, resp->create.vm_space_handle,
                                BHARAT_CAP_OBJ_VM_SPACE, (void **)&space, NULL);
    space->owner_process = env->sender_process_object_id;
    space->process_cap = env->authority_cap;
    *keep_cap = true;
    return BHARAT_IPC_STATUS_OK;
}

static bharat_status_t serve_request(const bharat_ipc_msg_header_t *header,
                                     const vm_request_t *req, vm_response_t *resp,
                                     const bh_ipc_receive_envelope_v1_t *env,
                                     bool *keep_cap) {
    if (header->opcode == BH_VM_OP_CREATE_SPACE_V1 || header->opcode == BH_VM_OP_ATTACH_SPACE_V1)
        return open_for_client(header->opcode, req, resp, env, keep_cap);

    const uint64_t client = env->sender_process_object_id;
    if (!owns_space(client, ((const vm_request_prefix_t *)req)->vm_space_handle))
        return BHARAT_IPC_STATUS_ERR_NOT_FOUND;

    bharat_status_t status;
    switch (header->opcode) {
    case BH_VM_OP_DESTROY_SPACE_V1:
        return bh_vm_handle_destroy_space_v1(&req->destroy, &resp->destroy);
    case BH_VM_OP_MAP_V1:
        if (env->authority_cap == 0U ||
            env->authority_object_type != BH_IPC_AUTHORITY_TYPE_MEMORY)
            return BHARAT_IPC_STATUS_ERR_PERM;
        if (!has_room_for(client, 1U, false)) return BHARAT_STATUS_ERR_NO_MEMORY;
        status = bh_vm_handle_map_with_cap_v1(&req->map, &resp->map, env->authority_cap);
        *keep_cap = status == BHARAT_IPC_STATUS_OK;
        return status;
    case BH_VM_OP_UNMAP_V1:
        return bh_vm_handle_unmap_v1(&req->unmap, &resp->unmap);
    case BH_VM_OP_PROTECT_V1:
        return bh_vm_handle_protect_v1(&req->protect, &resp->protect);
    default:
        return bh_vm_handle_query_v1(&req->query, &resp->query);
    }
}

static uint32_t response_size(uint32_t opcode) {
    switch (opcode) {
    case BH_VM_OP_CREATE_SPACE_V1:
    case BH_VM_OP_ATTACH_SPACE_V1: return sizeof(bh_vm_create_space_response_v1_t);
    case BH_VM_OP_DESTROY_SPACE_V1: return sizeof(bh_vm_destroy_space_response_v1_t);
    case BH_VM_OP_MAP_V1: return sizeof(bh_vm_map_response_v1_t);
    case BH_VM_OP_UNMAP_V1: return sizeof(bh_vm_unmap_response_v1_t);
    case BH_VM_OP_PROTECT_V1: return sizeof(bh_vm_protect_response_v1_t);
    default: return sizeof(bh_vm_query_response_v1_t);
    }
}

bharat_status_t bh_vm_manager_poll_once(bharat_ipc_endpoint_t endpoint) {
    bharat_ipc_msg_header_t header = {0};
    bh_ipc_receive_envelope_v1_t env = {0};
    vm_request_t req = {0};
    /* With nobody to look after there is no reason to wake up */
    const bool idle = bh_vm_get_active_spaces_count() == 0 && bh_vm_get_unreleased_caps_count() == 0U;
    const uint64_t timeout = idle ? UINT64_MAX : VM_SWEEP_INTERVAL_TICKS;
    bharat_status_t status = bharat_ipc_recv_envelope_ex(endpoint, &header, req.bytes,
                                                         sizeof(req.bytes), timeout, &env);
    if (status != BHARAT_IPC_STATUS_OK) {
        bh_vm_manager_sweep();
        return status;
    }

    /* Steady requests must not keep the resources of dead clients alive. */
    static uint32_t since_sweep;
    if (++since_sweep >= VM_SWEEP_INTERVAL_REQUESTS) {
        since_sweep = 0U;
        bh_vm_manager_sweep();
    }

    vm_response_t resp = {0};
    bool keep_cap = false;
    status = check_request(&header, &env);
    if (status == BHARAT_IPC_STATUS_OK)
        status = serve_request(&header, &req, &resp, &env, &keep_cap);
    if (!keep_cap) release_cap(env.authority_cap);

    if (env.reply_send_cap != 0U) {
        const bharat_ipc_msg_header_t reply = {
            .header_version = BHARAT_IPC_HEADER_VERSION_V1,
            .service_id = VM_MANAGER_SERVICE_ID,
            .interface_version = header.interface_version,
            .opcode = header.opcode,
            .message_id = header.message_id,
            .status = status,
            .payload_size = status == BHARAT_IPC_STATUS_OK ? response_size(header.opcode) : 0U};
        /* Never wait for a client: the reply endpoint has room, or it loses the reply */
        (void)bharat_ipc_send_ex(env.reply_send_cap, &reply, &resp, 0U);
        release_cap(env.reply_send_cap);
    }
    return status;
}
