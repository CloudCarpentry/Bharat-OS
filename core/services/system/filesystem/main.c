#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>

#include "fs_service.h"
#include "ramfs/ramfs.h"
#include <fs/vfs.h>

#ifndef BHARAT_FS_NO_MAIN
#include "bharat/stacks/storage/block.h"
#include "bharat/stacks/storage/cache/cache.h"
#include "bharat/stacks/storage/profile.h"
#include "fs_arch_profile.h"
#include <bharat/io_config.h>
#include <bharat/service/service_runtime.h>
#include <bharat/ipc/ipc.h>
#endif

extern void block_stacks_init(void);
extern int fsd_open_file(const char *path, int flags, capability_t *caller_cap, int *out_fd);
extern int fsd_read_file(int fd, void *buffer, size_t size, capability_t *caller_cap);
extern int fsd_write_file(int fd, const void *buffer, size_t size, capability_t *caller_cap);
extern int fsd_close_file(int fd, capability_t *caller_cap);
extern int64_t fsd_lseek_file(int fd, int64_t offset, int whence, capability_t *caller_cap);

#ifndef BHARAT_FS_NO_MAIN
// Userspace compatibility wrappers for transitional code
void* kmalloc(size_t size) {
    return malloc(size);
}

void kfree(void* ptr) {
    free(ptr);
}

static io_device_id_t g_system_device_id = 0;

static storage_app_profile_t fs_select_profile(void) {
#if defined(BHARAT_PROFILE_AUTOMOTIVE_ECU) || defined(BHARAT_PROFILE_DRONE) || defined(BHARAT_PROFILE_RTOS)
    return STORAGE_APP_PROFILE_RT;
#elif defined(BHARAT_PROFILE_DATACENTER)
    return STORAGE_APP_PROFILE_DATACENTER;
#else
    return STORAGE_APP_PROFILE_EDGE;
#endif
}

static int fs_storage_stack_init(uint32_t device_id) {
    block_device_info_t info;
    storage_profile_config_t cfg;

    if (block_get_info(device_id, &info) != 0) {
        return -1;
    }

    if (storage_profile_resolve(fs_select_profile(),
                                (uint64_t)info.block_size * info.total_blocks,
                                fs_select_arch(),
                                &cfg) != 0) {
        return -1;
    }

    return cache_init_with_profile(&cfg);
}
#endif

static int path_is_terminated(const char *path, size_t max_len) {
    if (!path) return 0;
    for (size_t i = 0; i < max_len; i++) {
        if (path[i] == '\0') return (i > 0);
    }
    return 0;
}

