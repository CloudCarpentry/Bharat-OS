/* SPDX-License-Identifier: MIT */
#include "nt_status.h"

/*
 * Stable Bharat-OS internal kstatus_t values (from status-code-contract.md).
 * Kept local here so core/personalities/abi/windows/ has zero header dependency
 * on core/kernel/.
 */
enum {
    BH_K_ERR_INVALID_ARG       = -1,
    BH_K_ERR_BAD_STATE         = -2,
    BH_K_ERR_NOT_FOUND         = -3,
    BH_K_ERR_ALREADY_EXISTS    = -4,
    BH_K_ERR_UNSUPPORTED       = -5,
    BH_K_ERR_BUSY              = -6,
    BH_K_ERR_TIMEOUT           = -7,
    BH_K_ERR_RETRY             = -8,
    BH_K_ERR_CANCELLED         = -9,
    BH_K_ERR_OVERFLOW          = -11,
    BH_K_ERR_AGAIN             = -13,
    BH_K_ERR_INTERRUPTED       = -14,
    BH_K_ERR_FAULT             = -15,
    BH_K_ERR_DENIED            = -16,
    BH_K_ERR_INVALID_SYSCALL   = -18,
    BH_K_ERR_NO_RESOURCES      = -19,
    BH_K_ERR_NO_MEMORY         = -256,
    BH_K_ERR_VM_UNMAPPED       = -257,
    BH_K_ERR_VM_ALREADY_MAPPED = -258,
    BH_K_ERR_VM_PROT           = -259,
    BH_K_ERR_PMM_EXHAUSTED     = -260,
    BH_K_ERR_ALIGNMENT         = -262,
    BH_K_ERR_NO_TASK           = -512,
    BH_K_ERR_BAD_THREAD        = -513,
    BH_K_ERR_QUOTA_EXCEEDED    = -518,
    BH_K_ERR_CAP_INVALID       = -768,
    BH_K_ERR_CAP_WRONG_TYPE    = -769,
    BH_K_ERR_CAP_REVOKED       = -770,
    BH_K_ERR_CAP_DENIED        = -771,
    BH_K_ERR_CAP_OWNERSHIP     = -772,
    BH_K_ERR_CAP_STALE         = -775,
    BH_K_ERR_IPC_CLOSED        = -1025,
    BH_K_ERR_IPC_PEER_DEAD     = -1027,
    BH_K_ERR_VFS_READ_ONLY     = -1281,
    BH_K_ERR_VFS_NOT_DIR       = -1282,
    BH_K_ERR_VFS_IS_DIR        = -1283,
    BH_K_ERR_VFS_OUT_OF_SPACE  = -1284,
    BH_K_ERR_DEV_NO_DEVICE     = -1536,
    BH_K_ERR_POLICY_DENIED     = -2304,
    BH_K_ERR_FEATURE_DISABLED  = -2306,
};

nt_status_t nt_status_from_bh_status(int32_t status) {
    if (status >= 0) {
        return NT_STATUS_SUCCESS;
    }

    switch (status) {
        case BH_K_ERR_INVALID_ARG:       return NT_STATUS_INVALID_PARAMETER;
        case BH_K_ERR_BAD_STATE:         return NT_STATUS_UNSUCCESSFUL;
        case BH_K_ERR_NOT_FOUND:         return NT_STATUS_OBJECT_NAME_NOT_FOUND;
        case BH_K_ERR_ALREADY_EXISTS:    return NT_STATUS_OBJECT_NAME_COLLISION;
        case BH_K_ERR_UNSUPPORTED:       return NT_STATUS_NOT_IMPLEMENTED;
        case BH_K_ERR_INVALID_SYSCALL:   return NT_STATUS_NOT_IMPLEMENTED;
        case BH_K_ERR_BUSY:              return NT_STATUS_DEVICE_BUSY;
        case BH_K_ERR_TIMEOUT:           return NT_STATUS_TIMEOUT;
        case BH_K_ERR_RETRY:             return NT_STATUS_RETRY;
        case BH_K_ERR_AGAIN:             return NT_STATUS_RETRY;
        case BH_K_ERR_CANCELLED:         return NT_STATUS_CANCELLED;
        case BH_K_ERR_INTERRUPTED:       return NT_STATUS_ALERTED;
        case BH_K_ERR_OVERFLOW:          return NT_STATUS_INTEGER_OVERFLOW;
        case BH_K_ERR_FAULT:             return NT_STATUS_ACCESS_VIOLATION;
        case BH_K_ERR_DENIED:            return NT_STATUS_ACCESS_DENIED;
        case BH_K_ERR_NO_RESOURCES:      return NT_STATUS_INSUFFICIENT_RESOURCES;
        case BH_K_ERR_NO_MEMORY:         return NT_STATUS_NO_MEMORY;
        case BH_K_ERR_PMM_EXHAUSTED:     return NT_STATUS_NO_MEMORY;
        case BH_K_ERR_VM_UNMAPPED:       return NT_STATUS_ACCESS_VIOLATION;
        case BH_K_ERR_VM_ALREADY_MAPPED: return NT_STATUS_CONFLICTING_ADDRESSES;
        case BH_K_ERR_VM_PROT:           return NT_STATUS_ACCESS_VIOLATION;
        case BH_K_ERR_ALIGNMENT:         return NT_STATUS_DATATYPE_MISALIGNMENT;
        case BH_K_ERR_NO_TASK:           return NT_STATUS_OBJECT_NAME_NOT_FOUND;
        case BH_K_ERR_BAD_THREAD:        return NT_STATUS_INVALID_HANDLE;
        case BH_K_ERR_QUOTA_EXCEEDED:    return NT_STATUS_QUOTA_EXCEEDED;
        case BH_K_ERR_CAP_INVALID:       return NT_STATUS_INVALID_HANDLE;
        case BH_K_ERR_CAP_WRONG_TYPE:    return NT_STATUS_OBJECT_TYPE_MISMATCH;
        case BH_K_ERR_CAP_REVOKED:       return NT_STATUS_INVALID_HANDLE;
        case BH_K_ERR_CAP_STALE:         return NT_STATUS_INVALID_HANDLE;
        case BH_K_ERR_CAP_DENIED:        return NT_STATUS_ACCESS_DENIED;
        case BH_K_ERR_CAP_OWNERSHIP:     return NT_STATUS_ACCESS_DENIED;
        case BH_K_ERR_IPC_CLOSED:        return NT_STATUS_PORT_DISCONNECTED;
        case BH_K_ERR_IPC_PEER_DEAD:     return NT_STATUS_PORT_DISCONNECTED;
        case BH_K_ERR_VFS_READ_ONLY:     return NT_STATUS_MEDIA_WRITE_PROTECTED;
        case BH_K_ERR_VFS_NOT_DIR:       return NT_STATUS_NOT_A_DIRECTORY;
        case BH_K_ERR_VFS_IS_DIR:        return NT_STATUS_FILE_IS_A_DIRECTORY;
        case BH_K_ERR_VFS_OUT_OF_SPACE:  return NT_STATUS_DISK_FULL;
        case BH_K_ERR_DEV_NO_DEVICE:     return NT_STATUS_NO_SUCH_DEVICE;
        case BH_K_ERR_POLICY_DENIED:     return NT_STATUS_ACCESS_DENIED;
        case BH_K_ERR_FEATURE_DISABLED:  return NT_STATUS_NOT_SUPPORTED;
        default:                         return NT_STATUS_INVALID_PARAMETER;
    }
}
