#include "linux_personality.h"
#include "linux_copy.h"
#include "linux_errno.h"
#include "linux_exec.h"
#include "linux_family.h"
#include "linux_group.h"
#include "linux_syscall_numbers_x86_64.h"
#include "linux_syscall_numbers_generic.h"
#include "linux_syscall_numbers_arm32.h"
#include "linux_compat.h"
#include "linux_schedule.h"
#include "linux_futex.h"
#include "linux_thread.h"
#include "linux_pipe.h"
#include "linux_eventfd.h"
#include "linux_timerfd.h"
#include "linux_epoll.h"
#include "linux_wait.h"
#include "linux_procfs.h"
#include "linux_start.h"
#include "linux_time.h"

#include "lib/base/string.h"

#ifndef LINUX_X86_64_SYS_IOCTL
#define LINUX_X86_64_SYS_IOCTL 16
#endif



/* What fstat() writes, from <asm/stat.h>. x86_64 has its own order. */
#if defined(__x86_64__)
struct linux_stat {
    uint64_t st_dev;
    uint64_t st_ino;
    uint64_t st_nlink;
    uint32_t st_mode;
    uint32_t st_uid;
    uint32_t st_gid;
    uint32_t __pad0;
    uint64_t st_rdev;
    int64_t  st_size;
    int64_t  st_blksize;
    int64_t  st_blocks;
    int64_t  st_atime;
    uint64_t st_atime_nsec;
    int64_t  st_mtime;
    uint64_t st_mtime_nsec;
    int64_t  st_ctime;
    uint64_t st_ctime_nsec;
    int64_t  __unused[3];
};
_Static_assert(sizeof(struct linux_stat) == 144U, "Linux x86_64 struct stat");
#elif defined(__arm__)
struct linux_stat { /* struct stat64 */
    uint64_t st_dev;
    uint32_t __pad0;
    uint32_t __st_ino;
    uint32_t st_mode;
    uint32_t st_nlink;
    uint32_t st_uid;
    uint32_t st_gid;
    uint64_t st_rdev;
    uint32_t __pad3;
    int64_t  st_size;
    uint32_t st_blksize;
    uint64_t st_blocks;
    uint32_t st_atime;
    uint32_t st_atime_nsec;
    uint32_t st_mtime;
    uint32_t st_mtime_nsec;
    uint32_t st_ctime;
    uint32_t st_ctime_nsec;
    uint64_t st_ino;
};
_Static_assert(sizeof(struct linux_stat) == 104U, "Linux ARM32 struct stat64");
#else
struct linux_stat {
    uint64_t st_dev;
    uint64_t st_ino;
    uint32_t st_mode;
    uint32_t st_nlink;
    uint32_t st_uid;
    uint32_t st_gid;
    uint64_t st_rdev;
    uint64_t __pad1;
    int64_t  st_size;
    int32_t  st_blksize;
    int32_t  __pad2;
    int64_t  st_blocks;
    int64_t  st_atime;
    uint64_t st_atime_nsec;
    int64_t  st_mtime;
    uint64_t st_mtime_nsec;
    int64_t  st_ctime;
    uint64_t st_ctime_nsec;
    uint32_t __unused[2];
};
_Static_assert(sizeof(struct linux_stat) == 128U, "Linux generic struct stat");
#endif

/* What statx() writes, the same on every CPU, from <linux/stat.h> */
struct linux_statx_time {
    int64_t  tv_sec;
    uint32_t tv_nsec;
    int32_t  __reserved;
};
struct linux_statx {
    uint32_t stx_mask;
    uint32_t stx_blksize;
    uint64_t stx_attributes;
    uint32_t stx_nlink;
    uint32_t stx_uid;
    uint32_t stx_gid;
    uint16_t stx_mode;
    uint16_t __spare0;
    uint64_t stx_ino;
    uint64_t stx_size;
    uint64_t stx_blocks;
    uint64_t stx_attributes_mask;
    struct linux_statx_time stx_atime, stx_btime, stx_ctime, stx_mtime;
    uint32_t stx_rdev_major;
    uint32_t stx_rdev_minor;
    uint32_t stx_dev_major;
    uint32_t stx_dev_minor;
    uint64_t __spare2[14];
};
_Static_assert(sizeof(struct linux_statx) == 256U, "Linux struct statx");
#define LINUX_STATX_BASIC_STATS 0x7FFU

struct linux_pollfd {
    int fd;
    short events;
    short revents;
};

#define LINUX_POLLIN   0x0001
#define LINUX_POLLPRI  0x0002
#define LINUX_POLLOUT  0x0004
#define LINUX_POLLERR  0x0008
#define LINUX_POLLHUP  0x0010
#define LINUX_POLLNVAL 0x0020

#include "trap/syscall_context.h"
#include "sched/sched.h"
#include "syscall/usercopy.h"
#include "trap/syscall_status.h"
#include "time/ktime.h"
#include "mm.h"
#include "mm/aspace.h"
#include "mm/vm_mapping.h"

#define LINUX_CLOCK_MONOTONIC 1U
#define LINUX_NSEC_PER_SEC UINT64_C(1000000000)

#define LINUX_MAP_SHARED    0x01
#define LINUX_MAP_PRIVATE   0x02
#define LINUX_MAP_FIXED     0x10
#define LINUX_MAP_ANONYMOUS 0x20

#define LINUX_PROT_READ     0x1
#define LINUX_PROT_WRITE    0x2
#define LINUX_PROT_EXEC     0x4

#define LINUX_CONSOLE_WRITE_MAX 4096U
#define LINUX_IOV_MAX 1024
#define LINUX_GRND_NONBLOCK 1U
#define LINUX_RANDOM_MAX_BYTES 33554431U
#define LINUX_AT_EMPTY_PATH 0x1000U

#define ARCH_SET_GS 0x1001
#define ARCH_SET_FS 0x1002
#define ARCH_GET_FS 0x1003
#define ARCH_GET_GS 0x1004

#define LINUX_RLIMIT_STACK  3
#define LINUX_RLIMIT_NOFILE 7
#define LINUX_RLIMIT_RTPRIO 14

#include "linux_types.h"

struct linux_new_utsname {
    char sysname[65];
    char nodename[65];
    char release[65];
    char version[65];
    char machine[65];
    char domainname[65];
};

extern bh_operation_result_t bh_sys_read(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_write(bh_syscall_ctx_t *ctx);

static bh_operation_result_t linux_error(kstatus_t status) {
    return bh_op_result_value(-linux_errno_from_bh_status(status));
}

static bh_operation_result_t linux_sys_getpid(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) return bh_op_result_value(1);
    return bh_op_result_value(linux_program_number(ctx->process));
}

static bh_operation_result_t linux_sys_futex(bh_syscall_ctx_t *ctx) {
    return linux_futex_dispatch(ctx);
}

static bh_operation_result_t linux_sys_clock_gettime(bh_syscall_ctx_t *ctx) {
    uint64_t now_ns;
    linux_timespec_t value;
    bh_status_t status;

    if ((uint32_t)ctx->regs.arg[0] != LINUX_CLOCK_MONOTONIC) {
        return bh_op_result_kstatus(K_ERR_UNSUPPORTED);
    }
    now_ns = bh_ktime_now();
    value.tv_sec = (int64_t)(now_ns / LINUX_NSEC_PER_SEC);
    value.tv_nsec = (int64_t)(now_ns % LINUX_NSEC_PER_SEC);
    status = linux_times_to_user(ctx, ctx->regs.arg[1], &value, 1U);
    return bh_op_result_kstatus(bh_status_to_kstatus(status));
}

static uint32_t linux_prot_to_bh_prot(uint32_t l_prot) {
    uint32_t prot = 0;
    if (l_prot & LINUX_PROT_READ) prot |= VM_PROT_READ;
    if (l_prot & LINUX_PROT_WRITE) prot |= VM_PROT_WRITE;
    if (l_prot & LINUX_PROT_EXEC) prot |= VM_PROT_EXEC;
    prot |= VM_PROT_USER;
    return prot;
}

static bh_status_t linux_translate_mmap_request(bh_syscall_ctx_t *ctx, vm_map_request_t *req) {
    uintptr_t addr = ctx->regs.arg[0];
    size_t length = ctx->regs.arg[1];
    uint32_t prot = ctx->regs.arg[2];
    uint32_t flags = ctx->regs.arg[3];

    req->hint = addr;
    req->length = length;
    req->prot = linux_prot_to_bh_prot(prot);
    req->flags = 0;

    if (flags & LINUX_MAP_FIXED) {
        req->flags |= VM_MAP_FIXED;
    }

    if (flags & LINUX_MAP_ANONYMOUS) {
        req->type = VM_MAP_TYPE_ANON;
        req->object = NULL;
        req->object_offset = 0;
    } else {
        return BH_ERR_NOT_SUPPORTED;
    }

    return BH_OK;
}

static bh_operation_result_t linux_sys_mmap(bh_syscall_ctx_t *ctx) {
    vm_map_request_t req = {0};

    bh_status_t st = linux_translate_mmap_request(ctx, &req);
    if (st != BH_OK) return linux_error(bh_status_to_kstatus(st));

    uintptr_t result;
    if (!ctx->process || !ctx->process->addr_space) {
        return bh_op_result_value(-LINUX_EINVAL);
    }

    /* So that a free range is still free when it is mapped */
    const uint32_t begun = aspace_begin_change(ctx->process->addr_space);
    kstatus_t kst = req.hint != 0U ? vm_map_region(ctx->process->addr_space, &req, &result)
                                   : K_ERR_NOT_FOUND;
    if (kst != K_OK && (req.flags & VM_MAP_FIXED) == 0U) {
        /* The address was only a wish */
        kst = vm_find_free_range(ctx->process->addr_space, req.length, &req.hint);
        if (kst == K_OK) kst = vm_map_region(ctx->process->addr_space, &req, &result);
    }
    aspace_end_change(ctx->process->addr_space, begun);
    if (kst != K_OK) return linux_error(kst);

    return bh_op_result_value((long)result);
}

static bh_operation_result_t linux_sys_munmap(bh_syscall_ctx_t *ctx) {
    uintptr_t addr = ctx->regs.arg[0];
    size_t length = ctx->regs.arg[1];

    if (!ctx->process || !ctx->process->addr_space) {
        return bh_op_result_value(-LINUX_EINVAL);
    }

    kstatus_t kst = vm_unmap_region(ctx->process->addr_space, addr, length);
    if (kst != K_OK) return bh_op_result_value(-linux_errno_from_bh_status((kstatus_t)kst));

    return bh_op_result_value(0);
}

static bh_operation_result_t linux_sys_mprotect(bh_syscall_ctx_t *ctx) {
    uintptr_t addr = ctx->regs.arg[0];
    size_t length = ctx->regs.arg[1];
    uint32_t prot = ctx->regs.arg[2];

    if (!ctx->process || !ctx->process->addr_space) {
        return bh_op_result_value(-LINUX_EINVAL);
    }

    kstatus_t kst = vm_protect_region(ctx->process->addr_space, addr, length, linux_prot_to_bh_prot(prot));
    if (kst != K_OK) return bh_op_result_value(-linux_errno_from_bh_status((kstatus_t)kst));

    return bh_op_result_value(0);
}

static bh_operation_result_t change_brk(bh_syscall_ctx_t *ctx) {
    uintptr_t new_brk = (uintptr_t)ctx->regs.arg[0];
    uintptr_t current_brk = ctx->process->brk_current;
    uintptr_t start_brk = ctx->process->brk_start;

    if (new_brk == 0 || new_brk < start_brk) {
        return bh_op_result_value((long)current_brk);
    }

    uintptr_t aligned_current = (current_brk + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    uintptr_t aligned_new = (new_brk + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);

    if (aligned_new > aligned_current) {
        vm_map_request_t req = {0};
        req.hint = aligned_current;
        req.length = aligned_new - aligned_current;
        req.prot = VM_PROT_READ | VM_PROT_WRITE | VM_PROT_USER;
        req.flags = VM_MAP_FIXED;
        req.type = VM_MAP_TYPE_ANON;
        req.object = NULL;
        req.object_offset = 0;

        uintptr_t result;
        kstatus_t kst = vm_map_region(ctx->process->addr_space, &req, &result);
        if (kst != K_OK) return bh_op_result_value((long)current_brk); /* Linux reports no error */
    } else if (aligned_new < aligned_current) {
        kstatus_t kst = vm_unmap_region(ctx->process->addr_space, aligned_new, aligned_current - aligned_new);
        if (kst != K_OK) return bh_op_result_value((long)current_brk);
    }

    ctx->process->brk_current = new_brk;
    return bh_op_result_value((long)new_brk);
}

static bh_operation_result_t linux_sys_brk(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process || !ctx->process->addr_space) {
        return bh_op_result_value(-LINUX_EINVAL);
    }
    address_space_t *aspace = ctx->process->addr_space;
    const uint32_t begun = aspace_begin_change(aspace);
    const bh_operation_result_t result = change_brk(ctx);
    aspace_end_change(aspace, begun);
    return result;
}

/* Stops at the end of the string, because the next byte may not be readable. */
static bh_status_t linux_copy_path(char *dst, const char *user_path, size_t size) {
    for (size_t i = 0; i + 1U < size; i++) {
        bh_status_t status = bh_copy_from_user(&dst[i], user_path + i, 1U);
        if (status != BH_OK) return status;
        if (dst[i] == '\0') return BH_OK;
    }
    dst[size - 1U] = '\0';
    return BH_OK;
}

static bh_operation_result_t linux_do_open(bh_syscall_ctx_t *ctx, const char *pathname, int flags, int mode) {
    (void)mode;
    if (!ctx) return bh_op_result_value(-LINUX_EINVAL);

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);

    if (!pathname) {
        if (!st) return bh_op_result_value(3);
        int fd = -1;
        for (int i = 3; i < LINUX_MAX_FDS; i++) {
            if (st->fd_table[i].type == LINUX_FD_TYPE_NONE) {
                fd = i;
                break;
            }
        }
        if (fd == -1) return bh_op_result_value(-LINUX_EMFILE);
        st->fd_table[fd].type = LINUX_FD_TYPE_FILE;
        st->fd_table[fd].linux_fd = fd;
        st->fd_table[fd].open_flags = (uint32_t)flags;
        st->fd_table[fd].ref_count = 1;
        return bh_op_result_value(fd);
    }

    char path_buf[256];
    bh_status_t s = linux_copy_path(path_buf, pathname, sizeof(path_buf));
    if (s != BH_OK) {
        return bh_op_result_value(-linux_errno_from_bh_status((kstatus_t)s));
    }

    if (!st) return bh_op_result_value(-LINUX_EMFILE);

    int fd = -1;
    for (int i = 3; i < LINUX_MAX_FDS; i++) {
        if (st->fd_table[i].type == LINUX_FD_TYPE_NONE) {
            fd = i;
            break;
        }
    }
    if (fd == -1) return bh_op_result_value(-LINUX_EMFILE);

    if (strcmp(path_buf, "/dev/null") == 0) {
        st->fd_table[fd].type = LINUX_FD_TYPE_DEV_NULL;
    } else if (strcmp(path_buf, "/dev/zero") == 0) {
        st->fd_table[fd].type = LINUX_FD_TYPE_DEV_ZERO;
    } else if (strcmp(path_buf, "/dev/urandom") == 0 || strcmp(path_buf, "/dev/random") == 0) {
        st->fd_table[fd].type = LINUX_FD_TYPE_DEV_URANDOM;
    } else if (strcmp(path_buf, "/dev/tty") == 0 || strcmp(path_buf, "/dev/console") == 0 ||
               strcmp(path_buf, "/dev/ptmx") == 0 || strncmp(path_buf, "/dev/pts/", 9) == 0) {
        st->fd_table[fd].type = LINUX_FD_TYPE_CONSOLE;
    } else if (strcmp(path_buf, "/dev/binder") == 0 || strcmp(path_buf, "/dev/hwbinder") == 0 ||
               strcmp(path_buf, "/dev/vndbinder") == 0) {
        st->fd_table[fd].type = LINUX_FD_TYPE_DEV_BINDER;
    } else if (strcmp(path_buf, "/dev/ashmem") == 0) {
        st->fd_table[fd].type = LINUX_FD_TYPE_DEV_ASHMEM;
    } else if (strncmp(path_buf, "/proc/", 6) == 0) {
        linux_procfs_file_t *pf = linux_procfs_generate(path_buf, ctx->process);
        if (!pf) return bh_op_result_value(-LINUX_ENOENT);
        st->fd_table[fd].type = LINUX_FD_TYPE_PROC;
        st->fd_table[fd].priv_data = pf;
    } else {
        return bh_op_result_value(-LINUX_ENOENT);
    }

    st->fd_table[fd].linux_fd = fd;
    st->fd_table[fd].open_flags = (uint32_t)flags;
    st->fd_table[fd].file_offset = 0;
    st->fd_table[fd].ref_count = 1;

    return bh_op_result_value((long)fd);
}

