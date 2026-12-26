#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fs_service.h"
#include <fs/vfs.h>

/* Test-only backing stubs for verifying main.c's capability-checked IPC dispatcher. */
static int g_open_calls = 0;
static int g_read_calls = 0;
static int g_write_calls = 0;
static int g_close_calls = 0;
static int64_t g_last_lseek = -1;
static uint8_t g_store[FS_IPC_MAX_DATA];
static uint32_t g_store_len = 0;

int fsd_open_file(const char *path, int flags, capability_t *caller_cap, int *out_fd) {
    assert(caller_cap && caller_cap->capability_id != 0);
    (void)path; (void)flags;
    g_open_calls++;
    *out_fd = 3;
    return 0;
}
int fsd_read_file(int fd, void *buffer, size_t size, capability_t *caller_cap) {
    assert(fd == 3 && caller_cap && (caller_cap->rights_mask & FS_RIGHT_READ) != 0);
    g_read_calls++;
    size_t n = (size < g_store_len) ? size : g_store_len;
    memcpy(buffer, g_store, n);
    return (int)n;
}
int fsd_write_file(int fd, const void *buffer, size_t size, capability_t *caller_cap) {
    assert(fd == 3 && caller_cap && (caller_cap->rights_mask & FS_RIGHT_WRITE) != 0);
    g_write_calls++;
    size_t n = (size < sizeof(g_store)) ? size : sizeof(g_store);
    memcpy(g_store, buffer, n);
    g_store_len = (uint32_t)n;
    return (int)n;
}
int fsd_close_file(int fd, capability_t *caller_cap) {
    assert(fd == 3 && caller_cap && caller_cap->capability_id != 0);
    g_close_calls++;
    return 0;
}
int64_t fsd_lseek_file(int fd, int64_t offset, int whence, capability_t *caller_cap) {
    assert(fd == 3 && caller_cap && caller_cap->capability_id != 0);
    (void)whence;
    g_last_lseek = offset;
    return offset;
}

int main(void) {
    /* 1. Dispatcher rejects missing/zero capability & zero rights */
    fs_ipc_req_t req;
    fs_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = FS_IPC_OP_OPEN;
    memcpy(req.path, "/data", 6);

    fs_ipc_caller_t none = {0};
    assert(fs_service_handle_req(NULL, &req, &resp) == FS_IPC_ERR_DENIED);
    assert(fs_service_handle_req(&none, &req, &resp) == FS_IPC_ERR_DENIED);
    assert(g_open_calls == 0);

    /* 2. Unterminated path rejected */
    fs_ipc_caller_t rw = { .capability_id = 42u, .target_object_id = 7u, .rights_mask = FS_RIGHT_READ | FS_RIGHT_WRITE };
    fs_ipc_caller_t ro = { .capability_id = 43u, .target_object_id = 7u, .rights_mask = FS_RIGHT_READ };
    memset(req.path, 'a', FS_IPC_MAX_PATH);
    assert(fs_service_handle_req(&rw, &req, &resp) == FS_IPC_ERR_INVALID);
    assert(g_open_calls == 0);

    /* 3. Valid open, write denied for read-only cap, write/read/lseek/close succeed for rw cap */
    memset(req.path, 0, sizeof(req.path));
    memcpy(req.path, "/data", 6);
    assert(fs_service_handle_req(&rw, &req, &resp) == FS_IPC_OK);
    assert(resp.fd == 3 && g_open_calls == 1);

    memset(&req, 0, sizeof(req));
    req.opcode = FS_IPC_OP_WRITE;
    req.fd = 3;
    req.data_len = 5u;
    memcpy(req.data, "HELLO", 5);
    assert(fs_service_handle_req(&ro, &req, &resp) == FS_IPC_ERR_DENIED);
    assert(g_write_calls == 0);

    req.data_len = FS_IPC_MAX_DATA + 1u;
    assert(fs_service_handle_req(&rw, &req, &resp) == FS_IPC_ERR_INVALID);

    req.data_len = 5u;
    assert(fs_service_handle_req(&rw, &req, &resp) == FS_IPC_OK);
    assert(resp.data_len == 5u && g_write_calls == 1);

    memset(&req, 0, sizeof(req));
    req.opcode = FS_IPC_OP_LSEEK;
    req.fd = 3;
    req.offset = 12;
    assert(fs_service_handle_req(&ro, &req, &resp) == FS_IPC_OK);
    assert(resp.offset == 12 && g_last_lseek == 12);

    memset(&req, 0, sizeof(req));
    req.opcode = FS_IPC_OP_READ;
    req.fd = 3;
    req.data_len = 5u;
    assert(fs_service_handle_req(&ro, &req, &resp) == FS_IPC_OK);
    assert(resp.data_len == 5u && memcmp(resp.data, "HELLO", 5) == 0);

    memset(&req, 0, sizeof(req));
    req.opcode = FS_IPC_OP_CLOSE;
    req.fd = 3;
    assert(fs_service_handle_req(&rw, &req, &resp) == FS_IPC_OK);
    assert(g_close_calls == 1);

    req.opcode = 999u;
    assert(fs_service_handle_req(&rw, &req, &resp) == FS_IPC_ERR_INVALID);

    printf("ALL test_filesystem_service tests PASSED\n");
    return 0;
}