int32_t fs_service_handle_req(const fs_ipc_caller_t *caller,
                              const fs_ipc_req_t *req,
                              fs_ipc_resp_t *resp) {
    if (!req || !resp) {
        return FS_IPC_ERR_INVALID;
    }
    memset(resp, 0, sizeof(*resp));
    resp->fd = -1;

    /* Deny by default: require a non-zero capability token from the envelope
     * and reject identities that cannot be represented by capability_t. */
    if (!caller || caller->capability_id == 0u || caller->rights_mask == 0u ||
        caller->capability_id > (uint64_t)UINT32_MAX) {
        resp->status = FS_IPC_ERR_DENIED;
        return resp->status;
    }

    capability_t cap = {0};
    cap.capability_id = (uint32_t)caller->capability_id;
    cap.target_object_id = caller->target_object_id;
    cap.rights_mask = caller->rights_mask;
    cap.owner_core_id = caller->owner_id;

    switch (req->opcode) {
        case FS_IPC_OP_OPEN: {
            if (!path_is_terminated(req->path, FS_IPC_MAX_PATH)) {
                resp->status = FS_IPC_ERR_INVALID;
                break;
            }
            int fd = -1;
            int rc = fsd_open_file(req->path, req->flags, &cap, &fd);
            resp->status = rc;
            resp->fd = (rc == 0) ? fd : -1;
            break;
        }
        case FS_IPC_OP_READ: {
            if ((caller->rights_mask & FS_RIGHT_READ) == 0u) {
                resp->status = FS_IPC_ERR_DENIED;
                break;
            }
            if (req->data_len > FS_IPC_MAX_DATA) {
                resp->status = FS_IPC_ERR_INVALID;
                break;
            }
            int n = fsd_read_file(req->fd, resp->data, req->data_len, &cap);
            resp->status = (n >= 0) ? FS_IPC_OK : n;
            resp->data_len = (n >= 0) ? (uint32_t)n : 0u;
            resp->fd = req->fd;
            break;
        }
        case FS_IPC_OP_WRITE: {
            if ((caller->rights_mask & FS_RIGHT_WRITE) == 0u) {
                resp->status = FS_IPC_ERR_DENIED;
                break;
            }
            if (req->data_len > FS_IPC_MAX_DATA) {
                resp->status = FS_IPC_ERR_INVALID;
                break;
            }
            int n = fsd_write_file(req->fd, req->data, req->data_len, &cap);
            resp->status = (n >= 0) ? FS_IPC_OK : n;
            resp->data_len = (n >= 0) ? (uint32_t)n : 0u;
            resp->fd = req->fd;
            break;
        }
        case FS_IPC_OP_CLOSE: {
            resp->status = fsd_close_file(req->fd, &cap);
            resp->fd = req->fd;
            break;
        }
        case FS_IPC_OP_LSEEK: {
            int64_t pos = fsd_lseek_file(req->fd, req->offset, req->whence, &cap);
            resp->status = (pos >= 0) ? FS_IPC_OK : (int32_t)pos;
            resp->offset = (pos >= 0) ? pos : 0;
            resp->fd = req->fd;
            break;
        }
        default:
            resp->status = FS_IPC_ERR_INVALID;
            break;
    }

    return resp->status;
}

#ifndef BHARAT_FS_NO_MAIN
bharat_status_t bh_service_handle_msg(bh_service_ctx_t *ctx, const bh_msg_t *msg) {
    if (!ctx || !msg) {
        return BHARAT_STATUS_ERR_INVALID_ARG;
    }
    if (msg->payload_size < sizeof(fs_ipc_req_t)) {
        return BHARAT_STATUS_ERR_LENGTH;
    }

    const fs_ipc_req_t *req = (const fs_ipc_req_t *)msg->payload;
    /* Fail closed until kernel message envelope supplies a verified capability. */
    fs_ipc_caller_t caller = {0};
    fs_ipc_resp_t resp;
    (void)fs_service_handle_req(&caller, req, &resp);

    if ((msg->header.flags & BHARAT_IPC_FLAG_REPLY) &&
        msg->header.reply_endpoint != BHARAT_CAP_INVALID_HANDLE) {
        bharat_ipc_msg_header_t reply_hdr = {
            .service_id = FS_SERVICE_ID_LOCAL,
            .opcode = msg->header.opcode,
            .payload_size = sizeof(resp),
            .flags = 0
        };
        (void)bharat_ipc_send((bharat_ipc_endpoint_t)msg->header.reply_endpoint, &reply_hdr, &resp);
    }

    return BHARAT_STATUS_OK;
}

int main(void) {
    // 1. Initialize storage stack and drivers
    block_stacks_init();

    // Initialize ramfs
    ramfs_init();

    // 2. Discover default system storage device
    if (block_device_find_by_role(IO_DEVICE_ROLE_SYSTEM, &g_system_device_id) != IO_STATUS_OK) {
        return -1; // Fail early rather than fallback to 42
    }

    // 3. Initialize cache and storage policy based on profile/device/arch.
    if (fs_storage_stack_init(g_system_device_id) != 0) {
        return -1;
    }

    // 4. Create endpoint and enter real service_runtime request loop (like devmgr/main.c).
    bharat_ipc_endpoint_t ep = service_runtime_create_endpoint(FS_SERVICE_ID_LOCAL, 0);
    if (ep == BHARAT_CAP_INVALID_HANDLE) {
        return -1;
    }

    bh_service_start_info_t info = {
        .service_id = FS_SERVICE_ID_LOCAL,
        .service_name = "filesystem",
        .endpoint = ep,
        .user_data = NULL
    };

    return bh_service_main(&info);
}
#endif
