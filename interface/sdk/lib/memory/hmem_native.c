#include <bharat/hmem.h>
#include <bharat/uapi/syscall/bh_syscall_numbers.h>

#include "native_support.h"

static bh_status_t hmem_error(int64_t result) {
    if (result >= 0) return BH_OK;
    switch (result) {
    case -1: return BH_ERR_INVALID_ARGUMENT;
    case -2:
    case -3: return BH_ERR_UNSUPPORTED;
    case -4: return BH_ERR_ACCESS_DENIED;
    case -6:
    case -32: return BH_ERR_NO_MEMORY;
    case -7: return BH_ERR_BUSY;
    case -9: return BH_ERR_BAD_STATE;
    case -10: return BH_ERR_TIMEOUT;
    case -11: return BH_ERR_OVERFLOW;
    case -33: return BH_ERR_NOT_FOUND;
    default: return BH_ERR_IO;
    }
}

static int64_t hmem_syscall(long number, unsigned long argument) {
    return bh_native_syscall(number, (long)argument, 0, 0, 0, 0, 0);
}

bh_status_t bh_hmem_create(const bharat_hmem_desc_v1_t *desc,
                           bharat_hmem_handle_t *out_handle) {
    if (!desc || !out_handle) return BH_ERR_INVALID_ARGUMENT;
    if (desc->version != BH_HMEM_DESC_VERSION_1) return BH_ERR_UNSUPPORTED;

    bh_hmem_create_args_t args = {
        .struct_size = sizeof(bh_hmem_create_args_t),
        .desc = *desc,
        .rights = BH_HMEM_RIGHT_ALL,
        .out_handle = 0U,
        .resource_cap = 0U,
    };
    int64_t result = hmem_syscall(BH_SYS_HMEM_CREATE, (uintptr_t)&args);
    if (result < 0) return hmem_error(result);
    *out_handle = args.out_handle;
    return BH_OK;
}

bh_status_t bh_hmem_destroy(bharat_hmem_handle_t handle) {
    return hmem_error(hmem_syscall(BH_SYS_HMEM_DESTROY, (uintptr_t)handle));
}

bh_status_t bh_hmem_get_info(bharat_hmem_handle_t handle,
                             bharat_hmem_info_v1_t *out_info) {
    if (!out_info) return BH_ERR_INVALID_ARGUMENT;
    bh_hmem_query_args_t args = {
        .struct_size = sizeof(bh_hmem_query_args_t),
        .hmem_cap = handle,
    };
    int64_t result = hmem_syscall(BH_SYS_HMEM_QUERY, (uintptr_t)&args);
    if (result < 0) return hmem_error(result);
    *out_info = args.out_info;
    return BH_OK;
}

bh_status_t bh_hmem_map_cpu(bharat_hmem_handle_t handle, uint32_t access_flags,
                            void **out_addr) {
    if (!out_addr) return BH_ERR_INVALID_ARGUMENT;
    bh_hmem_map_cpu_args_t args = {
        .struct_size = sizeof(bh_hmem_map_cpu_args_t),
        .hmem_cap = handle,
        .access = access_flags,
        .reserved = 0U,
        .out_addr = 0U,
    };
    int64_t result = hmem_syscall(BH_SYS_HMEM_MAP_CPU, (uintptr_t)&args);
    if (result < 0) return hmem_error(result);
    *out_addr = (void *)(uintptr_t)args.out_addr;
    return BH_OK;
}

bh_status_t bh_hmem_unmap_cpu(bharat_hmem_handle_t handle) {
    bh_hmem_unmap_cpu_args_t args = {
        .struct_size = sizeof(bh_hmem_unmap_cpu_args_t),
        .hmem_cap = handle,
    };
    return hmem_error(hmem_syscall(BH_SYS_HMEM_UNMAP_CPU, (uintptr_t)&args));
}

bh_status_t bh_hmem_sync_for_cpu(bharat_hmem_handle_t handle, uint64_t offset,
                                 uint64_t size) {
    bh_hmem_sync_args_t args = {
        .struct_size = sizeof(bh_hmem_sync_args_t),
        .hmem_cap = handle,
        .offset = offset,
        .length = size,
    };
    return hmem_error(hmem_syscall(BH_SYS_HMEM_SYNC_FOR_CPU, (uintptr_t)&args));
}

bh_status_t bh_hmem_sync_for_device(bharat_hmem_handle_t handle, uint64_t offset,
                                    uint64_t size) {
    bh_hmem_sync_args_t args = {
        .struct_size = sizeof(bh_hmem_sync_args_t),
        .hmem_cap = handle,
        .offset = offset,
        .length = size,
    };
    return hmem_error(hmem_syscall(BH_SYS_HMEM_SYNC_FOR_DEVICE, (uintptr_t)&args));
}