static bh_operation_result_t linux_sys_open(bh_syscall_ctx_t *ctx) {
    const char *pathname = (const char *)ctx->regs.arg[0];
    int flags = (int)ctx->regs.arg[1];
    int mode = (int)ctx->regs.arg[2];
    return linux_do_open(ctx, pathname, flags, mode);
}

static bh_operation_result_t linux_sys_openat(bh_syscall_ctx_t *ctx) {
    // dirfd in ctx->regs.arg[0]
    const char *pathname = (const char *)ctx->regs.arg[1];
    int flags = (int)ctx->regs.arg[2];
    int mode = (int)ctx->regs.arg[3];
    return linux_do_open(ctx, pathname, flags, mode);
}

static bh_operation_result_t linux_sys_close(bh_syscall_ctx_t *ctx) {
    int fd = (int)ctx->regs.arg[0];
    if (fd < 0 || fd >= LINUX_MAX_FDS) {
        return bh_op_result_value(-LINUX_EBADF);
    }

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (st) {
        if (st->fd_table[fd].type == LINUX_FD_TYPE_NONE) {
            return bh_op_result_value(-LINUX_EBADF);
        }
        if (st->fd_table[fd].type == LINUX_FD_TYPE_PIPE_READ) {
            linux_pipe_close_read((linux_pipe_t *)st->fd_table[fd].priv_data);
        } else if (st->fd_table[fd].type == LINUX_FD_TYPE_PIPE_WRITE) {
            linux_pipe_close_write((linux_pipe_t *)st->fd_table[fd].priv_data);
        } else if (st->fd_table[fd].type == LINUX_FD_TYPE_EVENTFD) {
            linux_eventfd_unref((linux_eventfd_t *)st->fd_table[fd].priv_data);
        } else if (st->fd_table[fd].type == LINUX_FD_TYPE_TIMERFD) {
            linux_timerfd_unref((linux_timerfd_t *)st->fd_table[fd].priv_data);
        } else if (st->fd_table[fd].type == LINUX_FD_TYPE_EPOLL) {
            linux_epoll_unref((linux_epoll_t *)st->fd_table[fd].priv_data);
        } else if (st->fd_table[fd].type == LINUX_FD_TYPE_PROC) {
            linux_procfs_file_unref((linux_procfs_file_t *)st->fd_table[fd].priv_data);
        }
        st->fd_table[fd].type = LINUX_FD_TYPE_NONE;
        st->fd_table[fd].ref_count = 0;
        st->fd_table[fd].backing_capability = 0;
        st->fd_table[fd].priv_data = NULL;
    }
    return bh_op_result_value(0);
}

#define BINDER_WRITE_READ       0xc0306201UL
#define BINDER_SET_MAX_THREADS  0x40046205UL
#define BINDER_SET_CONTEXT_MGR  0x40046207UL
#define BINDER_THREAD_EXIT      0x40046208UL
#define BINDER_VERSION          0xc0046209UL

/*
 * Binder ioctl boundary status (BH-ANDROID-P1-007B):
 * The host-testable protocol engine lives in android_binder_protocol.c and is
 * entered through android_binder_protocol_ioctl(). Native wiring is kept
 * fail-closed here until the Linux personality can supply a trusted Android
 * caller SID, a per-open binder protocol context with its device domain, and
 * process-death handling. Returning false success is not allowed.
 */
static bh_operation_result_t linux_binder_ioctl_unsupported(void) {
    return bh_op_result_value(-LINUX_ENOSYS);
}

static bh_operation_result_t linux_sys_ioctl(bh_syscall_ctx_t *ctx) {
    int fd = (int)ctx->regs.arg[0];
    unsigned long cmd = (unsigned long)ctx->regs.arg[1];
    uintptr_t arg = (uintptr_t)ctx->regs.arg[2];

    if (fd < 0 || fd >= LINUX_MAX_FDS) {
        return bh_op_result_value(-LINUX_EBADF);
    }

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st || st->fd_table[fd].type == LINUX_FD_TYPE_NONE) {
        return bh_op_result_value(-LINUX_EBADF);
    }

    if (st->fd_table[fd].type == LINUX_FD_TYPE_DEV_BINDER) {
        if (cmd == BINDER_VERSION || cmd == BINDER_SET_MAX_THREADS ||
            cmd == BINDER_SET_CONTEXT_MGR || cmd == BINDER_THREAD_EXIT ||
            cmd == BINDER_WRITE_READ) {
            return linux_binder_ioctl_unsupported();
        }
        return bh_op_result_value(-LINUX_EINVAL);
    }

    return bh_op_result_value(-LINUX_ENOTTY);
}

static bh_operation_result_t linux_sys_getrandom(bh_syscall_ctx_t *ctx) {
    if (!ctx) return bh_op_result_value(-LINUX_EINVAL);
    void *buf = (void *)ctx->regs.arg[0];
    size_t count = (size_t)ctx->regs.arg[1];

    if (!buf && count > 0) return bh_op_result_value(-LINUX_EFAULT);
    if (count > LINUX_RANDOM_MAX_BYTES) count = LINUX_RANDOM_MAX_BYTES;

    size_t written = 0;
    while (written < count) {
        uint64_t random;
        size_t chunk = count - written;
        if (chunk > sizeof(random)) chunk = sizeof(random);
        /* Never a guessable number: programs make keys from these. Linux answers EAGAIN
         * too as long as it has no randomness and the program does not want to wait. */
        if (!arch_random_u64(&random)) {
            if (written != 0U) break;
            return bh_op_result_value((ctx->regs.arg[2] & LINUX_GRND_NONBLOCK) != 0U
                                          ? -LINUX_EAGAIN : -LINUX_ENOSYS);
        }
        bh_status_t s = bh_copy_to_user((uint8_t *)buf + written, &random, chunk);
        if (s != BH_OK) {
            return written ? bh_op_result_value((long)written) : bh_op_result_value(-LINUX_EFAULT);
        }
        written += chunk;
    }

    return bh_op_result_value((long)written);
}

/* Of a call that may have waited for a file */
static bh_operation_result_t file_result(bh_syscall_ctx_t *ctx, long result) {
    if (result == -LINUX_EINTR) result = linux_interrupted(ctx, LINUX_REPEAT_BY_ACTION);
    if (result == -LINUX_EPIPE && ctx->process) {
        const linux_signal_info_t info = {
            .number = LINUX_SIGPIPE, .code = LINUX_SI_USER,
            .sender = (int32_t)linux_program_number(ctx->process)};
        (void)linux_signal_send(ctx->process, ctx->thread, &info);
    }
    return bh_op_result_value(result);
}

static bh_operation_result_t linux_sys_read(bh_syscall_ctx_t *ctx) {
    if (!ctx) return bh_op_result_value(-LINUX_EINVAL);
    int fd = (int)ctx->regs.arg[0];
    void *buf = (void *)ctx->regs.arg[1];
    size_t count = (size_t)ctx->regs.arg[2];

    if (fd < 0 || fd >= LINUX_MAX_FDS) return bh_op_result_value(-LINUX_EBADF);

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st || st->fd_table[fd].type == LINUX_FD_TYPE_NONE) {
        return bh_op_result_value(-LINUX_EBADF);
    }

    bool nonblock = (st->fd_table[fd].open_flags & LINUX_O_NONBLOCK) != 0;

    if (st->fd_table[fd].type == LINUX_FD_TYPE_PIPE_READ) {
        long ret = linux_pipe_read((linux_pipe_t *)st->fd_table[fd].priv_data, buf, count, nonblock);
        return file_result(ctx, ret);
    }

    if (st->fd_table[fd].type == LINUX_FD_TYPE_EVENTFD) {
        long ret = linux_eventfd_read((linux_eventfd_t *)st->fd_table[fd].priv_data, buf, count, nonblock);
        return file_result(ctx, ret);
    }

    if (st->fd_table[fd].type == LINUX_FD_TYPE_TIMERFD) {
        long ret = linux_timerfd_read((linux_timerfd_t *)st->fd_table[fd].priv_data, buf, count, nonblock);
        return file_result(ctx, ret);
    }

    if (st->fd_table[fd].type == LINUX_FD_TYPE_PROC) {
        long ret = linux_procfs_read((linux_procfs_file_t *)st->fd_table[fd].priv_data, &st->fd_table[fd].file_offset, buf, count);
        return bh_op_result_value(ret);
    }

    if (st->fd_table[fd].type == LINUX_FD_TYPE_DEV_NULL) {
        return bh_op_result_value(0);
    }

    if (st->fd_table[fd].type == LINUX_FD_TYPE_DEV_ZERO) {
        if (!buf && count > 0) return bh_op_result_value(-LINUX_EFAULT);
        uint8_t zero_chunk[64] = {0};
        size_t written = 0;
        while (written < count) {
            size_t n = count - written;
            if (n > sizeof(zero_chunk)) n = sizeof(zero_chunk);
            bh_status_t s = bh_copy_to_user((uint8_t *)buf + written, zero_chunk, n);
            if (s != BH_OK) return written ? bh_op_result_value((long)written) : bh_op_result_value(-LINUX_EFAULT);
            written += n;
        }
        return bh_op_result_value((long)count);
    }

    if (st->fd_table[fd].type == LINUX_FD_TYPE_DEV_URANDOM) {
        ctx->regs.arg[0] = (uintptr_t)buf;
        ctx->regs.arg[1] = count;
        ctx->regs.arg[2] = LINUX_GRND_NONBLOCK;
        return linux_sys_getrandom(ctx);
    }

    if (st->fd_table[fd].type == LINUX_FD_TYPE_CONSOLE) {
        return bh_sys_read(ctx);
    }

    return bh_op_result_value(-LINUX_EBADF);
}

static bh_operation_result_t linux_sys_write(bh_syscall_ctx_t *ctx) {
    if (!ctx) return bh_op_result_value(-LINUX_EINVAL);
    int fd = (int)ctx->regs.arg[0];
    const void *buf = (const void *)ctx->regs.arg[1];
    size_t count = (size_t)ctx->regs.arg[2];

    if (fd < 0 || fd >= LINUX_MAX_FDS) return bh_op_result_value(-LINUX_EBADF);

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st || st->fd_table[fd].type == LINUX_FD_TYPE_NONE) {
        return bh_op_result_value(-LINUX_EBADF);
    }

    bool nonblock = (st->fd_table[fd].open_flags & LINUX_O_NONBLOCK) != 0;

    if (st->fd_table[fd].type == LINUX_FD_TYPE_PIPE_WRITE) {
        long ret = linux_pipe_write((linux_pipe_t *)st->fd_table[fd].priv_data, buf, count, nonblock);
        return file_result(ctx, ret);
    }

    if (st->fd_table[fd].type == LINUX_FD_TYPE_EVENTFD) {
        long ret = linux_eventfd_write((linux_eventfd_t *)st->fd_table[fd].priv_data, buf, count, nonblock);
        return file_result(ctx, ret);
    }

    if (st->fd_table[fd].type == LINUX_FD_TYPE_PROC) {
        if ((st->fd_table[fd].open_flags & LINUX_O_ACCMODE) == 0U) return bh_op_result_value(-LINUX_EBADF);
        return bh_op_result_value(linux_procfs_write(st->fd_table[fd].priv_data, ctx->process, buf, count));
    }

    if (st->fd_table[fd].type == LINUX_FD_TYPE_TIMERFD) {
        return bh_op_result_value(-LINUX_EINVAL);
    }

    if (st->fd_table[fd].type == LINUX_FD_TYPE_DEV_NULL || st->fd_table[fd].type == LINUX_FD_TYPE_DEV_ZERO) {
        return bh_op_result_value((long)count);
    }

    if (st->fd_table[fd].type == LINUX_FD_TYPE_CONSOLE) {
        if (!ctx->process) {
            /* Mock test runner write response */
            return bh_op_result_value((long)count);
        }
        ctx->regs.arg[0] = 1U; /* the console, also when the file has another number */
        if (count > LINUX_CONSOLE_WRITE_MAX) ctx->regs.arg[2] = LINUX_CONSOLE_WRITE_MAX;
        return bh_sys_write(ctx);
    }

    return bh_op_result_value(-LINUX_EBADF);
}

static bh_operation_result_t linux_sys_writev(bh_syscall_ctx_t *ctx) {
    const uintptr_t fd = ctx->regs.arg[0];
    const uintptr_t vector = ctx->regs.arg[1];
    const int count = (int)ctx->regs.arg[2];
    if (count < 0 || count > LINUX_IOV_MAX) return bh_op_result_value(-LINUX_EINVAL);

    long written = 0;
    for (int i = 0; i < count; ++i) {
        struct { uintptr_t base; uintptr_t length; } part;
        if (bh_copy_from_user(&part, (const void *)(vector + (uintptr_t)i * sizeof(part)),
                              sizeof(part)) != BH_OK)
            return bh_op_result_value(written != 0 ? written : -LINUX_EFAULT);
        if (part.length == 0U) continue;
        ctx->regs.arg[0] = fd;
        ctx->regs.arg[1] = part.base;
        ctx->regs.arg[2] = part.length;
        bh_operation_result_t result = linux_sys_write(ctx);
        const long done = result.domain == BH_STATUS_DOMAIN_KSTATUS
            ? -linux_errno_from_bh_status((kstatus_t)result.value) : (long)result.value;
        if (done < 0 && written != 0) linux_not_interrupted(ctx);
        if (done < 0) return bh_op_result_value(written != 0 ? written : done);
        written += done;
        if ((uintptr_t)done < part.length) break;
    }
    return bh_op_result_value(written);
}

static bh_operation_result_t linux_sys_arch_prctl(bh_syscall_ctx_t *ctx) {
    if (!ctx) return bh_op_result_value(-LINUX_EINVAL);
    int code = (int)ctx->regs.arg[0];
    uintptr_t addr = ctx->regs.arg[1];

    switch (code) {
        case ARCH_SET_FS:
            /* Refuses an address that the CPU would fault on */
            if (sched_set_thread_pointer(addr) != K_OK) return bh_op_result_value(-LINUX_EPERM);
            return bh_op_result_value(0);

        case ARCH_GET_FS: {
            uint64_t val = sched_current_thread()->thread_pointer;
            bh_status_t s = bh_copy_to_user((void *)addr, &val, sizeof(val));
            if (s != BH_OK) return bh_op_result_value(-LINUX_EFAULT);
            return bh_op_result_value(0);
        }

        /* ARCH_SET_GS included: the kernel does not keep that register for a thread */
        default:
            return bh_op_result_value(-LINUX_EINVAL);
    }
}

