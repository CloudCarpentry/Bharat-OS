#ifndef BHARAT_FS_SERVICE_H
#define BHARAT_FS_SERVICE_H

#include <stdint.h>

/* Fixed-width wire contract for the filesystem service (zero raw pointers). */
#define FS_SERVICE_ID_LOCAL     20u /* Follow-up: assign canonical ID in service_ids.h */

#define FS_IPC_MAX_PATH         64u
#define FS_IPC_MAX_DATA         192u

#define FS_IPC_OP_OPEN          1u
#define FS_IPC_OP_READ          2u
#define FS_IPC_OP_WRITE         3u
#define FS_IPC_OP_CLOSE         4u
#define FS_IPC_OP_LSEEK         5u

#define FS_IPC_OK               0
#define FS_IPC_ERR_INVALID     (-1)
#define FS_IPC_ERR_DENIED      (-4)
#define FS_IPC_ERR_NOT_FOUND   (-2)

/* Capability rights required per operation */
#define FS_RIGHT_READ           1u
#define FS_RIGHT_WRITE          2u

typedef struct {
    uint32_t opcode;
    int32_t  fd;
    int32_t  flags;
    int32_t  whence;
    int64_t  offset;
    uint32_t data_len;
    uint32_t reserved;
    char     path[FS_IPC_MAX_PATH];
    uint8_t  data[FS_IPC_MAX_DATA];
} fs_ipc_req_t;

typedef struct {
    int32_t  status;
    int32_t  fd;
    int64_t  offset;
    uint32_t data_len;
    uint32_t reserved;
    uint8_t  data[FS_IPC_MAX_DATA];
} fs_ipc_resp_t;

_Static_assert(sizeof(fs_ipc_req_t) == 288u, "fs_ipc_req_t wire size changed");
_Static_assert(sizeof(fs_ipc_resp_t) == 216u, "fs_ipc_resp_t wire size changed");

/* Caller capability context supplied from the kernel-delivered message envelope. */
typedef struct {
    uint64_t capability_id;
    uint64_t target_object_id;
    uint32_t rights_mask;
    uint32_t owner_id;
} fs_ipc_caller_t;

int32_t fs_service_handle_req(const fs_ipc_caller_t *caller,
                              const fs_ipc_req_t *req,
                              fs_ipc_resp_t *resp);

#endif /* BHARAT_FS_SERVICE_H */
