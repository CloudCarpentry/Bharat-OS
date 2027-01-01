#include "cap_policy.h"
#include <bharat/uapi/capability/rights.h>
#include <bharat/uapi/ipc/envelope.h>

/* The public and kernel headers name the same bits: a mismatch grants or
 * demands a different right than the caller asked for. */
#define ASSERT_UAPI_RIGHT(name) \
    _Static_assert(BH_CAP_RIGHT_##name == CAP_RIGHT_##name, \
                   "BH_CAP_RIGHT_" #name " differs from the kernel bit")

ASSERT_UAPI_RIGHT(READ);
ASSERT_UAPI_RIGHT(WRITE);
ASSERT_UAPI_RIGHT(EXECUTE);
ASSERT_UAPI_RIGHT(DELEGATE);
ASSERT_UAPI_RIGHT(QUERY);
ASSERT_UAPI_RIGHT(ENDPOINT_SEND);
ASSERT_UAPI_RIGHT(ENDPOINT_RECEIVE);
ASSERT_UAPI_RIGHT(MEMORY_MAP);
ASSERT_UAPI_RIGHT(MEMORY_UNMAP);
ASSERT_UAPI_RIGHT(SCHEDULE);
ASSERT_UAPI_RIGHT(CRYPT_USE);
ASSERT_UAPI_RIGHT(FAULT_DOMAIN_MANAGE);
ASSERT_UAPI_RIGHT(PROCESS_MANAGE);
ASSERT_UAPI_RIGHT(RESOURCE_ALLOC);
ASSERT_UAPI_RIGHT(HMEM_CREATE);
ASSERT_UAPI_RIGHT(HMEM_MAP_CPU);
ASSERT_UAPI_RIGHT(HMEM_MAP_DEVICE);
ASSERT_UAPI_RIGHT(HMEM_PIN);
ASSERT_UAPI_RIGHT(HMEM_SHARE);
ASSERT_UAPI_RIGHT(HMEM_MIGRATE);
ASSERT_UAPI_RIGHT(HMEM_QUERY);
ASSERT_UAPI_RIGHT(HMEM_DESTROY);

#undef ASSERT_UAPI_RIGHT

_Static_assert(BH_IPC_AUTHORITY_TYPE_ENDPOINT == CAP_TYPE_ENDPOINT, "public endpoint type");
_Static_assert(BH_IPC_AUTHORITY_TYPE_MEMORY == CAP_TYPE_MEMORY, "public memory type");
_Static_assert(BH_IPC_AUTHORITY_TYPE_PROCESS == CAP_TYPE_PROCESS, "public process type");

static const cap_rights_mask_t k_cap_valid_rights_endpoint = (CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_ENDPOINT_RECEIVE | CAP_RIGHT_DELEGATE);
static const cap_rights_mask_t k_cap_valid_rights_memory = (CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_UNMAP | CAP_RIGHT_MEMORY_SHARE | CAP_RIGHT_DELEGATE);
static const cap_rights_mask_t k_cap_valid_rights_crypto_device = (CAP_RIGHT_CRYPT_ADMIN | CAP_RIGHT_DELEGATE);
static const cap_rights_mask_t k_cap_valid_rights_crypto_key = (CAP_RIGHT_CRYPT_USE | CAP_RIGHT_CRYPT_DERIVE | CAP_RIGHT_CRYPT_SIGN | CAP_RIGHT_CRYPT_DECRYPT | CAP_RIGHT_CRYPT_EXPORT_WRAPPED | CAP_RIGHT_DELEGATE);
static const cap_rights_mask_t k_cap_valid_rights_crypto_simple = (CAP_RIGHT_CRYPT_USE | CAP_RIGHT_DELEGATE);
static const cap_rights_mask_t k_cap_valid_rights_netdev = (CAP_RIGHT_DELEGATE);
static const cap_rights_mask_t k_cap_valid_rights_accel_device = (CAP_RIGHT_DELEGATE);
static const cap_rights_mask_t k_cap_valid_rights_accel_queue = (CAP_RIGHT_ENQUEUE | CAP_RIGHT_CANCEL | CAP_RIGHT_QUERY | CAP_RIGHT_ACCEL_SUBMIT | CAP_RIGHT_DELEGATE);
static const cap_rights_mask_t k_cap_valid_rights_accel_buffer = (CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_BIND | CAP_RIGHT_MEMORY_SHARE | CAP_RIGHT_SYNC_CPU | CAP_RIGHT_SYNC_DEV | CAP_RIGHT_DELEGATE);
static const cap_rights_mask_t k_cap_valid_rights_accel_telemetry = (CAP_RIGHT_READ_STATS | CAP_RIGHT_READ_FAULTS | CAP_RIGHT_DELEGATE);
static const cap_rights_mask_t k_cap_valid_rights_accel_admin = (CAP_RIGHT_RESET | CAP_RIGHT_PARTITION | CAP_RIGHT_FW_LOAD | CAP_RIGHT_DELEGATE);
static const cap_rights_mask_t k_cap_valid_rights_dma_grant = (CAP_RIGHT_DMA_MAP | CAP_RIGHT_DEVICE_DMA | CAP_RIGHT_MEMORY_UNMAP | CAP_RIGHT_DELEGATE);
static const cap_rights_mask_t k_cap_valid_rights_dma_domain = (CAP_RIGHT_DELEGATE);
static const cap_rights_mask_t k_cap_valid_rights_process = 
    (CAP_RIGHT_PROCESS_MANAGE | CAP_RIGHT_DELEGATE | CAP_RIGHT_RESOURCE_ALLOC |
     CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_UNMAP | CAP_RIGHT_QUERY); /* its address space */
static const cap_rights_mask_t k_cap_valid_rights_thread = (CAP_RIGHT_SCHEDULE | CAP_RIGHT_DELEGATE);
static const cap_rights_mask_t k_cap_valid_rights_hmem =
    (CAP_RIGHT_HMEM_CREATE | CAP_RIGHT_HMEM_MAP_CPU |
     CAP_RIGHT_HMEM_MAP_DEVICE | CAP_RIGHT_HMEM_PIN |
     CAP_RIGHT_HMEM_SHARE | CAP_RIGHT_HMEM_MIGRATE |
     CAP_RIGHT_HMEM_QUERY | CAP_RIGHT_HMEM_DESTROY | CAP_RIGHT_DELEGATE);

static const cap_rights_mask_t k_cap_valid_rights_bootstrap = CAP_RIGHT_BOOTSTRAP_LAUNCH | CAP_RIGHT_BOOTSTRAP_BIND | CAP_RIGHT_BOOTSTRAP_WATCHDOG | CAP_RIGHT_DELEGATE;

// Internal helper: Returns valid mask for capability type, or 0 if type not transferrable
static cap_rights_mask_t cap_valid_rights_for_type(cap_type_t type) {
    switch (type) {
    case CAP_TYPE_ENDPOINT:
    case CAP_TYPE_CRYPTO_ENDPOINT:
    case CAP_TYPE_NET_QUEUE:
        return k_cap_valid_rights_endpoint;
    case CAP_TYPE_MEMORY:
    case CAP_TYPE_NET_BUFFER:
        return k_cap_valid_rights_memory | CAP_RIGHT_VMM_MANAGE;
    case CAP_TYPE_CRYPTO_DEVICE:
        return k_cap_valid_rights_crypto_device;
    case CAP_TYPE_CRYPTO_KEY:
        return k_cap_valid_rights_crypto_key;
    case CAP_TYPE_RNG:
    case CAP_TYPE_SEALER:
        return k_cap_valid_rights_crypto_simple;
    case CAP_TYPE_NETDEV:
        return k_cap_valid_rights_netdev;
    case CAP_TYPE_ACCEL_DEVICE:
        return k_cap_valid_rights_accel_device;
    case CAP_TYPE_ACCEL_QUEUE:
        return k_cap_valid_rights_accel_queue;
    case CAP_TYPE_ACCEL_BUFFER:
        return k_cap_valid_rights_accel_buffer;
    case CAP_TYPE_ACCEL_TELEMETRY:
        return k_cap_valid_rights_accel_telemetry;
    case CAP_TYPE_ACCEL_ADMIN:
        return k_cap_valid_rights_accel_admin;
    case CAP_TYPE_DMA_GRANT:
        return k_cap_valid_rights_dma_grant;
    case CAP_TYPE_DMA_DOMAIN:
        return k_cap_valid_rights_dma_domain;
    case CAP_TYPE_SCHED:
        return k_cap_valid_rights_thread;
    case CAP_TYPE_THREAD:
        return k_cap_valid_rights_thread;
    case CAP_TYPE_BOOTSTRAP:
        return k_cap_valid_rights_bootstrap;
    case CAP_TYPE_PROCESS:
        return k_cap_valid_rights_process;
    case CAP_TYPE_EXECUTABLE:
        return CAP_RIGHT_EXECUTE | CAP_RIGHT_DELEGATE;
    case CAP_TYPE_HMEM:
        return k_cap_valid_rights_hmem;
    case CAP_TYPE_VM_SPACE:
        return CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_UNMAP |
               CAP_RIGHT_VMM_MANAGE | CAP_RIGHT_QUERY;
    case CAP_TYPE_NONE:
    case CAP_TYPE_IMPORTED_PROXY:
    default:
        // Core kernel scheduling or process capabilities cannot be transferred
        // directly as raw capabilities.
        return 0;
    }
}

// Returns 1 if the rights requested to be transferred are structurally legal for the given capability type.
int cap_transfer_rights_valid(cap_type_t type, cap_rights_mask_t requested) {
    cap_rights_mask_t allowed = cap_valid_rights_for_type(type);
    if (allowed == 0) {
        return 0; // Type not transferable or unknown
    }
    // Fail closed: requested rights must be a subset of the inherently allowed rights for the type
    return (requested & ~allowed) == 0;
}

// Returns 1 if the capability type and requested rights are legal and a subset of source rights, 0 otherwise.
int cap_can_transfer(cap_type_t type, cap_rights_mask_t src_rights, cap_rights_mask_t requested) {
    if (!cap_transfer_rights_valid(type, requested)) {
        return 0;
    }
    // Requested rights must be a subset of the source capability's rights
    if ((requested & ~src_rights) != 0) {
        return 0;
    }
    return 1;
}