static bh_operation_result_t linux_sys_uname(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->regs.arg[0]) return bh_op_result_value(-LINUX_EFAULT);

    struct linux_new_utsname uts;
    memset(&uts, 0, sizeof(uts));

    strncpy(uts.sysname, "Linux", sizeof(uts.sysname) - 1);
    strncpy(uts.nodename, "bharat-os", sizeof(uts.nodename) - 1);
    strncpy(uts.release, "5.15.0-bharat", sizeof(uts.release) - 1);
    strncpy(uts.version, "#1 SMP Bharat-OS 2026", sizeof(uts.version) - 1);
#if defined(__x86_64__)
    strncpy(uts.machine, "x86_64", sizeof(uts.machine) - 1);
#elif defined(__aarch64__)
    strncpy(uts.machine, "aarch64", sizeof(uts.machine) - 1);
#elif defined(__riscv) && (__riscv_xlen == 64)
    strncpy(uts.machine, "riscv64", sizeof(uts.machine) - 1);
#elif defined(__riscv) && (__riscv_xlen == 32)
    strncpy(uts.machine, "riscv32", sizeof(uts.machine) - 1);
#elif defined(__arm__)
    strncpy(uts.machine, "armv7l", sizeof(uts.machine) - 1);
#else
    strncpy(uts.machine, "unknown", sizeof(uts.machine) - 1);
#endif
    strncpy(uts.domainname, "localdomain", sizeof(uts.domainname) - 1);

    bh_status_t s = bh_copy_to_user((void *)ctx->regs.arg[0], &uts, sizeof(uts));
    if (s != BH_OK) return bh_op_result_value(-LINUX_EFAULT);

    return bh_op_result_value(0);
}

static linux_rlimit64_t linux_limit_of(const bh_process_t *process, int resource) {
    switch (resource) {
        case LINUX_RLIMIT_STACK:
            return (linux_rlimit64_t){ .rlim_cur = 8ULL * 1024ULL * 1024ULL, .rlim_max = 8ULL * 1024ULL * 1024ULL };
        case LINUX_RLIMIT_NOFILE:
            return (linux_rlimit64_t){ .rlim_cur = 1024ULL, .rlim_max = 4096ULL };
        case LINUX_RLIMIT_RTPRIO: {
            const uint64_t limit = linux_schedule_limit(process);
            return (linux_rlimit64_t){ .rlim_cur = limit, .rlim_max = limit };
        }
        default:
            return (linux_rlimit64_t){ .rlim_cur = UINT64_MAX, .rlim_max = UINT64_MAX };
    }
}

static bh_operation_result_t linux_sys_prlimit64(bh_syscall_ctx_t *ctx) {
    if (!ctx) return bh_op_result_value(-LINUX_EINVAL);
    int resource = (int)ctx->regs.arg[1];
    void *old_lim = (void *)ctx->regs.arg[3];

    if (old_lim) {
        const linux_rlimit64_t lim = linux_limit_of(ctx->process, resource);
        bh_status_t s = bh_copy_to_user(old_lim, &lim, sizeof(lim));
        if (s != BH_OK) return bh_op_result_value(-LINUX_EFAULT);
    }
    return bh_op_result_value(0);
}

extern const bh_personality_syscall_table_t bh_linux_syscall_table;

/* These use only the calling thread, the clock and memory that is there, or go home by themselves
 * if they need more. The rest uses what
 * belongs to the home CPU of the program, or tables that have no lock. */
static bool linux_runs_on_any_cpu(uint32_t nr) {
    const bh_syscall_handler_t handler = bh_linux_syscall_table.table[nr].handler;
    return handler == linux_sys_futex || handler == linux_sys_sched_yield ||
           handler == linux_sys_nanosleep || handler == linux_sys_clock_nanosleep ||
           handler == linux_sys_clock_gettime || handler == linux_sys_getpid ||
           handler == linux_sys_gettid || handler == linux_sys_rt_sigprocmask ||
           handler == linux_sys_rt_sigreturn || handler == linux_sys_madvise;
}

static bh_operation_result_t linux_sys_pipe2(bh_syscall_ctx_t *ctx) {
    if (!ctx) return bh_op_result_value(-LINUX_EINVAL);
    int *pipefd = (int *)ctx->regs.arg[0];
    int flags = (int)ctx->regs.arg[1];

    if (!pipefd) return bh_op_result_value(-LINUX_EFAULT);

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st) return bh_op_result_value(-LINUX_ENOMEM);

    int r_fd = -1, w_fd = -1;
    for (int i = 3; i < LINUX_MAX_FDS; i++) {
        if (st->fd_table[i].type == LINUX_FD_TYPE_NONE) {
            if (r_fd == -1) r_fd = i;
            else if (w_fd == -1) { w_fd = i; break; }
        }
    }
    if (r_fd == -1 || w_fd == -1) return bh_op_result_value(-LINUX_EMFILE);

    linux_pipe_t *pipe = linux_pipe_alloc();
    if (!pipe) return bh_op_result_value(-LINUX_ENFILE);

    st->fd_table[r_fd].type = LINUX_FD_TYPE_PIPE_READ;
    st->fd_table[r_fd].linux_fd = r_fd;
    st->fd_table[r_fd].open_flags = (uint32_t)flags;
    st->fd_table[r_fd].priv_data = pipe;
    st->fd_table[r_fd].ref_count = 1;

    st->fd_table[w_fd].type = LINUX_FD_TYPE_PIPE_WRITE;
    st->fd_table[w_fd].linux_fd = w_fd;
    st->fd_table[w_fd].open_flags = (uint32_t)flags;
    st->fd_table[w_fd].priv_data = pipe;
    st->fd_table[w_fd].ref_count = 1;

    int fds[2] = { r_fd, w_fd };
    bh_status_t s = bh_copy_to_user(pipefd, fds, sizeof(fds));
    if (s != BH_OK) {
        linux_pipe_close_read(pipe);
        linux_pipe_close_write(pipe);
        st->fd_table[r_fd].type = LINUX_FD_TYPE_NONE;
        st->fd_table[w_fd].type = LINUX_FD_TYPE_NONE;
        return bh_op_result_value(-LINUX_EFAULT);
    }

    return bh_op_result_value(0);
}

static bh_operation_result_t linux_sys_pipe(bh_syscall_ctx_t *ctx) {
    if (!ctx) return bh_op_result_value(-LINUX_EINVAL);
    ctx->regs.arg[1] = 0;
    return linux_sys_pipe2(ctx);
}

static bh_operation_result_t linux_sys_dup(bh_syscall_ctx_t *ctx) {
    int oldfd = (int)ctx->regs.arg[0];
    if (oldfd < 0 || oldfd >= LINUX_MAX_FDS) return bh_op_result_value(-LINUX_EBADF);

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st || st->fd_table[oldfd].type == LINUX_FD_TYPE_NONE) {
        return bh_op_result_value(-LINUX_EBADF);
    }

    int newfd = -1;
    for (int i = 0; i < LINUX_MAX_FDS; i++) {
        if (st->fd_table[i].type == LINUX_FD_TYPE_NONE) {
            newfd = i;
            break;
        }
    }
    if (newfd == -1) return bh_op_result_value(-LINUX_EMFILE);

    st->fd_table[newfd] = st->fd_table[oldfd];
    st->fd_table[newfd].linux_fd = newfd;
    st->fd_table[newfd].ref_count = 1;
    st->fd_table[newfd].open_flags &= ~LINUX_O_CLOEXEC;
    linux_file_claim(&st->fd_table[newfd]);

    return bh_op_result_value(newfd);
}

static bh_operation_result_t linux_sys_dup2(bh_syscall_ctx_t *ctx) {
    int oldfd = (int)ctx->regs.arg[0];
    int newfd = (int)ctx->regs.arg[1];
    if (oldfd < 0 || oldfd >= LINUX_MAX_FDS || newfd < 0 || newfd >= LINUX_MAX_FDS) {
        return bh_op_result_value(-LINUX_EBADF);
    }
    if (oldfd == newfd) return bh_op_result_value(newfd);

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st || st->fd_table[oldfd].type == LINUX_FD_TYPE_NONE) {
        return bh_op_result_value(-LINUX_EBADF);
    }

    if (st->fd_table[newfd].type != LINUX_FD_TYPE_NONE) {
        ctx->regs.arg[0] = newfd;
        linux_sys_close(ctx);
        ctx->regs.arg[0] = oldfd;
    }

    st->fd_table[newfd] = st->fd_table[oldfd];
    st->fd_table[newfd].linux_fd = newfd;
    st->fd_table[newfd].ref_count = 1;
    st->fd_table[newfd].open_flags &= ~LINUX_O_CLOEXEC;
    linux_file_claim(&st->fd_table[newfd]);

    return bh_op_result_value(newfd);
}

static bh_operation_result_t linux_sys_dup3(bh_syscall_ctx_t *ctx) {
    int oldfd = (int)ctx->regs.arg[0];
    int newfd = (int)ctx->regs.arg[1];
    int flags = (int)ctx->regs.arg[2];

    if (oldfd == newfd) return bh_op_result_value(-LINUX_EINVAL);
    bh_operation_result_t res = linux_sys_dup2(ctx);
    if (res.domain == BH_STATUS_DOMAIN_VALUE && res.value >= 0) {
        linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
        if (st && (flags & LINUX_O_CLOEXEC)) {
            st->fd_table[newfd].open_flags |= LINUX_O_CLOEXEC;
        }
    }
    return res;
}

static bh_operation_result_t linux_sys_fcntl(bh_syscall_ctx_t *ctx) {
    int fd = (int)ctx->regs.arg[0];
    int cmd = (int)ctx->regs.arg[1];
    long arg = (long)ctx->regs.arg[2];

    if (fd < 0 || fd >= LINUX_MAX_FDS) return bh_op_result_value(-LINUX_EBADF);
    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st || st->fd_table[fd].type == LINUX_FD_TYPE_NONE) {
        return bh_op_result_value(-LINUX_EBADF);
    }

    switch (cmd) {
        case LINUX_F_DUPFD:
        case LINUX_F_DUPFD_CLOEXEC: {
            if (arg < 0 || arg >= LINUX_MAX_FDS) return bh_op_result_value(-LINUX_EINVAL);
            int newfd = -1;
            for (int i = (int)arg; i < LINUX_MAX_FDS; i++) {
                if (st->fd_table[i].type == LINUX_FD_TYPE_NONE) {
                    newfd = i;
                    break;
                }
            }
            if (newfd == -1) return bh_op_result_value(-LINUX_EMFILE);
            st->fd_table[newfd] = st->fd_table[fd];
            st->fd_table[newfd].linux_fd = newfd;
            st->fd_table[newfd].ref_count = 1;
            if (cmd == LINUX_F_DUPFD_CLOEXEC) {
                st->fd_table[newfd].open_flags |= LINUX_O_CLOEXEC;
            } else {
                st->fd_table[newfd].open_flags &= ~LINUX_O_CLOEXEC;
            }
            linux_file_claim(&st->fd_table[newfd]);
            return bh_op_result_value(newfd);
        }

        case LINUX_F_GETFD:
            return bh_op_result_value((st->fd_table[fd].open_flags & LINUX_O_CLOEXEC) ? LINUX_FD_CLOEXEC : 0);

        case LINUX_F_SETFD:
            if (arg & LINUX_FD_CLOEXEC) {
                st->fd_table[fd].open_flags |= LINUX_O_CLOEXEC;
            } else {
                st->fd_table[fd].open_flags &= ~LINUX_O_CLOEXEC;
            }
            return bh_op_result_value(0);

        case LINUX_F_GETFL:
            return bh_op_result_value(st->fd_table[fd].open_flags);

        case LINUX_F_SETFL:
            st->fd_table[fd].open_flags = (st->fd_table[fd].open_flags & ~LINUX_O_NONBLOCK) | ((uint32_t)arg & LINUX_O_NONBLOCK);
            return bh_op_result_value(0);

        default:
            return bh_op_result_value(0);
    }
}

static bh_operation_result_t linux_sys_eventfd2(bh_syscall_ctx_t *ctx) {
    if (!ctx) return bh_op_result_value(-LINUX_EINVAL);
    unsigned int initval = (unsigned int)ctx->regs.arg[0];
    int flags = (int)ctx->regs.arg[1];

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st) return bh_op_result_value(-LINUX_ENOMEM);

    int fd = -1;
    for (int i = 3; i < LINUX_MAX_FDS; i++) {
        if (st->fd_table[i].type == LINUX_FD_TYPE_NONE) {
            fd = i;
            break;
        }
    }
    if (fd == -1) return bh_op_result_value(-LINUX_EMFILE);

    linux_eventfd_t *efd = linux_eventfd_alloc(initval, flags);
    if (!efd) return bh_op_result_value(-LINUX_ENFILE);

    st->fd_table[fd].type = LINUX_FD_TYPE_EVENTFD;
    st->fd_table[fd].linux_fd = fd;
    st->fd_table[fd].open_flags = (uint32_t)flags;
    st->fd_table[fd].priv_data = efd;
    st->fd_table[fd].ref_count = 1;

    return bh_op_result_value(fd);
}

static bh_operation_result_t linux_sys_eventfd(bh_syscall_ctx_t *ctx) {
    if (!ctx) return bh_op_result_value(-LINUX_EINVAL);
    ctx->regs.arg[1] = 0;
    return linux_sys_eventfd2(ctx);
}


static bh_operation_result_t linux_sys_timerfd_create(bh_syscall_ctx_t *ctx) {
    if (!ctx) return bh_op_result_value(-LINUX_EINVAL);
    int clockid = (int)ctx->regs.arg[0];
    int flags = (int)ctx->regs.arg[1];

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st) return bh_op_result_value(-LINUX_ENOMEM);

    int fd = -1;
    for (int i = 3; i < LINUX_MAX_FDS; i++) {
        if (st->fd_table[i].type == LINUX_FD_TYPE_NONE) {
            fd = i;
            break;
        }
    }
    if (fd == -1) return bh_op_result_value(-LINUX_EMFILE);

    linux_timerfd_t *tfd = linux_timerfd_alloc(clockid, flags);
    if (!tfd) return bh_op_result_value(-LINUX_ENFILE);

    st->fd_table[fd].type = LINUX_FD_TYPE_TIMERFD;
    st->fd_table[fd].linux_fd = fd;
    st->fd_table[fd].open_flags = (uint32_t)flags;
    st->fd_table[fd].priv_data = tfd;
    st->fd_table[fd].ref_count = 1;

    return bh_op_result_value(fd);
}

