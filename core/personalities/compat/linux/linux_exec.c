#include "linux_exec.h"
#include "linux_schedule.h"

#include <bharat/uapi/bootstrap/service_launch.h>

#include "capability.h"
#include "lib/base/string.h"
#include "linux_errno.h"
#include "linux_thread.h"
#include "mm.h"
#include "mm/mem_account.h"
#include "process/executable_image.h"
#include "process/process_limits.h"
#include "process/process_replace.h"
#include "slab.h"
#include "syscall/usercopy.h"

#define PATH_BYTES 256U
/* All arguments and the environment. POSIX asks for 4 KiB at least. Linux takes a quarter of the
 * stack, which is what this is of the 64 KiB that a program has at once. */
#define STRINGS_BYTES (16U * 1024U)
#define COPY_BYTES 512U

typedef struct {
    char path[BH_EXECUTABLE_PATH_BYTES];
    uint32_t cap;
} offer_t;

_Static_assert(sizeof(((bh_executable_offer_t *)0)->path) == BH_EXECUTABLE_PATH_BYTES, "path of an offer");

struct linux_offers {
    uint32_t count;
    offer_t list[];
};

static size_t offers_size(uint32_t count) {
    return sizeof(linux_offers_t) + count * sizeof(offer_t);
}

static const offer_t *find_offer(const linux_process_state_t *state, const char *path) {
    for (uint32_t i = 0; state->offers && i < state->offers->count; ++i)
        if (strcmp(state->offers->list[i].path, path) == 0) return &state->offers->list[i];
    return NULL;
}

bool linux_absolute_path(const char *cwd, const char *path, char *out, size_t size) {
    size_t length = 0U; /* of out, without a "/" at its end */
    const char *const parts[2] = {path[0] == '/' ? "" : cwd, path};
    for (uint32_t i = 0; i < 2U; ++i) {
        for (const char *at = parts[i]; *at != '\0';) {
            while (*at == '/') ++at;
            size_t name = 0U;
            while (at[name] != '\0' && at[name] != '/') ++name;
            if (name == 2U && at[0] == '.' && at[1] == '.') {
                while (length != 0U && out[--length] != '/') {}
            } else if (name != 0U && !(name == 1U && at[0] == '.')) {
                if (length + 1U + name >= size) return false;
                out[length] = '/';
                memcpy(&out[length + 1U], at, name);
                length += 1U + name;
            }
            at += name;
        }
    }
    if (length == 0U) out[length++] = '/';
    out[length] = '\0';
    return true;
}

kstatus_t linux_offer_executable(struct bh_process *process, const char *path, uint32_t cap) {
    char clean[BH_EXECUTABLE_PATH_BYTES];
    /* execve() compares cleaned paths, so another spelling would never be found */
    if (path[0] != '/' || !linux_absolute_path("/", path, clean, sizeof(clean)) ||
        strcmp(path, clean) != 0) return K_ERR_INVALID_ARG;
    linux_process_state_t *state = linux_get_or_create_process_state(process);
    if (!state) return K_ERR_NO_MEMORY;
    if (find_offer(state, path)) return K_ERR_BAD_STATE;
    const uint32_t count = state->offers ? state->offers->count : 0U;
    if (count >= PROCESS_MAX_EXECUTABLES) return K_ERR_NO_RESOURCES;
    linux_offers_t *offers = kmalloc(offers_size(count + 1U));
    if (!offers) return K_ERR_NO_MEMORY;
    if (count != 0U) memcpy(offers, state->offers, offers_size(count));
    memcpy(offers->list[count].path, clean, sizeof(clean));
    offers->list[count].cap = cap;
    offers->count = count + 1U;
    kfree(state->offers);
    state->offers = offers;
    return K_OK;
}

kstatus_t linux_copy_offers(const struct bh_process *from, linux_process_state_t *to_state,
                            struct bh_process *to) {
    const linux_process_state_t *state = from->personality_data;
    if (!state->offers) return K_OK;
    linux_offers_t *copy = kmalloc(offers_size(state->offers->count));
    if (!copy) return K_ERR_NO_MEMORY;
    copy->count = 0U;
    to_state->offers = copy;
    sched_finish_kernel_work_first(); /* or the new program would be lost with this thread */
    for (uint32_t i = 0; i < state->offers->count; ++i) {
        const offer_t *offer = &state->offers->list[i];
        uint32_t cap = 0U;
        const kstatus_t status = cap_table_inherit(from->security_sandbox_ctx, offer->cap,
                                                   to->security_sandbox_ctx, CAP_RIGHT_EXECUTE,
                                                   &cap);
        if (status == K_ERR_CAP_STALE || status == K_ERR_CAP_REVOKED) continue;
        if (status != K_OK) return status;
        memcpy(copy->list[copy->count].path, offer->path, sizeof(offer->path));
        copy->list[copy->count++].cap = cap;
    }
    return K_OK;
}

/* --- execve() --- */

/* The length without the 0 at the end, or a negative error. Reads no byte behind the page in
 * which the string ends. */
static long copy_string(char *to, uintptr_t from, size_t room) {
    size_t done = 0U;
    while (done < room) {
        size_t part = PAGE_SIZE - ((from + done) & (PAGE_SIZE - 1U));
        if (part > COPY_BYTES) part = COPY_BYTES;
        if (part > room - done) part = room - done;
        if (bh_copy_from_user(&to[done], (const void *)(from + done), part) != BH_OK)
            return -LINUX_EFAULT;
        for (size_t i = 0; i < part; ++i)
            if (to[done + i] == '\0') return (long)(done + i);
        done += part;
    }
    return -LINUX_E2BIG;
}