static bh_operation_result_t linux_sys_timerfd_settime(bh_syscall_ctx_t *ctx) {
    int fd = (int)ctx->regs.arg[0];
    int flags = (int)ctx->regs.arg[1];
    const struct linux_itimerspec *new_val = (const struct linux_itimerspec *)ctx->regs.arg[2];
    struct linux_itimerspec *old_val = (struct linux_itimerspec *)ctx->regs.arg[3];

    if (fd < 0 || fd >= LINUX_MAX_FDS || !new_val) return bh_op_result_value(-LINUX_EINVAL);
    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st || st->fd_table[fd].type != LINUX_FD_TYPE_TIMERFD) return bh_op_result_value(-LINUX_EBADF);

    struct linux_itimerspec nv;
    bh_status_t s = linux_times_from_user(ctx, (linux_timespec_t *)&nv, (uintptr_t)new_val, 2U);
    if (s != BH_OK) return bh_op_result_value(-LINUX_EFAULT);

    uint64_t init_ns = (uint64_t)nv.it_value.tv_sec * LINUX_NSEC_PER_SEC + (uint64_t)nv.it_value.tv_nsec;
    uint64_t intv_ns = (uint64_t)nv.it_interval.tv_sec * LINUX_NSEC_PER_SEC + (uint64_t)nv.it_interval.tv_nsec;
    uint64_t old_init = 0, old_intv = 0;

    linux_timerfd_t *tfd = (linux_timerfd_t *)st->fd_table[fd].priv_data;
    long ret = linux_timerfd_settime(tfd, flags, init_ns, intv_ns, &old_init, &old_intv);
    if (ret != 0) return bh_op_result_value(ret);

    if (old_val) {
        struct linux_itimerspec ov;
        ov.it_value.tv_sec = (int64_t)(old_init / LINUX_NSEC_PER_SEC);
        ov.it_value.tv_nsec = (int64_t)(old_init % LINUX_NSEC_PER_SEC);
        ov.it_interval.tv_sec = (int64_t)(old_intv / LINUX_NSEC_PER_SEC);
        ov.it_interval.tv_nsec = (int64_t)(old_intv % LINUX_NSEC_PER_SEC);
        (void)linux_times_to_user(ctx, (uintptr_t)old_val, (const linux_timespec_t *)&ov, 2U);
    }

    return bh_op_result_value(0);
}

static bh_operation_result_t linux_sys_timerfd_gettime(bh_syscall_ctx_t *ctx) {
    int fd = (int)ctx->regs.arg[0];
    struct linux_itimerspec *curr_val = (struct linux_itimerspec *)ctx->regs.arg[1];
    if (fd < 0 || fd >= LINUX_MAX_FDS || !curr_val) return bh_op_result_value(-LINUX_EINVAL);

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st || st->fd_table[fd].type != LINUX_FD_TYPE_TIMERFD) return bh_op_result_value(-LINUX_EBADF);

    uint64_t cur_init = 0, cur_intv = 0;
    linux_timerfd_t *tfd = (linux_timerfd_t *)st->fd_table[fd].priv_data;
    long ret = linux_timerfd_gettime(tfd, &cur_init, &cur_intv);
    if (ret != 0) return bh_op_result_value(ret);

    struct linux_itimerspec cv;
    cv.it_value.tv_sec = (int64_t)(cur_init / LINUX_NSEC_PER_SEC);
    cv.it_value.tv_nsec = (int64_t)(cur_init % LINUX_NSEC_PER_SEC);
    cv.it_interval.tv_sec = (int64_t)(cur_intv / LINUX_NSEC_PER_SEC);
    cv.it_interval.tv_nsec = (int64_t)(cur_intv % LINUX_NSEC_PER_SEC);
    (void)linux_times_to_user(ctx, (uintptr_t)curr_val, (const linux_timespec_t *)&cv, 2U);

    return bh_op_result_value(0);
}

static bh_operation_result_t linux_sys_epoll_create1(bh_syscall_ctx_t *ctx) {
    if (!ctx) return bh_op_result_value(-LINUX_EINVAL);
    int flags = (int)ctx->regs.arg[0];

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st) return bh_op_result_value(-LINUX_ENOMEM);

    int fd = -1;
    for (int i = 3; i < LINUX_MAX_FDS; i++) {
        if (st->fd_table[i].type == LINUX_FD_TYPE_NONE) {
            fd = i;
            break;
        }
    }
    if (fd == -1) return bh_op_result_value(-LINUX_EMFILE);

    linux_epoll_t *ep = linux_epoll_alloc(flags);
    if (!ep) return bh_op_result_value(-LINUX_ENFILE);

    st->fd_table[fd].type = LINUX_FD_TYPE_EPOLL;
    st->fd_table[fd].linux_fd = fd;
    st->fd_table[fd].open_flags = (uint32_t)flags;
    st->fd_table[fd].priv_data = ep;
    st->fd_table[fd].ref_count = 1;

    return bh_op_result_value(fd);
}

static bh_operation_result_t linux_sys_epoll_create(bh_syscall_ctx_t *ctx) {
    if (!ctx) return bh_op_result_value(-LINUX_EINVAL);
    int size = (int)ctx->regs.arg[0];
    if (size <= 0) return bh_op_result_value(-LINUX_EINVAL);
    ctx->regs.arg[0] = 0;
    return linux_sys_epoll_create1(ctx);
}

static bh_operation_result_t linux_sys_epoll_ctl(bh_syscall_ctx_t *ctx) {
    int epfd = (int)ctx->regs.arg[0];
    int op = (int)ctx->regs.arg[1];
    int fd = (int)ctx->regs.arg[2];
    const struct linux_epoll_event *event = (const struct linux_epoll_event *)ctx->regs.arg[3];

    if (epfd < 0 || epfd >= LINUX_MAX_FDS || fd < 0 || fd >= LINUX_MAX_FDS) {
        return bh_op_result_value(-LINUX_EBADF);
    }

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st || st->fd_table[epfd].type != LINUX_FD_TYPE_EPOLL || st->fd_table[fd].type == LINUX_FD_TYPE_NONE) {
        return bh_op_result_value(-LINUX_EBADF);
    }

    struct linux_epoll_event ev;
    if (event && (op == LINUX_EPOLL_CTL_ADD || op == LINUX_EPOLL_CTL_MOD)) {
        bh_status_t s = bh_copy_from_user(&ev, event, sizeof(ev));
        if (s != BH_OK) return bh_op_result_value(-LINUX_EFAULT);
    }

    linux_epoll_t *ep = (linux_epoll_t *)st->fd_table[epfd].priv_data;
    long ret = linux_epoll_ctl(ep, op, fd, &ev);
    return bh_op_result_value(ret);
}

static bh_operation_result_t linux_sys_epoll_wait(bh_syscall_ctx_t *ctx) {
    int epfd = (int)ctx->regs.arg[0];
    struct linux_epoll_event *events = (struct linux_epoll_event *)ctx->regs.arg[1];
    int maxevents = (int)ctx->regs.arg[2];
    int timeout = (int)ctx->regs.arg[3];

    if (epfd < 0 || epfd >= LINUX_MAX_FDS || !events || maxevents <= 0) {
        return bh_op_result_value(-LINUX_EINVAL);
    }

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st || st->fd_table[epfd].type != LINUX_FD_TYPE_EPOLL) {
        return bh_op_result_value(-LINUX_EBADF);
    }

    struct linux_epoll_event k_events[16];
    int fetch_count = maxevents > 16 ? 16 : maxevents;

    linux_epoll_t *ep = (linux_epoll_t *)st->fd_table[epfd].priv_data;
    long ret = linux_epoll_wait(ep, st, k_events, fetch_count, timeout);
    if (ret > 0) {
        bh_status_t s = bh_copy_to_user(events, k_events, (size_t)ret * sizeof(struct linux_epoll_event));
        if (s != BH_OK) return bh_op_result_value(-LINUX_EFAULT);
    }
    return bh_op_result_value(ret);
}

static bh_operation_result_t linux_sys_epoll_pwait(bh_syscall_ctx_t *ctx) {
    const long failed = linux_mask_for_call(ctx, ctx->regs.arg[4], ctx->regs.arg[5]);
    if (failed != 0) return bh_op_result_value(failed);
    return bh_op_result_value(linux_mask_after_call(ctx, linux_sys_epoll_wait(ctx).value));
}

_Static_assert(LINUX_POLLIN == LINUX_EPOLLIN && LINUX_POLLOUT == LINUX_EPOLLOUT &&
               LINUX_POLLERR == LINUX_EPOLLERR && LINUX_POLLHUP == LINUX_EPOLLHUP, "same bits");

#define LINUX_POLL_MAX_FILES 64U

/* How many files are ready. With a set, also waits for the others. */
static int linux_poll_look(const linux_process_state_t *st, struct linux_pollfd *fds, size_t count,
                           wait_set_t *set, uint64_t *until_ns) {
    int ready = 0;
    for (size_t i = 0; i < count; i++) {
        const int fd = fds[i].fd;
        fds[i].revents = 0;
        if (fd < 0) continue; /* the program does not want to know about this one now */
        if (fd >= LINUX_MAX_FDS || st->fd_table[fd].type == LINUX_FD_TYPE_NONE) {
            fds[i].revents = LINUX_POLLNVAL;
        } else {
            const uint32_t asked = (uint16_t)fds[i].events | LINUX_POLLERR | LINUX_POLLHUP;
            if (set) linux_file_wait(&st->fd_table[fd], asked, set, until_ns);
            fds[i].revents = (short)(linux_file_ready(&st->fd_table[fd]) & asked);
        }
        if (fds[i].revents != 0) ready++;
    }
    return ready;
}

static bh_operation_result_t linux_sys_poll(bh_syscall_ctx_t *ctx) {
    struct linux_pollfd *fds = (struct linux_pollfd *)ctx->regs.arg[0];
    uint64_t nfds = ctx->regs.arg[1];
    int timeout = (int)ctx->regs.arg[2];

    if (!fds && nfds > 0) return bh_op_result_value(-LINUX_EFAULT);
    if (nfds > LINUX_POLL_MAX_FILES) return bh_op_result_value(-LINUX_EINVAL);

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st) return bh_op_result_value(-LINUX_ENOMEM);

    struct linux_pollfd k_fds[LINUX_POLL_MAX_FILES];
    /* Without files this is a way to sleep */
    if (nfds > 0 &&
        bh_copy_from_user(k_fds, fds, (size_t)nfds * sizeof(struct linux_pollfd)) != BH_OK)
        return bh_op_result_value(-LINUX_EFAULT);

    const uint64_t end = linux_call_end(
        ctx, timeout < 0 ? WAIT_NO_END : bh_ktime_now() + (uint64_t)timeout * 1000000ULL);
    bool interrupted = false;
    for (;;) {
        int ready = linux_poll_look(st, k_fds, (size_t)nfds, NULL, NULL);
        if (ready == 0 && interrupted) return bh_op_result_value(linux_interrupted_until(ctx, end));
        if (ready == 0 && timeout != 0 && (timeout < 0 || bh_ktime_now() < end)) {
            wait_entry_t entries[LINUX_POLL_MAX_FILES];
            wait_set_t set;
            uint64_t until = end;
            wait_set_begin(&set, entries, LINUX_POLL_MAX_FILES);
            ready = linux_poll_look(st, k_fds, (size_t)nfds, &set, &until);
            if (ready == 0) {
                interrupted = wait_set_finish(&set, until) == K_ERR_INTERRUPTED &&
                              linux_signal_waits();
                continue;
            }
            wait_set_cancel(&set);
        }
        if (nfds > 0 &&
            bh_copy_to_user(fds, k_fds, (size_t)nfds * sizeof(struct linux_pollfd)) != BH_OK)
            return bh_op_result_value(-LINUX_EFAULT);
        return bh_op_result_value(ready);
    }
}

/* Like poll(), but the timeout is in memory. Without one it waits for ever. */
static bh_operation_result_t linux_sys_ppoll(bh_syscall_ctx_t *ctx) {
    int timeout = -1;
    if (ctx->regs.arg[2] != 0U) {
        linux_timespec_t ts;
        if (linux_times_from_user(ctx, &ts, ctx->regs.arg[2], 1U) != BH_OK)
            return bh_op_result_value(-LINUX_EFAULT);
        if (ts.tv_sec < 0 || ts.tv_nsec < 0 || ts.tv_nsec >= (int64_t)LINUX_NSEC_PER_SEC)
            return bh_op_result_value(-LINUX_EINVAL);
        timeout = ts.tv_sec >= INT32_MAX / 1000 ? INT32_MAX
                : (int)(ts.tv_sec * 1000 + (ts.tv_nsec + 999999) / 1000000);
    }
    const long failed = linux_mask_for_call(ctx, ctx->regs.arg[3], ctx->regs.arg[4]);
    if (failed != 0) return bh_op_result_value(failed);
    ctx->regs.arg[2] = (uintptr_t)timeout;
    return bh_op_result_value(linux_mask_after_call(ctx, linux_sys_poll(ctx).value));
}

static bh_operation_result_t linux_sys_getcwd(bh_syscall_ctx_t *ctx) {
    char *buf = (char *)ctx->regs.arg[0];
    size_t size = (size_t)ctx->regs.arg[1];
    if (!buf || size == 0) return bh_op_result_value(-LINUX_EINVAL);

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    const char *cwd = (st && st->cwd[0]) ? st->cwd : "/";
    size_t len = strlen(cwd) + 1;
    if (len > size) return bh_op_result_value(-LINUX_ERANGE);

    bh_status_t s = bh_copy_to_user(buf, cwd, len);
    if (s != BH_OK) return bh_op_result_value(-LINUX_EFAULT);

    return bh_op_result_value((long)len);
}

static bh_operation_result_t linux_sys_chdir(bh_syscall_ctx_t *ctx) {
    const char *path = (const char *)ctx->regs.arg[0];
    if (!path) return bh_op_result_value(-LINUX_EFAULT);

    char path_buf[256];
    bh_status_t s = linux_copy_path(path_buf, path, sizeof(path_buf));
    if (s != BH_OK) return bh_op_result_value(-LINUX_EFAULT);

    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st) return bh_op_result_value(-LINUX_ENOMEM);

    if (path_buf[0] == '\0') {
        return bh_op_result_value(-LINUX_ENOENT);
    }
    if (strcmp(path_buf, ".") == 0) {
        return bh_op_result_value(0);
    }
    if (path_buf[0] == '/') {
        strncpy(st->cwd, path_buf, sizeof(st->cwd) - 1);
        st->cwd[sizeof(st->cwd) - 1] = '\0';
        return bh_op_result_value(0);
    }
    size_t cur_len = strlen(st->cwd);
    if (cur_len > 1 && st->cwd[cur_len - 1] != '/' && cur_len + 1 < sizeof(st->cwd)) {
        st->cwd[cur_len++] = '/';
        st->cwd[cur_len] = '\0';
    }
    size_t rem = sizeof(st->cwd) - cur_len;
    if (rem > 1) {
        strncpy(&st->cwd[cur_len], path_buf, rem - 1);
        st->cwd[sizeof(st->cwd) - 1] = '\0';
    }
    return bh_op_result_value(0);
}

static bh_operation_result_t linux_sys_access(bh_syscall_ctx_t *ctx) {
    const char *pathname = (const char *)ctx->regs.arg[0];
    if (!pathname) return bh_op_result_value(-LINUX_EFAULT);

    char path_buf[256];
    bh_status_t s = linux_copy_path(path_buf, pathname, sizeof(path_buf));
    if (s != BH_OK) return bh_op_result_value(-LINUX_EFAULT);

    if (strcmp(path_buf, "/") == 0 || strcmp(path_buf, "/bin") == 0 ||
        strcmp(path_buf, "/dev") == 0 || strcmp(path_buf, "/proc") == 0 ||
        strcmp(path_buf, "/tmp") == 0 || strcmp(path_buf, "/dev/null") == 0 ||
        strcmp(path_buf, "/dev/zero") == 0 || strcmp(path_buf, "/dev/urandom") == 0 ||
        strcmp(path_buf, "/dev/tty") == 0 || strcmp(path_buf, "/bin/sh") == 0 ||
        strncmp(path_buf, "/proc/", 6) == 0) {
        return bh_op_result_value(0);
    }

    return bh_op_result_value(-LINUX_ENOENT);
}

static bh_operation_result_t linux_sys_faccessat(bh_syscall_ctx_t *ctx) {
    ctx->regs.arg[0] = ctx->regs.arg[1];
    return linux_sys_access(ctx);
}

static int fill_linux_stat(struct linux_stat *st_buf, uint32_t mode, int64_t size, uint64_t rdev) {
    memset(st_buf, 0, sizeof(*st_buf));
    st_buf->st_dev = 1;
    st_buf->st_ino = 100;
    st_buf->st_nlink = 1;
    st_buf->st_mode = mode;
    st_buf->st_uid = 0;
    st_buf->st_gid = 0;
    st_buf->st_rdev = rdev;
    st_buf->st_size = size;
    st_buf->st_blksize = 4096;
    st_buf->st_blocks = (size + 511) / 512;
    st_buf->st_atime = 1700000000;
    st_buf->st_mtime = 1700000000;
    st_buf->st_ctime = 1700000000;
    return 0;
}

/* 0, or a negative error number */
static long linux_stat_fd(const bh_syscall_ctx_t *ctx, int fd, struct linux_stat *out) {
    if (fd < 0 || fd >= LINUX_MAX_FDS) return -LINUX_EBADF;
    linux_process_state_t *st = linux_get_or_create_process_state(ctx->process);
    if (!st || st->fd_table[fd].type == LINUX_FD_TYPE_NONE) return -LINUX_EBADF;

    switch (st->fd_table[fd].type) {
        case LINUX_FD_TYPE_CONSOLE:
            fill_linux_stat(out, LINUX_S_IFCHR | 0620, 0, 0x0501);
            break;
        case LINUX_FD_TYPE_DEV_NULL:
            fill_linux_stat(out, LINUX_S_IFCHR | 0666, 0, 0x0103);
            break;
        case LINUX_FD_TYPE_DEV_ZERO:
            fill_linux_stat(out, LINUX_S_IFCHR | 0666, 0, 0x0105);
            break;
        case LINUX_FD_TYPE_DEV_URANDOM:
            fill_linux_stat(out, LINUX_S_IFCHR | 0666, 0, 0x0109);
            break;
        case LINUX_FD_TYPE_PIPE_READ:
        case LINUX_FD_TYPE_PIPE_WRITE:
            fill_linux_stat(out, LINUX_S_IFIFO | 0600, 0, 0);
            break;
        case LINUX_FD_TYPE_PROC: {
            linux_procfs_file_t *pf = (linux_procfs_file_t *)st->fd_table[fd].priv_data;
            fill_linux_stat(out, LINUX_S_IFREG | (pf && pf->write ? 0644 : 0444), pf ? (int64_t)pf->size : 0, 0);
            break;
        }
        default:
            fill_linux_stat(out, LINUX_S_IFREG | 0644, 0, 0);
            break;
    }

    return 0;
}

static long linux_stat_path(const char *pathname, struct linux_stat *out) {
    char path_buf[256];
    if (!pathname || linux_copy_path(path_buf, pathname, sizeof(path_buf)) != BH_OK)
        return -LINUX_EFAULT;

    if (strcmp(path_buf, "/") == 0 || strcmp(path_buf, "/bin") == 0 ||
        strcmp(path_buf, "/dev") == 0 || strcmp(path_buf, "/proc") == 0 ||
        strcmp(path_buf, "/tmp") == 0) {
        fill_linux_stat(out, LINUX_S_IFDIR | 0755, 4096, 0);
    } else if (strcmp(path_buf, "/dev/null") == 0) {
        fill_linux_stat(out, LINUX_S_IFCHR | 0666, 0, 0x0103);
    } else if (strcmp(path_buf, "/dev/zero") == 0) {
        fill_linux_stat(out, LINUX_S_IFCHR | 0666, 0, 0x0105);
    } else if (strcmp(path_buf, "/dev/urandom") == 0) {
        fill_linux_stat(out, LINUX_S_IFCHR | 0666, 0, 0x0109);
    } else if (strcmp(path_buf, "/dev/tty") == 0 || strcmp(path_buf, "/dev/console") == 0) {
        fill_linux_stat(out, LINUX_S_IFCHR | 0620, 0, 0x0501);
    } else if (strncmp(path_buf, "/proc/", 6) == 0) {
        fill_linux_stat(out, LINUX_S_IFREG | 0444, 256, 0);
    } else if (strcmp(path_buf, "/bin/sh") == 0) {
        fill_linux_stat(out, LINUX_S_IFREG | 0755, 65536, 0);
    } else {
        return -LINUX_ENOENT;
    }
    return 0;
}

static bh_operation_result_t linux_give_stat(long failed, const struct linux_stat *st, uintptr_t buffer) {
    if (failed != 0) return bh_op_result_value(failed);
    const bh_status_t copied = bh_copy_to_user((void *)buffer, st, sizeof(*st));
    return bh_op_result_value(copied == BH_OK ? 0 : -LINUX_EFAULT);
}

static bh_operation_result_t linux_sys_fstat(bh_syscall_ctx_t *ctx) {
    struct linux_stat st;
    const long failed = linux_stat_fd(ctx, (int)ctx->regs.arg[0], &st);
    return linux_give_stat(failed, &st, ctx->regs.arg[1]);
}

static bh_operation_result_t linux_sys_stat(bh_syscall_ctx_t *ctx) {
    struct linux_stat st;
    const long failed = linux_stat_path((const char *)ctx->regs.arg[0], &st);
    return linux_give_stat(failed, &st, ctx->regs.arg[1]);
}

static bh_operation_result_t linux_sys_lstat(bh_syscall_ctx_t *ctx) {
    return linux_sys_stat(ctx);
}

/* An empty path means the file that fd names, if the flags allow it */
static long linux_stat_at(const bh_syscall_ctx_t *ctx, int fd, uintptr_t path, uint32_t flags,
                          struct linux_stat *out) {
    if ((flags & LINUX_AT_EMPTY_PATH) != 0U) {
        char first = 0;
        if (bh_copy_from_user(&first, (const void *)path, 1U) != BH_OK) return -LINUX_EFAULT;
        if (first == 0) return linux_stat_fd(ctx, fd, out);
    }
    return linux_stat_path((const char *)path, out);
}

static bh_operation_result_t linux_sys_newfstatat(bh_syscall_ctx_t *ctx) {
    struct linux_stat st;
    const long failed = linux_stat_at(ctx, (int)ctx->regs.arg[0], ctx->regs.arg[1],
                                      (uint32_t)ctx->regs.arg[3], &st);
    return linux_give_stat(failed, &st, ctx->regs.arg[2]);
}

static struct linux_statx_time linux_statx_time(int64_t seconds) {
    return (struct linux_statx_time){ .tv_sec = seconds };
}

static bh_operation_result_t linux_sys_statx(bh_syscall_ctx_t *ctx) {
    struct linux_stat st;
    const long failed = linux_stat_at(ctx, (int)ctx->regs.arg[0], ctx->regs.arg[1],
                                      (uint32_t)ctx->regs.arg[2], &st);
    if (failed != 0) return bh_op_result_value(failed);
    const struct linux_statx stx = {
        .stx_mask = LINUX_STATX_BASIC_STATS,
        .stx_blksize = (uint32_t)st.st_blksize,
        .stx_nlink = (uint32_t)st.st_nlink,
        .stx_uid = st.st_uid,
        .stx_gid = st.st_gid,
        .stx_mode = (uint16_t)st.st_mode,
        .stx_ino = st.st_ino,
        .stx_size = (uint64_t)st.st_size,
        .stx_blocks = (uint64_t)st.st_blocks,
        .stx_atime = linux_statx_time(st.st_atime),
        .stx_ctime = linux_statx_time(st.st_ctime),
        .stx_mtime = linux_statx_time(st.st_mtime),
        .stx_rdev_major = (uint32_t)(st.st_rdev >> 8),
        .stx_rdev_minor = (uint32_t)(st.st_rdev & 0xFFU),
        .stx_dev_minor = (uint32_t)st.st_dev,
    };
    if (bh_copy_to_user((void *)ctx->regs.arg[4], &stx, sizeof(stx)) != BH_OK)
        return bh_op_result_value(-LINUX_EFAULT);
    return bh_op_result_value(0);
}

static bh_operation_result_t linux_sys_readlink(bh_syscall_ctx_t *ctx) {
    const char *pathname = (const char *)ctx->regs.arg[0];
    char *buf = (char *)ctx->regs.arg[1];
    size_t bufsiz = (size_t)ctx->regs.arg[2];

    if (!pathname || !buf || bufsiz == 0) return bh_op_result_value(-LINUX_EINVAL);

    char path_buf[256];
    bh_status_t s = linux_copy_path(path_buf, pathname, sizeof(path_buf));
    if (s != BH_OK) return bh_op_result_value(-LINUX_EFAULT);

    /* Programs do not come from files yet, so there is no name to give */
    if (strcmp(path_buf, "/proc/self/exe") == 0) return bh_op_result_value(-LINUX_ENOENT);

    return bh_op_result_value(-LINUX_EINVAL);
}

static bh_operation_result_t linux_sys_readlinkat(bh_syscall_ctx_t *ctx) {
    ctx->regs.arg[0] = ctx->regs.arg[1];
    ctx->regs.arg[1] = ctx->regs.arg[2];
    ctx->regs.arg[2] = ctx->regs.arg[3];
    return linux_sys_readlink(ctx);
}

static bh_operation_result_t linux_sys_fork(bh_syscall_ctx_t *ctx) {
    ctx->regs.arg[0] = 17; // SIGCHLD
    ctx->regs.arg[1] = 0;
    return linux_sys_clone(ctx);
}

/* The caller goes on before the child ends. A program cannot tell, except by writing to memory
 * in the child, which vfork() does not allow. */
static bh_operation_result_t linux_sys_vfork(bh_syscall_ctx_t *ctx) {
    return linux_sys_fork(ctx);
}

static bh_operation_result_t linux_sys_socketpair(bh_syscall_ctx_t *ctx) {
    int *sv = (int *)ctx->regs.arg[3];
    ctx->regs.arg[0] = (uintptr_t)sv;
    ctx->regs.arg[1] = 0;
    return linux_sys_pipe2(ctx);
}