/* Adds the strings of a list that ends with NULL */
static long copy_strings(char *strings, size_t *size, uintptr_t list, uint32_t *count) {
    for (*count = 0U; list != 0U; ++*count, list += sizeof(uintptr_t)) {
        uintptr_t string = 0U;
        if (bh_copy_from_user(&string, (const void *)list, sizeof(string)) != BH_OK)
            return -LINUX_EFAULT;
        if (string == 0U) break;
        const long length = copy_string(&strings[*size], string, STRINGS_BYTES - *size);
        if (length < 0) return length;
        *size += (size_t)length + 1U;
    }
    return 0;
}

static long copy_arguments(char *strings, uintptr_t argv, uintptr_t envp,
                           personality_arguments_t *out) {
    size_t size = 0U;
    long failed = copy_strings(strings, &size, argv, &out->arguments);
    if (failed != 0) return failed;
    if (out->arguments == 0U) { /* as Linux: many programs use the first one without a look */
        strings[size++] = '\0';
        out->arguments = 1U;
    }
    failed = copy_strings(strings, &size, envp, &out->environment);
    out->strings = strings;
    out->size = size;
    return failed;
}

static long find_image(const bh_process_t *process, const linux_process_state_t *state,
                       const char *path, uint64_t *out) {
    const offer_t *offer = find_offer(state, path);
    if (!offer) return -LINUX_ENOENT;
    capability_entry_t entry;
    if (cap_table_lookup(process->security_sandbox_ctx, offer->cap, CAP_TYPE_EXECUTABLE,
                         CAP_RIGHT_EXECUTE, &entry) != 0) return -LINUX_EACCES;
    *out = entry.object_ref;
    return 0;
}

static long error_of(kstatus_t status) {
    switch (status) {
    case K_ERR_INTERRUPTED: return -LINUX_EINTR; /* nobody sees it: the thread ends */
    case K_ERR_OVERFLOW: return -LINUX_E2BIG;
    case K_ERR_INVALID_ARG:
    case K_ERR_UNSUPPORTED:
    case K_ERR_DENIED: return -LINUX_ENOEXEC;
    case K_ERR_BUSY: return -LINUX_EAGAIN;
    default: return -LINUX_ENOMEM;
    }
}

/* Returns only if it fails. Everything it holds is given back before the new program starts. */
static long replace(const bh_syscall_ctx_t *ctx, linux_process_state_t *state, uint64_t reference,
                    const char *path, const personality_arguments_t *arguments,
                    process_replacement_t *next) {
    executable_image_acquire(reference);
    const executable_image_t *image = (const executable_image_t *)(uintptr_t)reference;
    const bh_user_image_t what = {.bytes = image->bytes, .size = image->size, .name = path,
                                  .arguments = arguments};
    const kstatus_t status = process_replace_prepare(&what, next);
    executable_image_release(reference);
    if (status != K_OK) return error_of(status);

    /* The other threads, which could open or close files, are gone */
    linux_close_files_for_exec(state);
    linux_signals_for_exec(&state->signals);
    state->has_replaced = true;
    linux_signals_replace_thread(process_replace_thread(next));
    linux_schedule_new_thread(process_replace_thread(next));
    ctx->thread->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_LEAVES;
    return 0;
}

bh_operation_result_t linux_sys_execve(bh_syscall_ctx_t *ctx) {
#if defined(BHARAT_PROFILE_MPU_ONLY)
    (void)ctx;
    return bh_op_result_value(-LINUX_ENOSYS);
#else
    if (!ctx || !ctx->process || !ctx->thread) return bh_op_result_value(-LINUX_EINVAL);
    linux_process_state_t *state = linux_get_or_create_process_state(ctx->process);
    if (!state) return bh_op_result_value(-LINUX_ENOMEM);

    char given[PATH_BYTES];
    char path[PATH_BYTES];
    const long length = copy_string(given, ctx->regs.arg[0], sizeof(given));
    if (length < 0) return bh_op_result_value(length == -LINUX_E2BIG ? -LINUX_ENAMETOOLONG : length);
    if (length == 0) return bh_op_result_value(-LINUX_ENOENT);
    if (!linux_absolute_path(state->cwd, given, path, sizeof(path)))
        return bh_op_result_value(-LINUX_ENAMETOOLONG);

    mem_account_t *account = ctx->process->account;
    if (mem_account_charge(account, STRINGS_BYTES) != K_OK) return bh_op_result_value(-LINUX_ENOMEM);
    char *strings = kmalloc(STRINGS_BYTES);
    process_replacement_t next;
    personality_arguments_t arguments = {0};
    long failed = strings ? copy_arguments(strings, ctx->regs.arg[1], ctx->regs.arg[2], &arguments)
                          : -LINUX_ENOMEM;
    uint64_t image = 0U;
    /* Last, because nothing may wait between this and the reference to the image */
    if (failed == 0) failed = find_image(ctx->process, state, path, &image);
    if (failed == 0) failed = replace(ctx, state, image, path, &arguments, &next);
    kfree(strings);
    mem_account_uncharge(account, STRINGS_BYTES);
    if (failed != 0) return bh_op_result_value(failed);
    process_replace_finish(&next);
#endif
}