static const bh_syscall_meta_t linux_syscall_table_x86_64[] = {
    [LINUX_X86_64_SYS_READ]             = { .nr = LINUX_X86_64_SYS_READ, .name = "read", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_read },
    [LINUX_X86_64_SYS_WRITE]            = { .nr = LINUX_X86_64_SYS_WRITE, .name = "write", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_write },
    [LINUX_X86_64_SYS_WRITEV]           = { .nr = LINUX_X86_64_SYS_WRITEV, .name = "writev", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_writev },
    [LINUX_X86_64_SYS_OPEN]             = { .nr = LINUX_X86_64_SYS_OPEN, .name = "open", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_open },
    [LINUX_X86_64_SYS_CLOSE]            = { .nr = LINUX_X86_64_SYS_CLOSE, .name = "close", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_close },
    [LINUX_X86_64_SYS_STAT]             = { .nr = LINUX_X86_64_SYS_STAT, .name = "stat", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_stat },
    [LINUX_X86_64_SYS_FSTAT]            = { .nr = LINUX_X86_64_SYS_FSTAT, .name = "fstat", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_fstat },
    [LINUX_X86_64_SYS_LSTAT]            = { .nr = LINUX_X86_64_SYS_LSTAT, .name = "lstat", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_lstat },
    [LINUX_X86_64_SYS_POLL]             = { .nr = LINUX_X86_64_SYS_POLL, .name = "poll", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_poll },
    [LINUX_X86_64_SYS_MMAP]             = { .nr = LINUX_X86_64_SYS_MMAP, .name = "mmap", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 6, .handler = linux_sys_mmap },
    [LINUX_X86_64_SYS_MADVISE]          = { .nr = LINUX_X86_64_SYS_MADVISE, .name = "madvise", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 3, .handler = linux_sys_madvise },
    [LINUX_X86_64_SYS_MPROTECT]         = { .nr = LINUX_X86_64_SYS_MPROTECT, .name = "mprotect", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 3, .handler = linux_sys_mprotect },
    [LINUX_X86_64_SYS_MUNMAP]           = { .nr = LINUX_X86_64_SYS_MUNMAP, .name = "munmap", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 2, .handler = linux_sys_munmap },
    [LINUX_X86_64_SYS_BRK]              = { .nr = LINUX_X86_64_SYS_BRK, .name = "brk", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 1, .handler = linux_sys_brk },
    [LINUX_X86_64_SYS_RT_SIGACTION]     = { .nr = LINUX_X86_64_SYS_RT_SIGACTION, .name = "rt_sigaction", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .handler = linux_sys_rt_sigaction },
    [LINUX_X86_64_SYS_RT_SIGPROCMASK]   = { .nr = LINUX_X86_64_SYS_RT_SIGPROCMASK, .name = "rt_sigprocmask", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .handler = linux_sys_rt_sigprocmask },
    [LINUX_X86_64_SYS_RT_SIGRETURN]     = { .nr = LINUX_X86_64_SYS_RT_SIGRETURN, .name = "rt_sigreturn", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .handler = linux_sys_rt_sigreturn },
    [LINUX_X86_64_SYS_PAUSE] = { .nr = LINUX_X86_64_SYS_PAUSE, .name = "pause", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_pause },
    [LINUX_X86_64_SYS_KILL] = { .nr = LINUX_X86_64_SYS_KILL, .name = "kill", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .handler = linux_sys_kill },
    [LINUX_X86_64_SYS_SETPGID] = { .nr = LINUX_X86_64_SYS_SETPGID, .name = "setpgid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .handler = linux_sys_setpgid },
    [LINUX_X86_64_SYS_GETPGID] = { .nr = LINUX_X86_64_SYS_GETPGID, .name = "getpgid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_getpgid },
    [LINUX_X86_64_SYS_GETSID] = { .nr = LINUX_X86_64_SYS_GETSID, .name = "getsid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_getsid },
    [LINUX_X86_64_SYS_SETSID] = { .nr = LINUX_X86_64_SYS_SETSID, .name = "setsid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .handler = linux_sys_setsid },
    [LINUX_X86_64_SYS_GETPGRP] = { .nr = LINUX_X86_64_SYS_GETPGRP, .name = "getpgrp", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .handler = linux_sys_getpgrp },
    [LINUX_X86_64_SYS_RT_SIGPENDING] = { .nr = LINUX_X86_64_SYS_RT_SIGPENDING, .name = "rt_sigpending", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_rt_sigpending },
    [LINUX_X86_64_SYS_RT_SIGTIMEDWAIT] = { .nr = LINUX_X86_64_SYS_RT_SIGTIMEDWAIT, .name = "rt_sigtimedwait", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_rt_sigtimedwait },
    [LINUX_X86_64_SYS_RT_SIGQUEUEINFO] = { .nr = LINUX_X86_64_SYS_RT_SIGQUEUEINFO, .name = "rt_sigqueueinfo", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 3, .flags = BH_SYSCALL_F_USER_READ, .handler = linux_sys_rt_sigqueueinfo },
    [LINUX_X86_64_SYS_RT_SIGSUSPEND] = { .nr = LINUX_X86_64_SYS_RT_SIGSUSPEND, .name = "rt_sigsuspend", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_rt_sigsuspend },
    [LINUX_X86_64_SYS_SIGALTSTACK] = { .nr = LINUX_X86_64_SYS_SIGALTSTACK, .name = "sigaltstack", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_sigaltstack },
    [LINUX_X86_64_SYS_TKILL] = { .nr = LINUX_X86_64_SYS_TKILL, .name = "tkill", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .handler = linux_sys_tkill },
    [LINUX_X86_64_SYS_TGKILL] = { .nr = LINUX_X86_64_SYS_TGKILL, .name = "tgkill", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 3, .handler = linux_sys_tgkill },
    [LINUX_X86_64_SYS_IOCTL]            = { .nr = LINUX_X86_64_SYS_IOCTL, .name = "ioctl", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_ioctl },
    [LINUX_X86_64_SYS_ACCESS]           = { .nr = LINUX_X86_64_SYS_ACCESS, .name = "access", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_access },
    [LINUX_X86_64_SYS_PIPE]             = { .nr = LINUX_X86_64_SYS_PIPE, .name = "pipe", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_pipe },
    [LINUX_X86_64_SYS_DUP]              = { .nr = LINUX_X86_64_SYS_DUP, .name = "dup", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_dup },
    [LINUX_X86_64_SYS_DUP2]             = { .nr = LINUX_X86_64_SYS_DUP2, .name = "dup2", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_dup2 },
    [LINUX_X86_64_SYS_GETPID]           = { .nr = LINUX_X86_64_SYS_GETPID, .name = "getpid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_getpid },
    [LINUX_X86_64_SYS_GETPPID]          = { .nr = LINUX_X86_64_SYS_GETPPID, .name = "getppid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_getppid },
    [LINUX_X86_64_SYS_SOCKETPAIR]       = { .nr = LINUX_X86_64_SYS_SOCKETPAIR, .name = "socketpair", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_socketpair },
    [LINUX_X86_64_SYS_CLONE]            = { .nr = LINUX_X86_64_SYS_CLONE, .name = "clone", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 5, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_clone },
    [LINUX_X86_64_SYS_FORK]             = { .nr = LINUX_X86_64_SYS_FORK, .name = "fork", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_fork },
    [LINUX_X86_64_SYS_VFORK]            = { .nr = LINUX_X86_64_SYS_VFORK, .name = "vfork", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_vfork },
    [LINUX_X86_64_SYS_EXECVE]           = { .nr = LINUX_X86_64_SYS_EXECVE, .name = "execve", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_execve },
    [LINUX_X86_64_SYS_EXIT]             = { .nr = LINUX_X86_64_SYS_EXIT, .name = "exit", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_exit },
    [LINUX_X86_64_SYS_WAIT4]            = { .nr = LINUX_X86_64_SYS_WAIT4, .name = "wait4", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_wait4 },
    [LINUX_X86_64_SYS_UNAME]            = { .nr = LINUX_X86_64_SYS_UNAME, .name = "uname", .class_id = BH_SYS_CLASS_SYSTEM, .arg_count = 1, .handler = linux_sys_uname },
    [LINUX_X86_64_SYS_FCNTL]            = { .nr = LINUX_X86_64_SYS_FCNTL, .name = "fcntl", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_fcntl },
    [LINUX_X86_64_SYS_GETCWD]           = { .nr = LINUX_X86_64_SYS_GETCWD, .name = "getcwd", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_getcwd },
    [LINUX_X86_64_SYS_CHDIR]            = { .nr = LINUX_X86_64_SYS_CHDIR, .name = "chdir", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_USER_READ, .handler = linux_sys_chdir },
    [LINUX_X86_64_SYS_READLINK]         = { .nr = LINUX_X86_64_SYS_READLINK, .name = "readlink", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_readlink },
    [LINUX_X86_64_SYS_ARCH_PRCTL]       = { .nr = LINUX_X86_64_SYS_ARCH_PRCTL, .name = "arch_prctl", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .handler = linux_sys_arch_prctl },
    [LINUX_X86_64_SYS_GETTID]           = { .nr = LINUX_X86_64_SYS_GETTID, .name = "gettid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_gettid },
    [LINUX_X86_64_SYS_FUTEX]            = { .nr = LINUX_X86_64_SYS_FUTEX, .name = "futex", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 6, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_futex },
    [LINUX_X86_64_SYS_SCHED_YIELD]      = { .nr = LINUX_X86_64_SYS_SCHED_YIELD, .name = "sched_yield", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_sched_yield },
    [LINUX_X86_64_SYS_SCHED_GETAFFINITY] = { .nr = LINUX_X86_64_SYS_SCHED_GETAFFINITY, .name = "sched_getaffinity", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 3, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_sched_getaffinity },
    [LINUX_X86_64_SYS_SCHED_SETPARAM] = { .nr = LINUX_X86_64_SYS_SCHED_SETPARAM, .name = "sched_setparam", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_sched_setparam },
    [LINUX_X86_64_SYS_SCHED_GETPARAM] = { .nr = LINUX_X86_64_SYS_SCHED_GETPARAM, .name = "sched_getparam", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_sched_getparam },
    [LINUX_X86_64_SYS_SCHED_SETSCHEDULER] = { .nr = LINUX_X86_64_SYS_SCHED_SETSCHEDULER, .name = "sched_setscheduler", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_sched_setscheduler },
    [LINUX_X86_64_SYS_SCHED_GETSCHEDULER] = { .nr = LINUX_X86_64_SYS_SCHED_GETSCHEDULER, .name = "sched_getscheduler", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_sched_getscheduler },
    [LINUX_X86_64_SYS_SCHED_GET_PRIORITY_MAX] = { .nr = LINUX_X86_64_SYS_SCHED_GET_PRIORITY_MAX, .name = "sched_get_priority_max", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_sched_get_priority_max },
    [LINUX_X86_64_SYS_SCHED_GET_PRIORITY_MIN] = { .nr = LINUX_X86_64_SYS_SCHED_GET_PRIORITY_MIN, .name = "sched_get_priority_min", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_sched_get_priority_min },
    [LINUX_X86_64_SYS_NANOSLEEP]        = { .nr = LINUX_X86_64_SYS_NANOSLEEP, .name = "nanosleep", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_nanosleep },
    [LINUX_X86_64_SYS_CLOCK_NANOSLEEP]  = { .nr = LINUX_X86_64_SYS_CLOCK_NANOSLEEP, .name = "clock_nanosleep", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_clock_nanosleep },
    [LINUX_X86_64_SYS_EPOLL_CREATE]     = { .nr = LINUX_X86_64_SYS_EPOLL_CREATE, .name = "epoll_create", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_epoll_create },
    [LINUX_X86_64_SYS_SET_TID_ADDRESS]  = { .nr = LINUX_X86_64_SYS_SET_TID_ADDRESS, .name = "set_tid_address", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_set_tid_address },
    [LINUX_X86_64_SYS_CLOCK_GETTIME]    = { .nr = LINUX_X86_64_SYS_CLOCK_GETTIME, .name = "clock_gettime", .class_id = BH_SYS_CLASS_SYSTEM, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_clock_gettime },
    [LINUX_X86_64_SYS_EXIT_GROUP]       = { .nr = LINUX_X86_64_SYS_EXIT_GROUP, .name = "exit_group", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_exit_group },
    [LINUX_X86_64_SYS_EPOLL_WAIT]       = { .nr = LINUX_X86_64_SYS_EPOLL_WAIT, .name = "epoll_wait", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_epoll_wait },
    [LINUX_X86_64_SYS_EPOLL_CTL]        = { .nr = LINUX_X86_64_SYS_EPOLL_CTL, .name = "epoll_ctl", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_USER_READ, .handler = linux_sys_epoll_ctl },
    [LINUX_X86_64_SYS_OPENAT]           = { .nr = LINUX_X86_64_SYS_OPENAT, .name = "openat", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_openat },
    [LINUX_X86_64_SYS_NEWFSTATAT]       = { .nr = LINUX_X86_64_SYS_NEWFSTATAT, .name = "newfstatat", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_newfstatat },
    [LINUX_X86_64_SYS_READLINKAT]       = { .nr = LINUX_X86_64_SYS_READLINKAT, .name = "readlinkat", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_readlinkat },
    [LINUX_X86_64_SYS_FACCESSAT]        = { .nr = LINUX_X86_64_SYS_FACCESSAT, .name = "faccessat", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_faccessat },
    [LINUX_X86_64_SYS_PPOLL]            = { .nr = LINUX_X86_64_SYS_PPOLL, .name = "ppoll", .class_id = BH_SYS_CLASS_IO, .arg_count = 5, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_ppoll },
    [LINUX_X86_64_SYS_EPOLL_PWAIT]      = { .nr = LINUX_X86_64_SYS_EPOLL_PWAIT, .name = "epoll_pwait", .class_id = BH_SYS_CLASS_IO, .arg_count = 5, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_epoll_pwait },
    [LINUX_X86_64_SYS_TIMERFD_CREATE]   = { .nr = LINUX_X86_64_SYS_TIMERFD_CREATE, .name = "timerfd_create", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_timerfd_create },
    [LINUX_X86_64_SYS_EVENTFD]          = { .nr = LINUX_X86_64_SYS_EVENTFD, .name = "eventfd", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_eventfd },
    [LINUX_X86_64_SYS_TIMERFD_SETTIME]  = { .nr = LINUX_X86_64_SYS_TIMERFD_SETTIME, .name = "timerfd_settime", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_timerfd_settime },
    [LINUX_X86_64_SYS_TIMERFD_GETTIME]  = { .nr = LINUX_X86_64_SYS_TIMERFD_GETTIME, .name = "timerfd_gettime", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_timerfd_gettime },
    [LINUX_X86_64_SYS_EVENTFD2]         = { .nr = LINUX_X86_64_SYS_EVENTFD2, .name = "eventfd2", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_eventfd2 },
    [LINUX_X86_64_SYS_EPOLL_CREATE1]    = { .nr = LINUX_X86_64_SYS_EPOLL_CREATE1, .name = "epoll_create1", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_epoll_create1 },
    [LINUX_X86_64_SYS_DUP3]             = { .nr = LINUX_X86_64_SYS_DUP3, .name = "dup3", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_dup3 },
    [LINUX_X86_64_SYS_PIPE2]            = { .nr = LINUX_X86_64_SYS_PIPE2, .name = "pipe2", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_pipe2 },
    [LINUX_X86_64_SYS_PRLIMIT64]        = { .nr = LINUX_X86_64_SYS_PRLIMIT64, .name = "prlimit64", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .handler = linux_sys_prlimit64 },
    [LINUX_X86_64_SYS_GETRANDOM]        = { .nr = LINUX_X86_64_SYS_GETRANDOM, .name = "getrandom", .class_id = BH_SYS_CLASS_SYSTEM, .arg_count = 3, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_getrandom },
    [LINUX_X86_64_SYS_STATX]            = { .nr = LINUX_X86_64_SYS_STATX, .name = "statx", .class_id = BH_SYS_CLASS_IO, .arg_count = 5, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_statx },
};

#if defined(__riscv) || defined(__arm__)
/* Memory becomes code only in mprotect(), because it is never writable at the same time. That
 * already publishes what was written, to all CPUs. */
static bh_operation_result_t linux_sys_code_is_published(bh_syscall_ctx_t *ctx) {
    (void)ctx;
    return bh_op_result_value(0);
}
#endif

static const bh_syscall_meta_t linux_syscall_table_generic[350] = {
    [LINUX_GENERIC_SYS_EVENTFD2]        = { .nr = LINUX_GENERIC_SYS_EVENTFD2, .name = "eventfd2", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_eventfd2 },
    [LINUX_GENERIC_SYS_EPOLL_CREATE1]   = { .nr = LINUX_GENERIC_SYS_EPOLL_CREATE1, .name = "epoll_create1", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_epoll_create1 },
    [LINUX_GENERIC_SYS_EPOLL_CTL]       = { .nr = LINUX_GENERIC_SYS_EPOLL_CTL, .name = "epoll_ctl", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_USER_READ, .handler = linux_sys_epoll_ctl },
    [LINUX_GENERIC_SYS_EPOLL_PWAIT]     = { .nr = LINUX_GENERIC_SYS_EPOLL_PWAIT, .name = "epoll_pwait", .class_id = BH_SYS_CLASS_IO, .arg_count = 5, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_epoll_pwait },
    [LINUX_GENERIC_SYS_DUP]             = { .nr = LINUX_GENERIC_SYS_DUP, .name = "dup", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_dup },
    [LINUX_GENERIC_SYS_DUP3]            = { .nr = LINUX_GENERIC_SYS_DUP3, .name = "dup3", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_dup3 },
    [LINUX_GENERIC_SYS_FCNTL]           = { .nr = LINUX_GENERIC_SYS_FCNTL, .name = "fcntl", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_fcntl },
    [LINUX_GENERIC_SYS_IOCTL]           = { .nr = LINUX_GENERIC_SYS_IOCTL, .name = "ioctl", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_ioctl },
    [LINUX_GENERIC_SYS_FACCESSAT]       = { .nr = LINUX_GENERIC_SYS_FACCESSAT, .name = "faccessat", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_faccessat },
    [LINUX_GENERIC_SYS_CHDIR]           = { .nr = LINUX_GENERIC_SYS_CHDIR, .name = "chdir", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_USER_READ, .handler = linux_sys_chdir },
    [LINUX_GENERIC_SYS_OPENAT]          = { .nr = LINUX_GENERIC_SYS_OPENAT, .name = "openat", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_openat },
    [LINUX_GENERIC_SYS_CLOSE]           = { .nr = LINUX_GENERIC_SYS_CLOSE, .name = "close", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_close },
    [LINUX_GENERIC_SYS_PIPE2]           = { .nr = LINUX_GENERIC_SYS_PIPE2, .name = "pipe2", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_pipe2 },
    [LINUX_GENERIC_SYS_READ]            = { .nr = LINUX_GENERIC_SYS_READ, .name = "read", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_read },
    [LINUX_GENERIC_SYS_WRITE]           = { .nr = LINUX_GENERIC_SYS_WRITE, .name = "write", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_write },
    [LINUX_GENERIC_SYS_WRITEV]          = { .nr = LINUX_GENERIC_SYS_WRITEV, .name = "writev", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_writev },
    [LINUX_GENERIC_SYS_PPOLL]           = { .nr = LINUX_GENERIC_SYS_PPOLL, .name = "ppoll", .class_id = BH_SYS_CLASS_IO, .arg_count = 5, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_ppoll },
    [LINUX_GENERIC_SYS_READLINKAT]      = { .nr = LINUX_GENERIC_SYS_READLINKAT, .name = "readlinkat", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_readlinkat },
    [LINUX_GENERIC_SYS_NEWFSTATAT]      = { .nr = LINUX_GENERIC_SYS_NEWFSTATAT, .name = "newfstatat", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_newfstatat },
    [LINUX_GENERIC_SYS_FSTAT]           = { .nr = LINUX_GENERIC_SYS_FSTAT, .name = "fstat", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_fstat },
    [LINUX_GENERIC_SYS_TIMERFD_CREATE]  = { .nr = LINUX_GENERIC_SYS_TIMERFD_CREATE, .name = "timerfd_create", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_timerfd_create },
    [LINUX_GENERIC_SYS_TIMERFD_SETTIME] = { .nr = LINUX_GENERIC_SYS_TIMERFD_SETTIME, .name = "timerfd_settime", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_timerfd_settime },
    [LINUX_GENERIC_SYS_TIMERFD_GETTIME] = { .nr = LINUX_GENERIC_SYS_TIMERFD_GETTIME, .name = "timerfd_gettime", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_timerfd_gettime },
    [LINUX_GENERIC_SYS_EXIT]            = { .nr = LINUX_GENERIC_SYS_EXIT, .name = "exit", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_exit },
    [LINUX_GENERIC_SYS_EXIT_GROUP]      = { .nr = LINUX_GENERIC_SYS_EXIT_GROUP, .name = "exit_group", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_exit_group },
    [LINUX_GENERIC_SYS_SET_TID_ADDRESS] = { .nr = LINUX_GENERIC_SYS_SET_TID_ADDRESS, .name = "set_tid_address", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_set_tid_address },
    [LINUX_GENERIC_SYS_FUTEX]           = { .nr = LINUX_GENERIC_SYS_FUTEX, .name = "futex", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 6, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_futex },
    [LINUX_GENERIC_SYS_SCHED_YIELD]     = { .nr = LINUX_GENERIC_SYS_SCHED_YIELD, .name = "sched_yield", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_sched_yield },
    [LINUX_GENERIC_SYS_SCHED_GETAFFINITY] = { .nr = LINUX_GENERIC_SYS_SCHED_GETAFFINITY, .name = "sched_getaffinity", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 3, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_sched_getaffinity },
    [LINUX_GENERIC_SYS_SCHED_SETPARAM] = { .nr = LINUX_GENERIC_SYS_SCHED_SETPARAM, .name = "sched_setparam", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_sched_setparam },
    [LINUX_GENERIC_SYS_SCHED_GETPARAM] = { .nr = LINUX_GENERIC_SYS_SCHED_GETPARAM, .name = "sched_getparam", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_sched_getparam },
    [LINUX_GENERIC_SYS_SCHED_SETSCHEDULER] = { .nr = LINUX_GENERIC_SYS_SCHED_SETSCHEDULER, .name = "sched_setscheduler", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_sched_setscheduler },
    [LINUX_GENERIC_SYS_SCHED_GETSCHEDULER] = { .nr = LINUX_GENERIC_SYS_SCHED_GETSCHEDULER, .name = "sched_getscheduler", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_sched_getscheduler },
    [LINUX_GENERIC_SYS_SCHED_GET_PRIORITY_MAX] = { .nr = LINUX_GENERIC_SYS_SCHED_GET_PRIORITY_MAX, .name = "sched_get_priority_max", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_sched_get_priority_max },
    [LINUX_GENERIC_SYS_SCHED_GET_PRIORITY_MIN] = { .nr = LINUX_GENERIC_SYS_SCHED_GET_PRIORITY_MIN, .name = "sched_get_priority_min", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_sched_get_priority_min },
    [LINUX_GENERIC_SYS_NANOSLEEP]       = { .nr = LINUX_GENERIC_SYS_NANOSLEEP, .name = "nanosleep", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_nanosleep },
    [LINUX_GENERIC_SYS_CLOCK_NANOSLEEP] = { .nr = LINUX_GENERIC_SYS_CLOCK_NANOSLEEP, .name = "clock_nanosleep", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_clock_nanosleep },
    [LINUX_GENERIC_SYS_CLOCK_GETTIME]   = { .nr = LINUX_GENERIC_SYS_CLOCK_GETTIME, .name = "clock_gettime", .class_id = BH_SYS_CLASS_SYSTEM, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_clock_gettime },
    [LINUX_GENERIC_SYS_RT_SIGACTION]    = { .nr = LINUX_GENERIC_SYS_RT_SIGACTION, .name = "rt_sigaction", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .handler = linux_sys_rt_sigaction },
    [LINUX_GENERIC_SYS_RT_SIGPROCMASK]  = { .nr = LINUX_GENERIC_SYS_RT_SIGPROCMASK, .name = "rt_sigprocmask", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .handler = linux_sys_rt_sigprocmask },
    [LINUX_GENERIC_SYS_RT_SIGRETURN]    = { .nr = LINUX_GENERIC_SYS_RT_SIGRETURN, .name = "rt_sigreturn", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .handler = linux_sys_rt_sigreturn },
    [LINUX_GENERIC_SYS_KILL] = { .nr = LINUX_GENERIC_SYS_KILL, .name = "kill", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .handler = linux_sys_kill },
    [LINUX_GENERIC_SYS_SETPGID] = { .nr = LINUX_GENERIC_SYS_SETPGID, .name = "setpgid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .handler = linux_sys_setpgid },
    [LINUX_GENERIC_SYS_GETPGID] = { .nr = LINUX_GENERIC_SYS_GETPGID, .name = "getpgid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_getpgid },
    [LINUX_GENERIC_SYS_GETSID] = { .nr = LINUX_GENERIC_SYS_GETSID, .name = "getsid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_getsid },
    [LINUX_GENERIC_SYS_SETSID] = { .nr = LINUX_GENERIC_SYS_SETSID, .name = "setsid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .handler = linux_sys_setsid },
    [LINUX_GENERIC_SYS_TKILL] = { .nr = LINUX_GENERIC_SYS_TKILL, .name = "tkill", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .handler = linux_sys_tkill },
    [LINUX_GENERIC_SYS_TGKILL] = { .nr = LINUX_GENERIC_SYS_TGKILL, .name = "tgkill", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 3, .handler = linux_sys_tgkill },
    [LINUX_GENERIC_SYS_SIGALTSTACK] = { .nr = LINUX_GENERIC_SYS_SIGALTSTACK, .name = "sigaltstack", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_sigaltstack },
    [LINUX_GENERIC_SYS_RT_SIGSUSPEND] = { .nr = LINUX_GENERIC_SYS_RT_SIGSUSPEND, .name = "rt_sigsuspend", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_rt_sigsuspend },
    [LINUX_GENERIC_SYS_RT_SIGPENDING] = { .nr = LINUX_GENERIC_SYS_RT_SIGPENDING, .name = "rt_sigpending", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_rt_sigpending },
    [LINUX_GENERIC_SYS_RT_SIGTIMEDWAIT] = { .nr = LINUX_GENERIC_SYS_RT_SIGTIMEDWAIT, .name = "rt_sigtimedwait", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_rt_sigtimedwait },
    [LINUX_GENERIC_SYS_RT_SIGQUEUEINFO] = { .nr = LINUX_GENERIC_SYS_RT_SIGQUEUEINFO, .name = "rt_sigqueueinfo", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 3, .flags = BH_SYSCALL_F_USER_READ, .handler = linux_sys_rt_sigqueueinfo },
    [LINUX_GENERIC_SYS_UNAME]           = { .nr = LINUX_GENERIC_SYS_UNAME, .name = "uname", .class_id = BH_SYS_CLASS_SYSTEM, .arg_count = 1, .handler = linux_sys_uname },
    [LINUX_GENERIC_SYS_GETPID]          = { .nr = LINUX_GENERIC_SYS_GETPID, .name = "getpid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_getpid },
    [LINUX_GENERIC_SYS_GETPPID]         = { .nr = LINUX_GENERIC_SYS_GETPPID, .name = "getppid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_getppid },
    [LINUX_GENERIC_SYS_GETTID]          = { .nr = LINUX_GENERIC_SYS_GETTID, .name = "gettid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_gettid },
    [LINUX_GENERIC_SYS_SOCKETPAIR]      = { .nr = LINUX_GENERIC_SYS_SOCKETPAIR, .name = "socketpair", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_socketpair },
    [LINUX_GENERIC_SYS_BRK]             = { .nr = LINUX_GENERIC_SYS_BRK, .name = "brk", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 1, .handler = linux_sys_brk },
    [LINUX_GENERIC_SYS_MUNMAP]          = { .nr = LINUX_GENERIC_SYS_MUNMAP, .name = "munmap", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 2, .handler = linux_sys_munmap },
    [LINUX_GENERIC_SYS_CLONE]           = { .nr = LINUX_GENERIC_SYS_CLONE, .name = "clone", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 5, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_clone },
    [LINUX_GENERIC_SYS_EXECVE]          = { .nr = LINUX_GENERIC_SYS_EXECVE, .name = "execve", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_execve },
    [LINUX_GENERIC_SYS_MMAP]            = { .nr = LINUX_GENERIC_SYS_MMAP, .name = "mmap", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 6, .handler = linux_sys_mmap },
    [LINUX_GENERIC_SYS_MADVISE]         = { .nr = LINUX_GENERIC_SYS_MADVISE, .name = "madvise", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 3, .handler = linux_sys_madvise },
    [LINUX_GENERIC_SYS_MPROTECT]        = { .nr = LINUX_GENERIC_SYS_MPROTECT, .name = "mprotect", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 3, .handler = linux_sys_mprotect },
#if defined(__riscv)
    [LINUX_GENERIC_SYS_RISCV_FLUSH_ICACHE] = { .nr = LINUX_GENERIC_SYS_RISCV_FLUSH_ICACHE, .name = "riscv_flush_icache", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 3, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_code_is_published },
#endif
    [LINUX_GENERIC_SYS_WAIT4]           = { .nr = LINUX_GENERIC_SYS_WAIT4, .name = "wait4", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_wait4 },
    [LINUX_GENERIC_SYS_PRLIMIT64]       = { .nr = LINUX_GENERIC_SYS_PRLIMIT64, .name = "prlimit64", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .handler = linux_sys_prlimit64 },
    [LINUX_GENERIC_SYS_GETRANDOM]       = { .nr = LINUX_GENERIC_SYS_GETRANDOM, .name = "getrandom", .class_id = BH_SYS_CLASS_SYSTEM, .arg_count = 3, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_getrandom },
    [LINUX_GENERIC_SYS_STATX]           = { .nr = LINUX_GENERIC_SYS_STATX, .name = "statx", .class_id = BH_SYS_CLASS_IO, .arg_count = 5, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_statx },
};

#if defined(__arm__)
static bh_operation_result_t linux_sys_set_tls(bh_syscall_ctx_t *ctx) {
    return bh_op_result_value(sched_set_thread_pointer(ctx->regs.arg[0]) == K_OK ? 0 : -LINUX_EINVAL);
}

static uint32_t linux_limit32(uint64_t limit) {
    return limit > UINT32_MAX ? UINT32_MAX : (uint32_t)limit;
}

static bh_operation_result_t linux_sys_ugetrlimit(bh_syscall_ctx_t *ctx) {
    const linux_rlimit64_t limit = linux_limit_of(ctx->process, (int)ctx->regs.arg[0]);
    const uint32_t value[2] = { linux_limit32(limit.rlim_cur), linux_limit32(limit.rlim_max) };
    const bh_status_t copied = bh_copy_to_user((void *)ctx->regs.arg[1], value, sizeof(value));
    return bh_op_result_value(copied == BH_OK ? 0 : -LINUX_EFAULT);
}

/* mmap2 counts the offset in the file in 4 KiB, which makes no difference without files. */
static const bh_syscall_meta_t linux_syscall_table_arm32[] = {
    [LINUX_ARM32_SYS_EXIT]              = { .nr = LINUX_ARM32_SYS_EXIT, .name = "exit", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_exit },
    [LINUX_ARM32_SYS_FORK]              = { .nr = LINUX_ARM32_SYS_FORK, .name = "fork", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_fork },
    [LINUX_ARM32_SYS_READ]              = { .nr = LINUX_ARM32_SYS_READ, .name = "read", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_read },
    [LINUX_ARM32_SYS_WRITE]             = { .nr = LINUX_ARM32_SYS_WRITE, .name = "write", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_write },
    [LINUX_ARM32_SYS_OPEN]              = { .nr = LINUX_ARM32_SYS_OPEN, .name = "open", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_open },
    [LINUX_ARM32_SYS_CLOSE]             = { .nr = LINUX_ARM32_SYS_CLOSE, .name = "close", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_close },
    [LINUX_ARM32_SYS_EXECVE]            = { .nr = LINUX_ARM32_SYS_EXECVE, .name = "execve", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_execve },
    [LINUX_ARM32_SYS_CHDIR]             = { .nr = LINUX_ARM32_SYS_CHDIR, .name = "chdir", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_USER_READ, .handler = linux_sys_chdir },
    [LINUX_ARM32_SYS_GETPID]            = { .nr = LINUX_ARM32_SYS_GETPID, .name = "getpid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_getpid },
    [LINUX_ARM32_SYS_GETPPID]           = { .nr = LINUX_ARM32_SYS_GETPPID, .name = "getppid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_getppid },
    [LINUX_ARM32_SYS_ACCESS]            = { .nr = LINUX_ARM32_SYS_ACCESS, .name = "access", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_access },
    [LINUX_ARM32_SYS_DUP]               = { .nr = LINUX_ARM32_SYS_DUP, .name = "dup", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_dup },
    [LINUX_ARM32_SYS_PIPE]              = { .nr = LINUX_ARM32_SYS_PIPE, .name = "pipe", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_pipe },
    [LINUX_ARM32_SYS_BRK]               = { .nr = LINUX_ARM32_SYS_BRK, .name = "brk", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 1, .handler = linux_sys_brk },
    [LINUX_ARM32_SYS_IOCTL]             = { .nr = LINUX_ARM32_SYS_IOCTL, .name = "ioctl", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_ioctl },
    [LINUX_ARM32_SYS_DUP2]              = { .nr = LINUX_ARM32_SYS_DUP2, .name = "dup2", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_dup2 },
    [LINUX_ARM32_SYS_READLINK]          = { .nr = LINUX_ARM32_SYS_READLINK, .name = "readlink", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_readlink },
    [LINUX_ARM32_SYS_MUNMAP]            = { .nr = LINUX_ARM32_SYS_MUNMAP, .name = "munmap", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 2, .handler = linux_sys_munmap },
    [LINUX_ARM32_SYS_WAIT4]             = { .nr = LINUX_ARM32_SYS_WAIT4, .name = "wait4", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_wait4 },
    [LINUX_ARM32_SYS_CLONE]             = { .nr = LINUX_ARM32_SYS_CLONE, .name = "clone", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 5, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_clone },
    [LINUX_ARM32_SYS_UNAME]             = { .nr = LINUX_ARM32_SYS_UNAME, .name = "uname", .class_id = BH_SYS_CLASS_SYSTEM, .arg_count = 1, .handler = linux_sys_uname },
    [LINUX_ARM32_SYS_MADVISE]           = { .nr = LINUX_ARM32_SYS_MADVISE, .name = "madvise", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 3, .handler = linux_sys_madvise },
    [LINUX_ARM32_SYS_MPROTECT]          = { .nr = LINUX_ARM32_SYS_MPROTECT, .name = "mprotect", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 3, .handler = linux_sys_mprotect },
    [LINUX_ARM32_SYS_WRITEV]            = { .nr = LINUX_ARM32_SYS_WRITEV, .name = "writev", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_writev },
    [LINUX_ARM32_SYS_SCHED_YIELD]       = { .nr = LINUX_ARM32_SYS_SCHED_YIELD, .name = "sched_yield", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_sched_yield },
    [LINUX_ARM32_SYS_NANOSLEEP]         = { .nr = LINUX_ARM32_SYS_NANOSLEEP, .name = "nanosleep", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_nanosleep },
    [LINUX_ARM32_SYS_POLL]              = { .nr = LINUX_ARM32_SYS_POLL, .name = "poll", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_poll },
    [LINUX_ARM32_SYS_RT_SIGRETURN]      = { .nr = LINUX_ARM32_SYS_RT_SIGRETURN, .name = "rt_sigreturn", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .handler = linux_sys_rt_sigreturn },
    [LINUX_ARM32_SYS_PAUSE] = { .nr = LINUX_ARM32_SYS_PAUSE, .name = "pause", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_pause },
    [LINUX_ARM32_SYS_KILL] = { .nr = LINUX_ARM32_SYS_KILL, .name = "kill", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .handler = linux_sys_kill },
    [LINUX_ARM32_SYS_SETPGID] = { .nr = LINUX_ARM32_SYS_SETPGID, .name = "setpgid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .handler = linux_sys_setpgid },
    [LINUX_ARM32_SYS_GETPGID] = { .nr = LINUX_ARM32_SYS_GETPGID, .name = "getpgid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_getpgid },
    [LINUX_ARM32_SYS_GETSID] = { .nr = LINUX_ARM32_SYS_GETSID, .name = "getsid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_getsid },
    [LINUX_ARM32_SYS_SETSID] = { .nr = LINUX_ARM32_SYS_SETSID, .name = "setsid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .handler = linux_sys_setsid },
    [LINUX_ARM32_SYS_GETPGRP] = { .nr = LINUX_ARM32_SYS_GETPGRP, .name = "getpgrp", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .handler = linux_sys_getpgrp },
    [LINUX_ARM32_SYS_SIGRETURN] = { .nr = LINUX_ARM32_SYS_SIGRETURN, .name = "sigreturn", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .handler = linux_sys_sigreturn },
    [LINUX_ARM32_SYS_RT_SIGPENDING] = { .nr = LINUX_ARM32_SYS_RT_SIGPENDING, .name = "rt_sigpending", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_rt_sigpending },
    [LINUX_ARM32_SYS_RT_SIGTIMEDWAIT] = { .nr = LINUX_ARM32_SYS_RT_SIGTIMEDWAIT, .name = "rt_sigtimedwait", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_rt_sigtimedwait },
    [LINUX_ARM32_SYS_RT_SIGQUEUEINFO] = { .nr = LINUX_ARM32_SYS_RT_SIGQUEUEINFO, .name = "rt_sigqueueinfo", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 3, .flags = BH_SYSCALL_F_USER_READ, .handler = linux_sys_rt_sigqueueinfo },
    [LINUX_ARM32_SYS_RT_SIGSUSPEND] = { .nr = LINUX_ARM32_SYS_RT_SIGSUSPEND, .name = "rt_sigsuspend", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_rt_sigsuspend },
    [LINUX_ARM32_SYS_SIGALTSTACK] = { .nr = LINUX_ARM32_SYS_SIGALTSTACK, .name = "sigaltstack", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_sigaltstack },
    [LINUX_ARM32_SYS_TKILL] = { .nr = LINUX_ARM32_SYS_TKILL, .name = "tkill", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .handler = linux_sys_tkill },
    [LINUX_ARM32_SYS_TGKILL] = { .nr = LINUX_ARM32_SYS_TGKILL, .name = "tgkill", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 3, .handler = linux_sys_tgkill },
    [LINUX_ARM32_SYS_RT_SIGTIMEDWAIT_TIME64] = { .nr = LINUX_ARM32_SYS_RT_SIGTIMEDWAIT_TIME64, .name = "rt_sigtimedwait_time64", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_rt_sigtimedwait },
    [LINUX_ARM32_SYS_RT_SIGACTION]      = { .nr = LINUX_ARM32_SYS_RT_SIGACTION, .name = "rt_sigaction", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .handler = linux_sys_rt_sigaction },
    [LINUX_ARM32_SYS_RT_SIGPROCMASK]    = { .nr = LINUX_ARM32_SYS_RT_SIGPROCMASK, .name = "rt_sigprocmask", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .handler = linux_sys_rt_sigprocmask },
    [LINUX_ARM32_SYS_GETCWD]            = { .nr = LINUX_ARM32_SYS_GETCWD, .name = "getcwd", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_getcwd },
    [LINUX_ARM32_SYS_VFORK]             = { .nr = LINUX_ARM32_SYS_VFORK, .name = "vfork", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_vfork },
    [LINUX_ARM32_SYS_UGETRLIMIT]        = { .nr = LINUX_ARM32_SYS_UGETRLIMIT, .name = "ugetrlimit", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_ugetrlimit },
    [LINUX_ARM32_SYS_MMAP2]             = { .nr = LINUX_ARM32_SYS_MMAP2, .name = "mmap2", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 6, .handler = linux_sys_mmap },
    [LINUX_ARM32_SYS_STAT64]            = { .nr = LINUX_ARM32_SYS_STAT64, .name = "stat64", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_stat },
    [LINUX_ARM32_SYS_LSTAT64]           = { .nr = LINUX_ARM32_SYS_LSTAT64, .name = "lstat64", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_lstat },
    [LINUX_ARM32_SYS_FSTAT64]           = { .nr = LINUX_ARM32_SYS_FSTAT64, .name = "fstat64", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_fstat },
    [LINUX_ARM32_SYS_FCNTL64]           = { .nr = LINUX_ARM32_SYS_FCNTL64, .name = "fcntl64", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_fcntl },
    [LINUX_ARM32_SYS_GETTID]            = { .nr = LINUX_ARM32_SYS_GETTID, .name = "gettid", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 0, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_gettid },
    [LINUX_ARM32_SYS_FUTEX]             = { .nr = LINUX_ARM32_SYS_FUTEX, .name = "futex", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 6, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_futex },
    [LINUX_ARM32_SYS_SCHED_GETAFFINITY] = { .nr = LINUX_ARM32_SYS_SCHED_GETAFFINITY, .name = "sched_getaffinity", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 3, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_sched_getaffinity },
    [LINUX_ARM32_SYS_SCHED_SETPARAM] = { .nr = LINUX_ARM32_SYS_SCHED_SETPARAM, .name = "sched_setparam", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_sched_setparam },
    [LINUX_ARM32_SYS_SCHED_GETPARAM] = { .nr = LINUX_ARM32_SYS_SCHED_GETPARAM, .name = "sched_getparam", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_sched_getparam },
    [LINUX_ARM32_SYS_SCHED_SETSCHEDULER] = { .nr = LINUX_ARM32_SYS_SCHED_SETSCHEDULER, .name = "sched_setscheduler", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 3, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_sched_setscheduler },
    [LINUX_ARM32_SYS_SCHED_GETSCHEDULER] = { .nr = LINUX_ARM32_SYS_SCHED_GETSCHEDULER, .name = "sched_getscheduler", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_sched_getscheduler },
    [LINUX_ARM32_SYS_SCHED_GET_PRIORITY_MAX] = { .nr = LINUX_ARM32_SYS_SCHED_GET_PRIORITY_MAX, .name = "sched_get_priority_max", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_sched_get_priority_max },
    [LINUX_ARM32_SYS_SCHED_GET_PRIORITY_MIN] = { .nr = LINUX_ARM32_SYS_SCHED_GET_PRIORITY_MIN, .name = "sched_get_priority_min", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_sched_get_priority_min },
    [LINUX_ARM32_SYS_EXIT_GROUP]        = { .nr = LINUX_ARM32_SYS_EXIT_GROUP, .name = "exit_group", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_exit_group },
    [LINUX_ARM32_SYS_EPOLL_CREATE]      = { .nr = LINUX_ARM32_SYS_EPOLL_CREATE, .name = "epoll_create", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_epoll_create },
    [LINUX_ARM32_SYS_EPOLL_CTL]         = { .nr = LINUX_ARM32_SYS_EPOLL_CTL, .name = "epoll_ctl", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_USER_READ, .handler = linux_sys_epoll_ctl },
    [LINUX_ARM32_SYS_EPOLL_WAIT]        = { .nr = LINUX_ARM32_SYS_EPOLL_WAIT, .name = "epoll_wait", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_epoll_wait },
    [LINUX_ARM32_SYS_SET_TID_ADDRESS]   = { .nr = LINUX_ARM32_SYS_SET_TID_ADDRESS, .name = "set_tid_address", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_set_tid_address },
    [LINUX_ARM32_SYS_CLOCK_GETTIME]     = { .nr = LINUX_ARM32_SYS_CLOCK_GETTIME, .name = "clock_gettime", .class_id = BH_SYS_CLASS_SYSTEM, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_clock_gettime },
    [LINUX_ARM32_SYS_CLOCK_NANOSLEEP]   = { .nr = LINUX_ARM32_SYS_CLOCK_NANOSLEEP, .name = "clock_nanosleep", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_clock_nanosleep },
    [LINUX_ARM32_SYS_SOCKETPAIR]        = { .nr = LINUX_ARM32_SYS_SOCKETPAIR, .name = "socketpair", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_socketpair },
    [LINUX_ARM32_SYS_OPENAT]            = { .nr = LINUX_ARM32_SYS_OPENAT, .name = "openat", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_openat },
    [LINUX_ARM32_SYS_FSTATAT64]         = { .nr = LINUX_ARM32_SYS_FSTATAT64, .name = "fstatat64", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_newfstatat },
    [LINUX_ARM32_SYS_READLINKAT]        = { .nr = LINUX_ARM32_SYS_READLINKAT, .name = "readlinkat", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_readlinkat },
    [LINUX_ARM32_SYS_FACCESSAT]         = { .nr = LINUX_ARM32_SYS_FACCESSAT, .name = "faccessat", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_faccessat },
    [LINUX_ARM32_SYS_PPOLL]             = { .nr = LINUX_ARM32_SYS_PPOLL, .name = "ppoll", .class_id = BH_SYS_CLASS_IO, .arg_count = 5, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_ppoll },
    [LINUX_ARM32_SYS_EPOLL_PWAIT]       = { .nr = LINUX_ARM32_SYS_EPOLL_PWAIT, .name = "epoll_pwait", .class_id = BH_SYS_CLASS_IO, .arg_count = 5, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_epoll_pwait },
    [LINUX_ARM32_SYS_TIMERFD_CREATE]    = { .nr = LINUX_ARM32_SYS_TIMERFD_CREATE, .name = "timerfd_create", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_timerfd_create },
    [LINUX_ARM32_SYS_EVENTFD]           = { .nr = LINUX_ARM32_SYS_EVENTFD, .name = "eventfd", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_eventfd },
    [LINUX_ARM32_SYS_TIMERFD_SETTIME]   = { .nr = LINUX_ARM32_SYS_TIMERFD_SETTIME, .name = "timerfd_settime", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_timerfd_settime },
    [LINUX_ARM32_SYS_TIMERFD_GETTIME]   = { .nr = LINUX_ARM32_SYS_TIMERFD_GETTIME, .name = "timerfd_gettime", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_timerfd_gettime },
    [LINUX_ARM32_SYS_EVENTFD2]          = { .nr = LINUX_ARM32_SYS_EVENTFD2, .name = "eventfd2", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_eventfd2 },
    [LINUX_ARM32_SYS_EPOLL_CREATE1]     = { .nr = LINUX_ARM32_SYS_EPOLL_CREATE1, .name = "epoll_create1", .class_id = BH_SYS_CLASS_IO, .arg_count = 1, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_epoll_create1 },
    [LINUX_ARM32_SYS_DUP3]              = { .nr = LINUX_ARM32_SYS_DUP3, .name = "dup3", .class_id = BH_SYS_CLASS_IO, .arg_count = 3, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_dup3 },
    [LINUX_ARM32_SYS_PIPE2]             = { .nr = LINUX_ARM32_SYS_PIPE2, .name = "pipe2", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_pipe2 },
    [LINUX_ARM32_SYS_PRLIMIT64]         = { .nr = LINUX_ARM32_SYS_PRLIMIT64, .name = "prlimit64", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .handler = linux_sys_prlimit64 },
    [LINUX_ARM32_SYS_GETRANDOM]         = { .nr = LINUX_ARM32_SYS_GETRANDOM, .name = "getrandom", .class_id = BH_SYS_CLASS_SYSTEM, .arg_count = 3, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_getrandom },
    [LINUX_ARM32_SYS_STATX]             = { .nr = LINUX_ARM32_SYS_STATX, .name = "statx", .class_id = BH_SYS_CLASS_IO, .arg_count = 5, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_statx },
    [LINUX_ARM32_SYS_CLOCK_GETTIME64]   = { .nr = LINUX_ARM32_SYS_CLOCK_GETTIME64, .name = "clock_gettime64", .class_id = BH_SYS_CLASS_SYSTEM, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_clock_gettime },
    [LINUX_ARM32_SYS_CLOCK_NANOSLEEP_TIME64]= { .nr = LINUX_ARM32_SYS_CLOCK_NANOSLEEP_TIME64, .name = "clock_nanosleep_time64", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ, .handler = linux_sys_clock_nanosleep },
    [LINUX_ARM32_SYS_TIMERFD_GETTIME64] = { .nr = LINUX_ARM32_SYS_TIMERFD_GETTIME64, .name = "timerfd_gettime64", .class_id = BH_SYS_CLASS_IO, .arg_count = 2, .flags = BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_timerfd_gettime },
    [LINUX_ARM32_SYS_TIMERFD_SETTIME64] = { .nr = LINUX_ARM32_SYS_TIMERFD_SETTIME64, .name = "timerfd_settime64", .class_id = BH_SYS_CLASS_IO, .arg_count = 4, .flags = BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE, .handler = linux_sys_timerfd_settime },
    [LINUX_ARM32_SYS_PPOLL_TIME64]      = { .nr = LINUX_ARM32_SYS_PPOLL_TIME64, .name = "ppoll_time64", .class_id = BH_SYS_CLASS_IO, .arg_count = 5, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_ppoll },
    [LINUX_ARM32_SYS_FUTEX_TIME64]      = { .nr = LINUX_ARM32_SYS_FUTEX_TIME64, .name = "futex_time64", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 6, .flags = BH_SYSCALL_F_BLOCKING, .handler = linux_sys_futex },
    [LINUX_ARM32_ENTRY_SET_TLS] = { .nr = LINUX_ARM32_ENTRY_SET_TLS, .name = "set_tls", .class_id = BH_SYS_CLASS_PROCESS, .arg_count = 1, .handler = linux_sys_set_tls },
    [LINUX_ARM32_ENTRY_CACHEFLUSH] = { .nr = LINUX_ARM32_ENTRY_CACHEFLUSH, .name = "cacheflush", .class_id = BH_SYS_CLASS_MEMORY, .arg_count = 3, .flags = BH_SYSCALL_F_FAST, .handler = linux_sys_code_is_published },
};

static uintptr_t linux_arm32_entry_of(uintptr_t number) {
    if (number == LINUX_ARM32_PRIVATE_SET_TLS) return LINUX_ARM32_ENTRY_SET_TLS;
    if (number == LINUX_ARM32_PRIVATE_CACHEFLUSH) return LINUX_ARM32_ENTRY_CACHEFLUSH;
    return number == LINUX_ARM32_ENTRY_SET_TLS || number == LINUX_ARM32_ENTRY_CACHEFLUSH
        ? UINTPTR_MAX : number;
}

const bh_personality_syscall_table_t bh_linux_syscall_table = {
    .name = "linux-arm32",
    .abi_version = 1,
    .entry_count = sizeof(linux_syscall_table_arm32) / sizeof(linux_syscall_table_arm32[0]),
    .table = linux_syscall_table_arm32,
    .runs_on_any_cpu = linux_runs_on_any_cpu,
    .entry_of = linux_arm32_entry_of,
};
#elif defined(BHARAT_ARCH_ARM) || defined(BHARAT_ARCH_RISCV) || defined(__aarch64__) || defined(__riscv)
const bh_personality_syscall_table_t bh_linux_syscall_table = {
    .name = "linux-generic",
    .abi_version = 1,
    .entry_count = sizeof(linux_syscall_table_generic) / sizeof(linux_syscall_table_generic[0]),
    .table = linux_syscall_table_generic,
    .runs_on_any_cpu = linux_runs_on_any_cpu,
};
#else
const bh_personality_syscall_table_t bh_linux_syscall_table = {
    .name = "linux-x86_64",
    .abi_version = 1,
    .entry_count = sizeof(linux_syscall_table_x86_64) / sizeof(linux_syscall_table_x86_64[0]),
    .table = linux_syscall_table_x86_64,
    .runs_on_any_cpu = linux_runs_on_any_cpu,
};
#endif
