#include "kernel.h"
#include "hal/hal.h"
#include "sched/sched.h"
#include "process/user_image_loader.h"
#include "process/user_thread.h"
#include "process/executable_image.h"
#include "process/process_limits.h"
#include "process/system_query.h"
#include "arch/user_entry.h"
#include "capability.h"
#include "ipc_endpoint.h"
#include "syscall/usercopy.h"
#include "trap/syscall_status.h"
#include "boot/boot_info.h"
#include "mm/physmap.h"
#include "mm/aspace.h"
#include "mm/prot_domain.h"
#include "mm/vm_mapping.h"
#include "mm/vm_cap_dispatch.h"
#include "mm/memory_object.h"
#include "mm/mem_account.h"
#include "mm/rt_pool.h"
#include "device/input_handoff.h"
#include "device/watchdog.h"
#include "display/display_handoff.h"
#include <bharat/uapi/system/vmm.h>
#include <bharat/uapi/system/memory.h>
#include "lib/base/string.h"
#include "slab.h"
#include "bh_personality_registry.h"
#include "trap/syscall_context.h"
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/syscall_args.h>
#include "bharat_config.h"

extern boot_info_t *g_boot_info;
extern void generic_user_init_trampoline(void *arg);

static int same_name(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (size_t i = 0; i < 32; ++i) {
        if (a[i] != b[i]) return 0;
        if (a[i] == 0) return 1;
    }
    return 0;
}

static const boot_module_t *find_module(const char *name) {
    for (uint32_t i = 0; g_boot_info && i < g_boot_info->module_count; ++i) {
        const boot_module_t *module = &g_boot_info->modules[i];
        if (same_name(module->name, name))
            return module->phys_start == g_boot_info->init_payload_phys ? NULL : module;
    }
    return NULL;
}

/* Another CPU that is in long kernel work answers late, which is no reason to fail.
 * Shares and revokes may be repeated. */
#define CAP_TRIES 20U

static kstatus_t share_capability(capability_table_t *from, capability_table_t *to,
                                  uint32_t cap, cap_rights_mask_t rights, uint32_t *out) {
    int status = K_ERR_TIMEOUT;
    for (uint32_t i = 0; i < CAP_TRIES && status == K_ERR_TIMEOUT; ++i) {
        if (i != 0U) sched_sleep(1U);
        status = cap_table_delegate(from, to, cap, rights, out);
    }
    return status == 0 ? K_OK : K_ERR_NO_RESOURCES;
}

static kstatus_t close_capability(capability_table_t *table, uint32_t cap) {
    int status = K_ERR_TIMEOUT;
    for (uint32_t i = 0; i < CAP_TRIES && status == K_ERR_TIMEOUT; ++i) {
        if (i != 0U) sched_sleep(1U);
        status = cap_table_revoke(table, cap);
    }
    if (status == 0) return K_OK;
    /* After a timeout another CPU may still hold what was derived from it. The entry stays,
     * unusable, and closing it again completes the work. */
    return status == K_ERR_TIMEOUT ? K_ERR_TIMEOUT : K_ERR_BAD_STATE;
}

/* A capability of the calling program that a program on any CPU is to receive. The CPU
 * of the receiver takes it with bh_cap_transfer_install(). */
static kstatus_t offer_endpoint(capability_table_t *source, uint32_t cap,
                                cap_rights_mask_t required, cap_rights_mask_t rights,
                                bh_cap_locator_t *out) {
    capability_entry_t entry;
    if (cap_table_lookup(source, cap, CAP_TYPE_ENDPOINT, required | CAP_RIGHT_DELEGATE,
                         &entry) != 0)
        return K_ERR_CAP_DENIED;
    return bh_cap_transfer_capture(source, cap, rights, out);
}

/* The startup information in the memory of a program that has not started. Only native
 * programs know about it. */
static bharat_user_startup_t *startup_of(const bh_process_t *child) {
    if (child->personality.kind != BH_PERSONALITY_NATIVE) return NULL;
    uintptr_t physical = 0;
    uint32_t prot = 0;
    if (prot_domain_query_region(child->addr_space->prot_domain,
                                 child->main_thread->first_user_entry.arg0,
                                 &physical, &prot) != K_OK) return NULL;
    return physmap_phys_to_virt(physical);
}

/* A thread that works for a program goes to the CPU that owns what it needs, and then
 * goes home. User memory and the caller's own CSpace are used at home only. */
static kstatus_t go_to_cpu(uint32_t cpu) {
    return cpu == hal_cpu_get_id() ? K_OK : sched_visit_cpu(cpu);
}

typedef struct {
    const char *name;
    bh_user_image_t image;
    uint32_t priority;
    uint32_t cpu_limit;
    mem_account_t *starter;
    bh_personality_id_t personality;
} program_spec_t;

static size_t memory_limit_of(const bh_process_t *process) {
    return __atomic_load_n(&process->account->limit, __ATOMIC_RELAXED);
}

static uint32_t object_limit_of(const bh_process_t *process, mem_account_object_t kind) {
    return __atomic_load_n(&process->account->object_limit[kind], __ATOMIC_RELAXED);
}

static uint32_t objects_of(const bh_process_t *process, mem_account_object_t kind) {
    return __atomic_load_n(&process->account->objects[kind], __ATOMIC_RELAXED);
}

static void destroy_program(bh_process_t *child) {
    const uint32_t begun = sched_begin_long_work();
    if (child->main_thread) (void)thread_destroy(child->main_thread);
    (void)process_destroy(child);
    sched_end_long_work(begun);
}

/* From now on the program's system calls mean what they mean in that personality. */
static kstatus_t set_personality(bh_process_t *child, bh_personality_id_t personality) {
    if (personality == BH_PERSONALITY_NATIVE) return K_OK;
    const personality_ops_t *ops = bh_personality_registry_get_ops(personality);
    if (!ops || !ops->prepare_start || !ops->normalize_syscall_return ||
        !personality_get_syscall_table(personality)) return K_ERR_UNSUPPORTED;
    child->personality.kind = personality;
    child->personality_ops = ops;
    return K_OK;
}

/* Makes a program that does not run yet. This CPU becomes its home. */
static kstatus_t create_program(const program_spec_t *spec, bh_process_t **out,
                                bh_user_image_result_t *loaded) {
    bh_process_t *child = NULL;
    kstatus_t status = process_create_for(spec->name, spec->starter, &child);
    if (status != K_OK) return status;
    child->launching = true; /* others may look at it before it is complete */
    status = set_personality(child, spec->personality);
    if (status == K_OK) {
        const uint32_t begun = sched_begin_long_work();
        status = bh_user_image_load(child, child->addr_space, &spec->image, loaded);
        sched_end_long_work(begun);
    }
    if (status == K_OK) {
        arch_user_entry_t entry = {.flags = 0x42554855454e5452ULL};
        status = arch_user_entry_prepare(&entry, child->addr_space, loaded->entry_point,
                                         loaded->user_stack_top, loaded->startup_va);
        /* As the personality wants it, not as for a call of a C function */
        if (spec->personality != BH_PERSONALITY_NATIVE) {
            entry.user_sp = loaded->user_stack_top;
            entry.arg0 = 0U;
        }
        if (status == K_OK) {
            child->main_thread = thread_create_detached_arg(child, generic_user_init_trampoline, &entry);
            if (!child->main_thread) status = K_ERR_NO_RESOURCES;
        }
    }
    if (status != K_OK) {
        destroy_program(child);
        return status;
    }
    child->entry_point = loaded->entry_point;
    const personality_ops_t *ops = child->personality_ops;
    const uint32_t priority = ops && ops->start_priority != 0U && ops->start_priority < spec->priority
                                  ? ops->start_priority : spec->priority;
    child->main_thread->priority = priority;
    child->main_thread->base_priority = priority;
    child->priority_limit = spec->priority;
    child->cpu_limit = spec->cpu_limit;
    if (spec->cpu_limit != 0U) child->main_thread->affinity_mask = spec->cpu_limit;
    *out = child;
    return K_OK;
}

/* Lets the launcher manage the program. */
static kstatus_t share_process(const bh_process_t *child, const bh_user_image_result_t *loaded,
                               capability_table_t *launcher, uint32_t *out) {
    return share_capability(child->security_sandbox_ctx, launcher, loaded->self_process_cap,
                            CAP_RIGHT_PROCESS_MANAGE, out);
}

/* Gives a program that has not started an endpoint, and returns where its startup
 * information names it. */
static kstatus_t give_endpoint(bh_process_t *child, const bh_cap_locator_t *offer,
                               cap_rights_mask_t rights, uint32_t *out,
                               bharat_user_startup_t **out_startup) {
    bharat_user_startup_t *startup = startup_of(child);
    if (!startup) return K_ERR_VM_UNMAPPED;
    *out_startup = startup;
    return bh_cap_transfer_install(offer, child->security_sandbox_ctx, rights, out);
}

/* Before the program runs. Its launcher has the authority to start programs, and nobody else
 * has a capability to one that has not started. The kernel tells receivers that the program is
 * a service from its own record only. What the program may read is a copy. */
static void name_service(bh_process_t *child, bharat_user_startup_t *startup, uint32_t service_id) {
    child->service_id = service_id;
    startup->bootstrap.flags = service_id;
}

/* --- Managing a program --- */

typedef struct {
    bh_process_t *child;
    uint64_t child_id;
    uint32_t cap;
    uintptr_t opcode;
    uintptr_t arg0;
    uintptr_t arg1;
    bh_cap_locator_t offer; /* START, BIND_NAMESVC, OFFER_EXECUTABLE */
    bh_executable_offer_t executable;             /* OFFER_EXECUTABLE */
    bh_personality_kind_t executable_personality;
    bool is_caller;         /* the program manages itself */
    bh_process_image_result_t info; /* QUERY */
    uint32_t launch_event_cap;      /* REAP */
    bh_process_memory_t memory;     /* SET_MEMORY_LIMIT, QUERY_MEMORY */
    bh_process_objects_t objects;   /* SET_OBJECT_LIMITS, QUERY_OBJECTS */
    bh_process_reserve_t reserve;   /* RESERVE_OBJECTS */
    const bh_process_t *caller;     /* RESERVE_OBJECTS */
    bh_process_budget_t budget;     /* SET_BUDGET */
    uint8_t budget_number;          /* SET_BUDGET */
    bh_process_exit_t exit;         /* QUERY_EXIT */
    uint64_t exit_endpoint;         /* NOTIFY_EXIT */
} process_op_t;

/* A program places its calling thread, and its launcher all threads. */
static kstatus_t place_program(process_op_t *op) {
    const uint32_t cpus = (uint32_t)op->arg0;
    const uint32_t priority = (uint32_t)op->arg1;
    if (op->is_caller) return sched_place_thread(sched_current_thread(), cpus, priority);
    if (op->child->threads == 0U) return K_ERR_BAD_STATE;
    uint32_t cursor = 0U;
    bh_thread_t *thread;
    while ((thread = process_next_thread(op->child_id, &cursor)) != NULL) {
        kstatus_t status = sched_place_thread(thread, cpus, priority);
        if (status != K_OK) return status;
    }
    op->child->cpu_limit = cpus;
    if (priority != 0U) op->child->priority_limit = priority;
    return K_OK;
}

/* Gives the program its own capability to the image. What a path means, its personality knows. */
static kstatus_t offer_executable(const process_op_t *op) {
    bh_process_t *child = op->child;
    const personality_ops_t *ops = child->personality_ops;
    if (child->personality.kind == BH_PERSONALITY_NATIVE || !ops || !ops->offer_executable)
        return K_ERR_UNSUPPORTED;
    if (op->executable_personality != child->personality.kind) return K_ERR_INVALID_ARG;
    capability_table_t *table = child->security_sandbox_ctx;
    uint32_t received = 0U;
    kstatus_t status = bh_cap_transfer_install(&op->offer, table, CAP_RIGHT_EXECUTE, &received);
    if (status != K_OK) return status;
    status = ops->offer_executable(child, op->executable.path, received);
    if (status != K_OK) (void)close_capability(table, received);
    return status;
}

static kstatus_t set_copy_strategy(const process_op_t *op) {
    const uintptr_t every_way = BH_COPY_MAY(BH_COPY_AUTOMATIC) | BH_COPY_MAY(BH_COPY_SHARED) |
                                BH_COPY_MAY(BH_COPY_AT_ONCE);
    if (op->arg0 > BH_COPY_AT_ONCE || (op->arg1 & ~every_way) != 0U) return K_ERR_INVALID_ARG;
    bh_process_t *child = op->child;
    const personality_ops_t *ops = child->personality_ops;
    if (child->personality.kind == BH_PERSONALITY_NATIVE || !ops || !ops->set_copy_strategy)
        return K_ERR_UNSUPPORTED;
    return ops->set_copy_strategy(child, (uint32_t)op->arg0, (uint32_t)op->arg1);
}

/* Runs on the CPU that owns the program. */
static kstatus_t process_op_here(process_op_t *op) {
    bh_process_t *child = op->child;
    /* It may have been reaped, and its slot reused, while the caller came here. */
    if (!process_is_here(child, op->child_id) || !child->security_sandbox_ctx)
        return K_ERR_CAP_STALE;
    /* Another thread of the launcher guessed the capability before the launch returned it */
    if (!op->is_caller && __atomic_load_n(&child->launching, __ATOMIC_ACQUIRE)) return K_ERR_BUSY;
    bh_thread_t *thread = child->main_thread;
    uint32_t received = 0;
    bharat_user_startup_t *startup = NULL;
    kstatus_t status;
    switch (op->opcode) {
    case BH_PROCESS_OP_PLACE:
        return place_program(op);
    case BH_PROCESS_OP_QUERY:
        if (child->threads == 0U || __atomic_load_n(&child->ending, __ATOMIC_ACQUIRE))
            return K_ERR_BAD_STATE;
        op->info = (bh_process_image_result_t){.process_id = child->process_id,
            .thread_id = child->first_thread_id,
            .entry_point = child->entry_point,
            .process_cap = op->cap,
            .reserved = child->owner_core_id};
        return K_OK;
    case BH_PROCESS_OP_SET_MEMORY_LIMIT:
        __atomic_store_n(&child->account->limit, (size_t)op->memory.limit, __ATOMIC_RELAXED);
        return K_OK;
    case BH_PROCESS_OP_QUERY_MEMORY:
        op->memory = (bh_process_memory_t){.version = BH_PROCESS_MEMORY_ABI_VERSION,
            .struct_size = sizeof(op->memory),
            .limit = __atomic_load_n(&child->account->limit, __ATOMIC_RELAXED),
            .used = __atomic_load_n(&child->account->used, __ATOMIC_RELAXED)};
        return K_OK;
    case BH_PROCESS_OP_SET_OBJECT_LIMITS:
        __atomic_store_n(&child->account->object_limit[MEM_ACCOUNT_ENDPOINTS],
                         op->objects.endpoint_limit, __ATOMIC_RELAXED);
        __atomic_store_n(&child->account->object_limit[MEM_ACCOUNT_PROCESSES],
                         op->objects.process_limit, __ATOMIC_RELAXED);
        __atomic_store_n(&child->account->object_limit[MEM_ACCOUNT_THREADS],
                         op->objects.thread_limit, __ATOMIC_RELAXED);
        return K_OK;
    case BH_PROCESS_OP_QUERY_OBJECTS:
        op->objects = (bh_process_objects_t){.version = BH_PROCESS_OBJECTS_ABI_VERSION,
            .struct_size = sizeof(op->objects),
            .endpoint_limit = object_limit_of(child, MEM_ACCOUNT_ENDPOINTS),
            .endpoints = objects_of(child, MEM_ACCOUNT_ENDPOINTS),
            .process_limit = object_limit_of(child, MEM_ACCOUNT_PROCESSES),
            .processes = objects_of(child, MEM_ACCOUNT_PROCESSES),
            .thread_limit = object_limit_of(child, MEM_ACCOUNT_THREADS),
            .threads = objects_of(child, MEM_ACCOUNT_THREADS)};
        return K_OK;
    case BH_PROCESS_OP_RESERVE_OBJECTS:
        if (child->threads == 0U || __atomic_load_n(&child->ending, __ATOMIC_ACQUIRE))
            return K_ERR_BAD_STATE;
        return rt_pool_admit(op->caller, child, op->reserve.cpu, op->reserve.objects);
    case BH_PROCESS_OP_SET_BUDGET:
        if (child->threads == 0U || __atomic_load_n(&child->ending, __ATOMIC_ACQUIRE))
            return K_ERR_BAD_STATE;
        return sched_budget_attach(child, op->budget.cpu, op->budget_number);
    case BH_PROCESS_OP_BIND_NAMESVC:
        if (!thread || thread->owner_state != THREAD_OWNER_NONE) return K_ERR_BAD_STATE;
        status = give_endpoint(child, &op->offer, CAP_RIGHT_ENDPOINT_SEND, &received, &startup);
        if (status == K_OK) startup->bootstrap.namesvc_endpoint = received;
        return status;
    case BH_PROCESS_OP_OFFER_EXECUTABLE:
        if (!thread || thread->owner_state != THREAD_OWNER_NONE) return K_ERR_BAD_STATE;
        return offer_executable(op);
    case BH_PROCESS_OP_SET_COPY_STRATEGY:
        if (!thread || thread->owner_state != THREAD_OWNER_NONE) return K_ERR_BAD_STATE;
        return set_copy_strategy(op);
    case BH_PROCESS_OP_START:
        if (!thread || thread->owner_state != THREAD_OWNER_NONE) return K_ERR_BAD_STATE;
        if (!sched_budget_permits(child, thread->affinity_mask, thread->base_priority))
            return K_ERR_DENIED;
        if (op->arg0 != 0) {
            /* Without this endpoint nobody would hear from the child, so do not start it. */
            status = give_endpoint(child, &op->offer, CAP_RIGHT_ENDPOINT_SEND, &received, &startup);
            if (status != K_OK) return status;
            startup->bootstrap.system_control_endpoint = received;
            if (op->arg1 != 0) name_service(child, startup, (uint32_t)op->arg1);
        }
        return sched_enqueue(thread, hal_cpu_get_id());
    case BH_PROCESS_OP_TERMINATE:
        if (child->threads == 0U) return K_OK;
        process_record_end(child, PROCESS_TERMINATED, 0);
        return process_end_threads(child);
    case BH_PROCESS_OP_QUERY_EXIT:
        op->exit = (bh_process_exit_t){.version = BH_PROCESS_EXIT_ABI_VERSION,
            .struct_size = sizeof(op->exit), .threads = child->threads};
        op->exit.reason = (uint32_t)process_ended_by(child, &op->exit.status);
        return K_OK;
    case BH_PROCESS_OP_NOTIFY_EXIT:
        child->exit_endpoint = op->exit_endpoint;
        if (child->threads == 0U && op->exit_endpoint != 0U) ipc_endpoint_notify(op->exit_endpoint);
        return K_OK;
    case BH_PROCESS_OP_REAP:
        /* Scheduler-owned deferred teardown must finish before process_destroy
         * can succeed; its live-thread check provides bounded retry behavior. */
        if (child->threads != 0U && !__atomic_load_n(&child->ending, __ATOMIC_ACQUIRE))
            return K_ERR_BAD_STATE;
#if defined(BHARAT_ENABLE_STACK_WATERMARK) && defined(BHARAT_PROFILE_MPU_ONLY)
        {
            extern void bh_diag_stack_watermark_report(uint64_t pid);
            bh_diag_stack_watermark_report(child->process_id);
        }
#endif
        op->launch_event_cap = child->launch_event_cap;
        {
            const uint32_t begun = sched_begin_long_work();
            status = process_destroy(child);
            sched_end_long_work(begun);
        }
        return status;
    default:
        return K_ERR_UNSUPPORTED;
    }
}

/* The endpoint that the kernel shall notify. Nobody can disturb an endpoint of someone else. */
static kstatus_t find_own_endpoint(const capability_table_t *table, uintptr_t cap, uint64_t *out) {
    capability_entry_t entry;
    if (cap > UINT32_MAX) return K_ERR_CAP_INVALID;
    if (cap_table_lookup(table, (uint32_t)cap, CAP_TYPE_ENDPOINT, CAP_RIGHT_ENDPOINT_RECEIVE,
                         &entry) != 0) return K_ERR_CAP_DENIED;
    *out = entry.object_ref;
    return K_OK;
}

/* registers: a live memory capability of the caller */
static kstatus_t notify_device_interrupt(const capability_table_t *table,
                                         const capability_entry_t *registers, uintptr_t cap) {
#if BHARAT_BOOT_GUI
    if ((registers->rights & CAP_RIGHT_MEMORY_MAP) == 0U ||
        !cap_memory_is_device(registers)) return K_ERR_CAP_DENIED;
    uint64_t endpoint = 0U;
    const kstatus_t found = cap != 0U ? find_own_endpoint(table, cap, &endpoint) : K_OK;
    return found == K_OK ? bh_input_device_notify(registers->object_ref, endpoint) : found;
#else
    (void)table;
    (void)registers;
    (void)cap;
    return K_ERR_UNSUPPORTED;
#endif
}

/* A capability of the caller, with these rights and the one to pass it on */
static kstatus_t find_executable(const capability_table_t *table, uint32_t cap,
                                 cap_rights_mask_t rights, const executable_image_t **out) {
    capability_entry_t entry;
    if (cap_table_lookup(table, cap, CAP_TYPE_EXECUTABLE, rights, &entry) != 0)
        return K_ERR_CAP_DENIED;
    *out = (const executable_image_t *)(uintptr_t)entry.object_ref;
    return K_OK;
}

static kstatus_t read_offer(capability_table_t *table, process_op_t *op) {
    bh_executable_offer_t *offer = &op->executable;
    const bh_status_t copied = bh_copy_from_user(offer, (const void *)op->arg0, sizeof(*offer));
    if (copied != BH_OK) return bh_status_to_kstatus(copied);
    if (offer->version != BH_EXECUTABLE_ABI_VERSION || offer->struct_size != sizeof(*offer) ||
        offer->reserved != 0U || offer->path[0] == 0 ||
        offer->path[sizeof(offer->path) - 1U] != 0) return K_ERR_INVALID_ARG;
    const executable_image_t *image;
    const kstatus_t found = find_executable(table, offer->executable_cap,
                                            CAP_RIGHT_EXECUTE | CAP_RIGHT_DELEGATE, &image);
    if (found != K_OK) return found;
    op->executable_personality = image->personality;
    return bh_cap_transfer_capture(table, offer->executable_cap, CAP_RIGHT_EXECUTE, &op->offer);
}

/* END_PERIOD of the launcher */
static kstatus_t watch_periods(const bh_process_t *caller, const process_op_t *op) {
    bh_process_periods_v2_t periods = {0}; /* begins with the first version */
    kstatus_t status = bh_status_to_kstatus(
        bh_copy_from_user(&periods, (const void *)op->arg0, sizeof(bh_process_periods_t)));
    if (status != K_OK) return status;
    const uint32_t size = periods.version == BH_PROCESS_PERIODS_ABI_VERSION     ? sizeof(bh_process_periods_t)
                          : periods.version == BH_PROCESS_PERIODS_ABI_VERSION_2 ? sizeof(periods) : 0U;
    if (size == 0U || periods.struct_size != size || op->arg1 != 0U || periods.cpu >= MAX_CPUS)
        return K_ERR_INVALID_ARG;
    if (caller->cpu_limit != 0U &&
        (periods.cpu >= 32U || (caller->cpu_limit & (1U << periods.cpu)) == 0U))
        return K_ERR_CAP_DENIED;
    uint64_t endpoint = 0U;
    if (periods.notify_cap != 0U) {
        status = find_own_endpoint(caller->security_sandbox_ctx, periods.notify_cap, &endpoint);
        if (status != K_OK) return status;
    }
    const uint32_t home = hal_cpu_get_id();
    status = go_to_cpu(periods.cpu);
    if (status != K_OK) return status;
    sched_budget_counts_t counts = {0};
    status = sched_budget_watch(op->child_id, endpoint, &counts);
    (void)go_to_cpu(home);
    if (status != K_OK) return status;
    periods.missed_deadlines = counts.missed;
    periods.budgets_used_up = counts.used_up;
    periods.loans_used_up = counts.loans_used_up;
    return bh_status_to_kstatus(bh_copy_to_user((void *)op->arg0, &periods, size));
}

static kstatus_t read_budget(const bh_process_t *caller, process_op_t *op, uintptr_t arg1) {
    bh_process_budget_t *budget = &op->budget;
    const bh_status_t copied = bh_copy_from_user(budget, (const void *)op->arg0, sizeof(*budget));
    if (copied != BH_OK) return bh_status_to_kstatus(copied);
    if (budget->version != BH_PROCESS_BUDGET_ABI_VERSION ||
        budget->struct_size != sizeof(*budget) || budget->flags != 0U || arg1 != 0U ||
        budget->cpu >= MAX_CPUS) return K_ERR_INVALID_ARG;
    if (caller->cpu_limit != 0U && (budget->cpu >= 32U || (caller->cpu_limit & (1U << budget->cpu)) == 0U))
        return K_ERR_CAP_DENIED;
    return K_OK;
}

/* cap is a live process capability of the caller. The program may be at home on another
 * CPU, and then the caller's thread goes there to act on it. */
static kstatus_t invoke_process(bh_process_t *caller, const capability_entry_t *cap,
                                uint32_t cap_id, uintptr_t opcode, uintptr_t arg0, uintptr_t arg1) {
    if ((cap->rights & CAP_RIGHT_PROCESS_MANAGE) == 0U) return K_ERR_CAP_DENIED;
    capability_table_t *table = caller->security_sandbox_ctx;
    bh_process_t *child = (bh_process_t *)(uintptr_t)cap->object_ref;
    if (!child) return K_ERR_CAP_STALE;
    process_op_t op = {
        /* The process exists as long as the capability, so its id can be read here. */
        .child = child, .child_id = child->process_id, .cap = cap_id,
        .opcode = opcode, .arg0 = arg0, .arg1 = arg1, .is_caller = child == caller,
        .caller = caller,
    };
    if (opcode == BH_PROCESS_OP_PLACE) {
        if (arg0 > UINT32_MAX || arg1 > UINT32_MAX) return K_ERR_INVALID_ARG;
        /* Nobody gives more than it has, also not to a program that it started */
        if (arg1 > caller->priority_limit) return K_ERR_CAP_DENIED;
        /* Nobody may leave the CPUs that its own launcher chose. */
        if (caller->cpu_limit != 0U && ((uint32_t)arg0 & ~caller->cpu_limit) != 0U)
            return K_ERR_CAP_DENIED;
    } else if (opcode == BH_PROCESS_OP_END_PERIOD) {
        if (!op.is_caller) return watch_periods(caller, &op);
        return arg0 == 0U && arg1 == 0U ? sched_end_period() : K_ERR_INVALID_ARG;
    } else if (op.is_caller && opcode != BH_PROCESS_OP_QUERY_MEMORY &&
               opcode != BH_PROCESS_OP_QUERY_OBJECTS) {
        return K_ERR_CAP_OWNERSHIP;
    }
    /* A service without an endpoint to its launcher, or with a part of its id, would start as
     * something else than what the launcher asked for. */
    if (opcode == BH_PROCESS_OP_START && ((arg0 == 0U && arg1 != 0U) || arg1 > UINT32_MAX))
        return K_ERR_INVALID_ARG;
    kstatus_t status = K_OK;
    if (opcode == BH_PROCESS_OP_BIND_NAMESVC || (opcode == BH_PROCESS_OP_START && arg0 != 0U)) {
        if (arg0 > UINT32_MAX) return K_ERR_CAP_INVALID;
        status = offer_endpoint(table, (uint32_t)arg0, CAP_RIGHT_ENDPOINT_SEND,
                                CAP_RIGHT_ENDPOINT_SEND, &op.offer);
        if (status != K_OK) return status;
    }

    if (opcode == BH_PROCESS_OP_OFFER_EXECUTABLE) {
        status = read_offer(table, &op);
        if (status != K_OK) return status;
    }
    if (opcode == BH_PROCESS_OP_NOTIFY_EXIT && arg0 != 0U) {
        const kstatus_t found = find_own_endpoint(table, arg0, &op.exit_endpoint);
        if (found != K_OK) return found;
    }
    if (opcode == BH_PROCESS_OP_SET_MEMORY_LIMIT) {
        bh_status_t copied = bh_copy_from_user(&op.memory, (const void *)arg0, sizeof(op.memory));
        if (copied != BH_OK) return bh_status_to_kstatus(copied);
        if (op.memory.version != BH_PROCESS_MEMORY_ABI_VERSION ||
            op.memory.struct_size != sizeof(op.memory) || op.memory.used != 0U)
            return K_ERR_INVALID_ARG;
        /* Nobody can give more than it may use itself. */
        if (op.memory.limit > memory_limit_of(caller)) return K_ERR_CAP_DENIED;
    }
    if (opcode == BH_PROCESS_OP_SET_OBJECT_LIMITS) {
        bh_status_t copied = bh_copy_from_user(&op.objects, (const void *)arg0, sizeof(op.objects));
        if (copied != BH_OK) return bh_status_to_kstatus(copied);
        if (op.objects.version != BH_PROCESS_OBJECTS_ABI_VERSION ||
            op.objects.struct_size != sizeof(op.objects) || op.objects.endpoints != 0U ||
            op.objects.processes != 0U || op.objects.threads != 0U)
            return K_ERR_INVALID_ARG;
        if (op.objects.endpoint_limit > object_limit_of(caller, MEM_ACCOUNT_ENDPOINTS) ||
            op.objects.process_limit > object_limit_of(caller, MEM_ACCOUNT_PROCESSES) ||
            op.objects.thread_limit > object_limit_of(caller, MEM_ACCOUNT_THREADS))
            return K_ERR_CAP_DENIED;
    }

    if (opcode == BH_PROCESS_OP_RESERVE_OBJECTS) {
        bh_status_t copied = bh_copy_from_user(&op.reserve, (const void *)arg0, sizeof(op.reserve));
        if (copied != BH_OK) return bh_status_to_kstatus(copied);
        if (op.reserve.version != BH_PROCESS_RESERVE_ABI_VERSION ||
            op.reserve.struct_size != sizeof(op.reserve) || op.reserve.reserved != 0U ||
            op.reserve.cpu >= 32U || arg1 != 0U)
            return K_ERR_INVALID_ARG;
        if (caller->cpu_limit != 0U && (caller->cpu_limit & (1U << op.reserve.cpu)) == 0U)
            return K_ERR_CAP_DENIED;
    }

    uint32_t home = hal_cpu_get_id();
    if (opcode == BH_PROCESS_OP_SET_BUDGET) {
        status = read_budget(caller, &op, arg1);
        if (status != K_OK) return status;
        /* The CPU that the budget is for decides whether it has the time */
        status = go_to_cpu(op.budget.cpu);
        if (status != K_OK) return status;
        status = sched_budget_reserve(caller, op.child_id, op.budget.budget_us,
                                      op.budget.period_us, &op.budget_number);
        if (status != K_OK) {
            (void)go_to_cpu(home);
            return status;
        }
    }
    status = go_to_cpu(cap->owner_core);
    if (status == K_OK) status = process_op_here(&op);
    if (status != K_OK && opcode == BH_PROCESS_OP_SET_BUDGET)
        sched_budget_give_back(op.budget.cpu, op.budget_number);
    (void)go_to_cpu(home);

    if (status == K_OK && opcode == BH_PROCESS_OP_QUERY)
        return bh_status_to_kstatus(bh_copy_to_user((void *)arg1, &op.info, sizeof(op.info)));
    if (status == K_OK && opcode == BH_PROCESS_OP_QUERY_MEMORY)
        return bh_status_to_kstatus(bh_copy_to_user((void *)arg1, &op.memory, sizeof(op.memory)));
    if (status == K_OK && opcode == BH_PROCESS_OP_QUERY_OBJECTS)
        return bh_status_to_kstatus(bh_copy_to_user((void *)arg1, &op.objects, sizeof(op.objects)));
    if (status == K_OK && opcode == BH_PROCESS_OP_QUERY_EXIT)
        return bh_status_to_kstatus(bh_copy_to_user((void *)arg1, &op.exit, sizeof(op.exit)));
    if (status == K_OK && op.launch_event_cap != 0U)
        (void)close_capability(table, op.launch_event_cap);
    return status;
}

/* --- Creating a program --- */

/* The CPU that is to own a new program, from the opcode of the request. */
static kstatus_t program_home(const bh_process_t *launcher, uintptr_t opcode, uint32_t priority,
                              uint32_t *out) {
    uintptr_t choice = (opcode >> BH_BOOTSTRAP_ON_CPU_SHIFT) & 0xFFU;
    if (choice == 0U) {
        *out = sched_choose_home(launcher->cpu_limit, priority);
        return K_OK;
    }
    if (choice > 32U) return K_ERR_INVALID_CPU; /* the width of a CPU mask */
    *out = (uint32_t)choice - 1U;
    if (launcher->cpu_limit != 0U && (launcher->cpu_limit & (1U << *out)) == 0U)
        return K_ERR_CAP_DENIED;
    return K_OK;
}

/* Runs on the program's CPU. */
static kstatus_t create_image_here(const program_spec_t *spec, capability_table_t *launcher,
                                   bh_process_t **out, bh_process_image_result_t *result) {
    bh_user_image_result_t loaded;
    kstatus_t status = create_program(spec, out, &loaded);
    if (status != K_OK) return status;
    bh_process_t *child = *out;
    status = share_process(child, &loaded, launcher, &result->process_cap);
    if (status != K_OK) {
        destroy_program(child);
        return status;
    }
    result->process_id = child->process_id;
    result->thread_id = child->main_thread->thread_id;
    result->entry_point = loaded.entry_point;
    result->reserved = child->owner_core_id;

    bharat_user_startup_t *startup = startup_of(child);
    uint32_t event_send = 0;
    uint32_t event_recv = 0;
    if (startup &&
        ipc_endpoint_create(child->security_sandbox_ctx, &event_send, &event_recv) == IPC_OK) {
        startup->bootstrap.system_control_endpoint = event_send;
    }
    return K_OK;
}

/* bytes: size bytes of kernel memory */
static kstatus_t copy_image(uint8_t *bytes, uint64_t address, size_t size) {
    /* Each fault-safe copy is page-bounded; usercopy deliberately rejects
     * a single copy exceeding its small-buffer limit. */
    const uint32_t begun = sched_begin_long_work();
    bh_status_t copied = BH_OK;
    for (size_t offset = 0; offset < size && copied == BH_OK; offset += PAGE_SIZE) {
        const size_t amount = size - offset < PAGE_SIZE ? size - offset : PAGE_SIZE;
        copied = bh_copy_from_user(bytes + offset,
                                   (const void *)(uintptr_t)(address + offset), amount);
        sched_pause_long_work();
    }
    sched_end_long_work(begun);
    return copied == BH_OK ? K_OK : bh_status_to_kstatus(copied);
}

/* Creates the program on this CPU, and tells the launcher at result about it. */
static kstatus_t create_on_cpu(bh_process_t *parent, const program_spec_t *spec, uint32_t cpu,
                               uintptr_t result_address) {
    capability_table_t *table = parent->security_sandbox_ctx;
    bh_process_t *child = NULL;
    bh_process_image_result_t result = {0};
    const uint32_t home = hal_cpu_get_id();
    kstatus_t status = go_to_cpu(cpu);
    if (status == K_OK) {
        status = create_image_here(spec, table, &child, &result);
        (void)go_to_cpu(home);
    }
    if (status != K_OK) return status;
    status = bh_status_to_kstatus(
        bh_copy_to_user((void *)result_address, &result, sizeof(result)));
    if (status != K_OK) {
        (void)close_capability(table, result.process_cap);
        (void)go_to_cpu(cpu);
        destroy_program(child);
        (void)go_to_cpu(home);
        return status;
    }
    __atomic_store_n(&child->launching, false, __ATOMIC_RELEASE);
    return K_OK;
}

static kstatus_t create_image(bh_process_t *parent, uintptr_t opcode, uintptr_t arg0, uintptr_t arg1) {
    uint32_t cpu = 0;
    const uintptr_t personality = opcode >> BH_BOOTSTRAP_PERSONALITY_SHIFT;
    if (personality > BH_PERSONALITY_MAX) return K_ERR_INVALID_ARG;
    bh_process_image_request_t req;
    bh_status_t copy = bh_copy_from_user(&req, (const void *)arg0, sizeof(req));
    if (copy != BH_OK) return bh_status_to_kstatus(copy);
    if (req.version != BH_BOOTSTRAP_SERVICE_ABI || !req.image_size ||
        req.image_size > BH_BOOTSTRAP_IMAGE_MAX || req.image_address > UINTPTR_MAX ||
        req.image_size > UINTPTR_MAX - req.image_address ||
        req.priority > SCHED_MAX_PRIORITY || req.name[31] != 0)
        return K_ERR_INVALID_ARG;
    if (req.priority > parent->priority_limit) return K_ERR_CAP_DENIED;
    kstatus_t status = program_home(parent, opcode, req.priority, &cpu);
    if (status != K_OK) return status;
    copy = bh_user_range_validate((void *)arg1, sizeof(bh_process_image_result_t), BH_USER_ACCESS_WRITE);
    if (copy != BH_OK) return bh_status_to_kstatus(copy);
    void *bytes = kmalloc(req.image_size);
    if (!bytes) return K_ERR_NO_MEMORY;
    const program_spec_t spec = {.name = req.name, .image = {.bytes = bytes, .size = req.image_size, .name = req.name},
                           .priority = req.priority, .cpu_limit = parent->cpu_limit,
                           .starter = parent->account,
                           .personality = (bh_personality_id_t)personality};
    status = copy_image(bytes, req.image_address, req.image_size);
    if (status == K_OK) status = create_on_cpu(parent, &spec, cpu, arg1);
    kfree(bytes);
    return status;
}

/* --- Executable images --- */

static bool personality_runs(uint32_t kind) {
    if (kind == BH_PERSONALITY_NATIVE) return true;
    if (kind > BH_PERSONALITY_MAX) return false;
    const personality_ops_t *ops = bh_personality_registry_get_ops((bh_personality_kind_t)kind);
    return ops && ops->prepare_start;
}

/* With one reference to the image */
static kstatus_t executable_from_memory(bh_process_t *parent, const bh_executable_request_t *req,
                                        executable_image_t **out) {
    if (req->size == 0U || req->address > UINTPTR_MAX || req->size > UINTPTR_MAX - req->address)
        return K_ERR_INVALID_ARG;
    if (req->size > EXECUTABLE_MAX_BYTES) return K_ERR_OVERFLOW;
    const size_t size = (size_t)req->size;
    uint64_t memory = 0U;
    kstatus_t status = bh_memory_object_alloc(
        parent->account, (size + PAGE_SIZE - 1U) & ~(size_t)(PAGE_SIZE - 1U), &memory);
    if (status != K_OK) return status;
    uint8_t *bytes = bh_memory_object_address(memory);
    status = copy_image(bytes, req->address, size);
    /* Checked after the copy, so the caller cannot change it in between */
    if (status == K_OK)
        status = executable_image_create(parent->account, (bh_personality_kind_t)req->kind,
                                         parent->addr_space, bytes, size, memory, req->name, out);
    if (status != K_OK) bh_memory_object_release(memory);
    return status;
}

static kstatus_t executable_from_module(bh_process_t *parent, const bh_executable_request_t *req,
                                        executable_image_t **out) {
    if (req->address != 0U || req->size != 0U || req->name[0] == 0) return K_ERR_INVALID_ARG;
    const boot_module_t *module = find_module(req->name);
    if (!module || module->size == 0U) return K_ERR_NOT_FOUND;
    return executable_image_create(parent->account, (bh_personality_kind_t)req->kind,
                                   parent->addr_space, physmap_phys_to_virt(module->phys_start),
                                   module->size, 0U, req->name, out);
}

static kstatus_t create_executable(bh_process_t *parent, uintptr_t arg0, uintptr_t arg1) {
    bh_executable_request_t req;
    const bh_status_t copied = bh_copy_from_user(&req, (const void *)arg0, sizeof(req));
    if (copied != BH_OK) return bh_status_to_kstatus(copied);
    if (req.version != BH_EXECUTABLE_ABI_VERSION || req.struct_size != sizeof(req) ||
        req.name[sizeof(req.name) - 1U] != 0) return K_ERR_INVALID_ARG;
    if (!personality_runs(req.kind)) return K_ERR_UNSUPPORTED;
    executable_image_t *image = NULL;
    kstatus_t status = K_ERR_INVALID_ARG;
    if (req.source == BH_EXECUTABLE_FROM_MODULE)
        status = executable_from_module(parent, &req, &image);
    else if (req.source == BH_EXECUTABLE_FROM_MEMORY)
        status = executable_from_memory(parent, &req, &image);
    if (status != K_OK) return status;

    capability_table_t *table = parent->security_sandbox_ctx;
    bh_executable_result_t result = {0};
    if (cap_table_grant(table, CAP_TYPE_EXECUTABLE, (uint64_t)(uintptr_t)image,
                        CAP_RIGHT_EXECUTE | CAP_RIGHT_DELEGATE, &result.executable_cap) != 0)
        status = K_ERR_NO_RESOURCES;
    /* From here on only the capability keeps the image */
    executable_image_release((uint64_t)(uintptr_t)image);
    if (status != K_OK) return status;
    status = bh_status_to_kstatus(bh_copy_to_user((void *)arg1, &result, sizeof(result)));
    if (status != K_OK) (void)close_capability(table, result.executable_cap);
    return status;
}

static kstatus_t start_executable(bh_process_t *parent, uintptr_t opcode, uintptr_t arg0,
                                  uintptr_t arg1) {
    uint32_t cpu = 0;
    if ((opcode >> BH_BOOTSTRAP_PERSONALITY_SHIFT) != 0U) return K_ERR_INVALID_ARG;
    bh_executable_start_t req;
    bh_status_t copied = bh_copy_from_user(&req, (const void *)arg0, sizeof(req));
    if (copied == BH_OK)
        copied = bh_user_range_validate((void *)arg1, sizeof(bh_process_image_result_t),
                                        BH_USER_ACCESS_WRITE);
    if (copied != BH_OK) return bh_status_to_kstatus(copied);
    if (req.version != BH_EXECUTABLE_ABI_VERSION || req.struct_size != sizeof(req) ||
        req.priority > SCHED_MAX_PRIORITY || req.name[sizeof(req.name) - 1U] != 0)
        return K_ERR_INVALID_ARG;
    if (req.priority > parent->priority_limit) return K_ERR_CAP_DENIED;
    kstatus_t status = program_home(parent, opcode, req.priority, &cpu);
    if (status != K_OK) return status;
    const executable_image_t *image;
    status = find_executable(parent->security_sandbox_ctx, req.executable_cap, CAP_RIGHT_EXECUTE,
                             &image);
    if (status != K_OK) return status;
    /* Another thread of the launcher may close the capability meanwhile */
    executable_image_acquire((uint64_t)(uintptr_t)image);
    const program_spec_t spec = {
        .name = req.name, .image = {.bytes = image->bytes, .size = image->size, .name = req.name},
        .priority = req.priority, .cpu_limit = parent->cpu_limit, .starter = parent->account,
        .personality = image->personality};
    status = create_on_cpu(parent, &spec, cpu, arg1);
    executable_image_release((uint64_t)(uintptr_t)image);
    return status;
}

typedef struct {
    program_spec_t spec;
    capability_table_t *launcher;
    uint32_t service_id;
    bool delegate_launch;
    bool has_namesvc;
    bh_cap_locator_t namesvc;
    bh_cap_locator_t event;
    uint32_t event_send;
    bh_process_t *child;
    bh_bootstrap_launch_result_t result;
} launch_t;

/* Runs on the program's CPU. On failure the launcher still has to drop what result names. */
static kstatus_t launch_here(launch_t *launch) {
    bh_user_image_result_t loaded;
    kstatus_t status = create_program(&launch->spec, &launch->child, &loaded);
    if (status != K_OK) return status;
    bh_process_t *child = launch->child;
    bharat_user_startup_t *startup = startup_of(child);
    if (!startup) return K_ERR_VM_UNMAPPED;
    uint32_t service_send = (uint32_t)startup->bootstrap.namesvc_endpoint;
    uint32_t received = 0;
    if (launch->has_namesvc) {
        /* Discovery SEND authority is delegated, never copied as a local ID. A program
         * that launches others passes it on to them. */
        status = give_endpoint(child, &launch->namesvc,
            launch->delegate_launch ? CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_DELEGATE
                                    : CAP_RIGHT_ENDPOINT_SEND, &received, &startup);
        if (status != K_OK) return status;
        startup->bootstrap.namesvc_endpoint = received;
    }
    status = share_capability(child->security_sandbox_ctx, launch->launcher, service_send,
                              CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_DELEGATE,
                              &launch->result.service_send_cap);
    if (status != K_OK) return status;
    status = give_endpoint(child, &launch->event, CAP_RIGHT_ENDPOINT_SEND, &received, &startup);
    if (status != K_OK) return status;
    startup->bootstrap.system_control_endpoint = received;
    name_service(child, startup, launch->service_id);
    /* The launcher's own send handle stays private to it until it reaps the program:
     * revoking it would revoke the program's. */
    child->launch_event_cap = launch->event_send;
    launch->result.process_id = child->process_id;
    launch->result.reserved = child->owner_core_id;
    status = share_process(child, &loaded, launch->launcher, &launch->result.process_cap);
    return status == K_OK ? sched_prepare(child->main_thread) : status;
}

#if defined(BHARAT_SCHED_BUDGET_REQUIRED)
/* Whether the product trusts this boot module with a priority that needs no budget */
static bool is_system_module(const char *name) {
    const char *at = BHARAT_SCHED_SYSTEM_MODULES;
    while (*at != 0) {
        uint32_t i = 0U;
        while (name[i] != 0 && name[i] == at[i]) ++i;
        if (name[i] == 0 && (at[i] == 0 || at[i] == ';')) return true;
        while (*at != 0 && *at++ != ';') {}
    }
    return false;
}
#endif

/* What a boot module starts with. It is also the most that the module may choose or give. */
static uint32_t module_priority(const bh_process_t *launcher, const char *name) {
    uint32_t most = BH_PROCESS_PRIORITY_SYSTEM;
#if defined(BHARAT_SCHED_BUDGET_REQUIRED)
    if (launcher->priority_limit < most || !is_system_module(name))
        most = SCHED_PRIORITY_WITHOUT_BUDGET;
#else
    (void)name;
#endif
    return launcher->priority_limit < most ? launcher->priority_limit : most;
}

static kstatus_t launch_module(bh_process_t *parent, const capability_entry_t *authority,
                               uintptr_t opcode, uintptr_t arg0, uintptr_t arg1) {
    uint32_t cpu = 0;
    if ((opcode >> BH_BOOTSTRAP_PERSONALITY_SHIFT) != 0U) return K_ERR_INVALID_ARG;
    bh_bootstrap_launch_request_t req;
    bh_status_t copy = bh_copy_from_user(&req, (const void *)arg0, sizeof(req));
    if (copy != BH_OK) return bh_status_to_kstatus(copy);
    copy = bh_user_range_validate((void *)arg1, sizeof(bh_bootstrap_launch_result_t), BH_USER_ACCESS_WRITE);
    if (copy != BH_OK) return bh_status_to_kstatus(copy);
    if (req.version != BH_BOOTSTRAP_SERVICE_ABI || req.service_id == 0 ||
        req.delegate_launch > 1 || req.module_name[0] == 0 || req.module_name[31] != 0)
        return K_ERR_INVALID_ARG;
    const uint32_t priority = module_priority(parent, req.module_name);
    kstatus_t status = program_home(parent, opcode, priority, &cpu);
    if (status != K_OK) return status;
    /* The loader gives an authorized launcher LAUNCH/BIND/DELEGATE. Never
     * amplify the caller's bootstrap authority when creating that child. */
    const cap_rights_mask_t delegated_authority = CAP_RIGHT_BOOTSTRAP_BIND | CAP_RIGHT_DELEGATE;
    if (req.delegate_launch && (authority->rights & delegated_authority) != delegated_authority)
        return K_ERR_CAP_DENIED;
    /* A program without a discovery endpoint is the first discovery server: its own
     * endpoint is returned to the caller. BOOTSTRAP_BIND is distinct from ordinary
     * SEND delegation. */
    if (req.namesvc_cap == 0U && !(authority->rights & CAP_RIGHT_BOOTSTRAP_BIND))
        return K_ERR_CAP_DENIED;
    const boot_module_t *module = find_module(req.module_name);
    if (!module) return K_ERR_NOT_FOUND;

    bool is_flash_xip = false;
    if ((module->flags & BH_BOOT_MOD_FLAG_FLASH_XIP) != 0U &&
        BHARAT_CONFIG_FLASH_XIP_BASE != 0ULL &&
        BHARAT_CONFIG_FLASH_XIP_SIZE != 0ULL &&
        module->phys_start >= BHARAT_CONFIG_FLASH_XIP_BASE &&
        module->size > 0ULL &&
        module->size <= BHARAT_CONFIG_FLASH_XIP_SIZE &&
        (module->phys_start - BHARAT_CONFIG_FLASH_XIP_BASE) <=
            (BHARAT_CONFIG_FLASH_XIP_SIZE - module->size)) {
        is_flash_xip = true;
    }

    capability_table_t *table = parent->security_sandbox_ctx;
    launch_t launch = {
        .spec = {.name = req.module_name,
                 .image = {.bytes = physmap_phys_to_virt(module->phys_start),
                           .size = module->size, .image_id = req.service_id,
                           .flags = (req.delegate_launch ? BH_USER_IMAGE_BOOTSTRAP_AUTHORITY : 0) |
                                    (is_flash_xip ? BH_USER_IMAGE_XIP_TRUSTED : 0),
                           .backing = is_flash_xip ? BH_IMAGE_BACKING_FLASH_XIP : BH_IMAGE_BACKING_RAM_COPIED,
                           .flash_base = is_flash_xip ? (uintptr_t)module->phys_start : 0U,
                           .flash_size = is_flash_xip ? (size_t)module->size : 0U},
                 .priority = priority, .cpu_limit = parent->cpu_limit,
                 .starter = parent->account},
        .launcher = table,
        .service_id = req.service_id,
        .delegate_launch = req.delegate_launch != 0U,
        .has_namesvc = req.namesvc_cap != 0U,
    };
    if (launch.has_namesvc) {
        status = offer_endpoint(table, req.namesvc_cap, CAP_RIGHT_ENDPOINT_SEND,
            launch.delegate_launch ? CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_DELEGATE
                                   : CAP_RIGHT_ENDPOINT_SEND, &launch.namesvc);
        if (status != K_OK) return status;
    }
    if (ipc_endpoint_create(table, &launch.event_send, &launch.result.event_receive_cap) != IPC_OK)
        return K_ERR_NO_RESOURCES;
    status = offer_endpoint(table, launch.event_send, CAP_RIGHT_ENDPOINT_SEND,
                            CAP_RIGHT_ENDPOINT_SEND, &launch.event);

    uint32_t home = hal_cpu_get_id();
    if (status == K_OK) status = go_to_cpu(cpu);
    if (status == K_OK) {
        status = launch_here(&launch);
        (void)go_to_cpu(home);
    }
    /* The caller learns of the program before it can run. */
    if (status == K_OK)
        status = bh_status_to_kstatus(bh_copy_to_user((void *)arg1, &launch.result, sizeof(launch.result)));
    if (status == K_OK) status = sched_start_prepared(launch.child->main_thread);
    if (status == K_OK) {
        __atomic_store_n(&launch.child->launching, false, __ATOMIC_RELEASE);
        return K_OK;
    }

    if (launch.result.process_cap) (void)close_capability(table, launch.result.process_cap);
    if (launch.result.service_send_cap) (void)close_capability(table, launch.result.service_send_cap);
    (void)close_capability(table, launch.result.event_receive_cap);
    (void)close_capability(table, launch.event_send);
    if (launch.child) {
        (void)go_to_cpu(cpu);
        destroy_program(launch.child);
        (void)go_to_cpu(home);
    }
    return status;
}

static kstatus_t invoke_own_threads(bh_process_t *self, uint32_t opcode, uintptr_t arg0,
                                    uintptr_t arg1) {
    const uint64_t thread_id = (uint32_t)arg0 | (uint64_t)(uint32_t)arg1 << 32;
    switch (opcode) {
    case BH_PROCESS_OP_START_THREAD: return user_thread_start(self, arg0, arg1);
    case BH_PROCESS_OP_HAS_THREAD: return user_thread_exists(self, thread_id);
    case BH_PROCESS_OP_WAIT_THREAD: return user_thread_wait_for_end(self, thread_id);
    default: return K_ERR_INVALID_ARG;
    }
}

/* What a thread does on the CPU that it is on: waiting for a word and waking who waits, by far
 * the most frequent, and setting its own register */
static bool is_local_operation(uintptr_t opcode) {
    return opcode == BH_PROCESS_OP_WAIT_WORD || opcode == BH_PROCESS_OP_WAKE_WORD ||
           opcode == BH_PROCESS_OP_LOCK_WORD || opcode == BH_PROCESS_OP_UNLOCK_WORD ||
           opcode == BH_PROCESS_OP_SET_THREAD_POINTER;
}

/* Whether the program may do this with its own threads. Looks at the capability as the CPU may
 * use it that the caller is on, which may take the caller home. */
static kstatus_t check_own_process(const bh_process_t *self, uint32_t cap_id) {
    capability_table_t *table = self->security_sandbox_ctx;
    capability_entry_t entry;
    kstatus_t status = cap_use_here(&table, &cap_id);
    if (status != K_OK) return status;
    const cap_validation_request_t request = {
        .cap_id = cap_id, .expected_object_type = CAP_TYPE_PROCESS,
        .required_rights = CAP_RIGHT_RESOURCE_ALLOC, .requester_pid = self->process_id,
        .expected_generation = bh_cap_generation(cap_id)};
    status = cap_validate_ex(table, &request, &entry);
    if (status != K_OK) return status;
    return entry.object_ref == (uint64_t)(uintptr_t)self ? K_OK : K_ERR_CAP_OWNERSHIP;
}

static kstatus_t invoke_local_operation(bh_process_t *self, uintptr_t opcode, uintptr_t arg0,
                                        uintptr_t arg1) {
    if (opcode == BH_PROCESS_OP_SET_THREAD_POINTER) return sched_set_thread_pointer(arg0);
    if (opcode == BH_PROCESS_OP_WAIT_WORD) return user_thread_wait_word(arg0);
    if (opcode == BH_PROCESS_OP_LOCK_WORD) return user_thread_lock_word(self, arg0);
    if (arg0 % sizeof(uint32_t) != 0U) return K_ERR_INVALID_ARG;
    if (opcode == BH_PROCESS_OP_UNLOCK_WORD)
        return arg1 == 0U ? user_thread_unlock_word(self, arg0) : K_ERR_INVALID_ARG;
    (void)thread_wake(self, THREAD_WAIT_WORD, arg0, UINT32_MAX, (uint32_t)arg1);
    return K_OK;
}

/* Except for programs on other CPUs, all objects are owned by the calling core. No kernel service graph or READY
 * state is maintained: readiness travels on child-specific userspace IPC. */
int cap_invoke(uintptr_t cap_id, uintptr_t opcode, uintptr_t arg0, uintptr_t arg1) {
    bh_process_t *parent = sched_current_process();
    if (!parent || !parent->security_sandbox_ctx || cap_id > UINT32_MAX)
        return K_ERR_CAP_INVALID;
    capability_table_t *parent_table = parent->security_sandbox_ctx;
    if (is_local_operation(opcode)) {
        const kstatus_t allowed = check_own_process(parent, (uint32_t)cap_id);
        return allowed == K_OK ? invoke_local_operation(parent, opcode, arg0, arg1) : allowed;
    }
    if (opcode == BH_MEMORY_OP_WAIT)
        return bh_memory_object_wait(parent, (uint32_t)cap_id, arg0);
    if (opcode == BH_MEMORY_OP_WAKE)
        return bh_memory_object_wake(parent, (uint32_t)cap_id, arg0, (uint32_t)arg1);
    /* All else changes the CSpace, or something that has one owner */
    const kstatus_t at_home = cap_go_home(parent_table);
    if (at_home != K_OK) return at_home;
    if (opcode == BH_CAP_OP_SAME_OBJECT)
        return cap_same_object_invoke(parent_table, parent->process_id, (uint32_t)cap_id, arg0, arg1);
    capability_entry_t dispatch_cap;
    cap_validation_request_t dispatch_req = {
        .cap_id = (uint32_t)cap_id, .expected_object_type = CAP_TYPE_NONE,
        .requester_pid = parent->process_id,
        .expected_generation = bh_cap_generation((uint32_t)cap_id)
    };
    kstatus_t dispatch_status = cap_validate_ex(parent_table, &dispatch_req, &dispatch_cap);
    if (dispatch_status == K_ERR_CAP_REVOKED && opcode == BH_CAP_OP_CLOSE)
        return close_capability(parent_table, (uint32_t)cap_id); /* an unfinished close */
    if (dispatch_status != K_OK) return dispatch_status;
    if (dispatch_cap.type == CAP_TYPE_ENDPOINT) {
        if (opcode == BH_ENDPOINT_OP_CLOSE) {
            if ((dispatch_cap.rights & CAP_RIGHT_ENDPOINT_RECEIVE) != 0U) {
                (void)ipc_endpoint_owner_close(parent_table, (uint32_t)cap_id);
            }
            return close_capability(parent_table, (uint32_t)cap_id);
        }
        if (opcode == BH_ENDPOINT_OP_CANCEL_WAITER) {
            extern bh_thread_t *sched_find_thread_by_id(uint64_t tid);
            bh_thread_t *target = (arg0 != 0U)
                ? sched_find_thread_by_id((uint64_t)arg0)
                : sched_current_thread();
            if (!target) return K_ERR_BAD_THREAD;
            return ipc_endpoint_cancel_waiter(dispatch_cap.object_ref, target, IPC_ERR_CANCELLED) == IPC_OK
                ? K_OK : K_ERR_NOT_FOUND;
        }
        if (opcode == BH_ENDPOINT_OP_PROBE) return ipc_endpoint_probe(dispatch_cap.object_ref);
        return K_ERR_UNSUPPORTED;
    }
    if (dispatch_cap.type == CAP_TYPE_MEMORY) {
        if (opcode == BH_DEVICE_OP_NOTIFY_INTERRUPT)
            return notify_device_interrupt(parent_table, &dispatch_cap, arg0);
        if (opcode == BH_MEMORY_OP_DERIVE)
            return bh_memory_object_derive(parent_table, &dispatch_cap, (uint32_t)cap_id, arg0, arg1);
        if (opcode != BH_CAP_OP_CLOSE) return K_ERR_UNSUPPORTED;
        return close_capability(parent_table, (uint32_t)cap_id);
    }
    if (dispatch_cap.type == CAP_TYPE_EXECUTABLE)
        return opcode == BH_CAP_OP_CLOSE ? close_capability(parent_table, (uint32_t)cap_id)
                                         : K_ERR_UNSUPPORTED;
    if (dispatch_cap.type == CAP_TYPE_PROCESS && opcode == BH_MEMORY_OP_CREATE) {
        if (dispatch_cap.object_ref != (uint64_t)(uintptr_t)parent) return K_ERR_CAP_OWNERSHIP;
        if ((dispatch_cap.rights & CAP_RIGHT_RESOURCE_ALLOC) == 0U) return K_ERR_CAP_DENIED;
        return bh_memory_object_create(parent_table, arg0, arg1);
    }
    if (dispatch_cap.type == CAP_TYPE_PROCESS &&
        opcode >= BH_PROCESS_OP_START_THREAD && opcode <= BH_PROCESS_OP_SET_THREAD_POINTER) {
        if (dispatch_cap.object_ref != (uint64_t)(uintptr_t)parent) return K_ERR_CAP_OWNERSHIP;
        if ((dispatch_cap.rights & CAP_RIGHT_RESOURCE_ALLOC) == 0U) return K_ERR_CAP_DENIED;
        return invoke_own_threads(parent, opcode, arg0, arg1);
    }
    /* A program needs no right to end itself, only its own capability */
    if (dispatch_cap.type == CAP_TYPE_PROCESS && opcode == BH_PROCESS_OP_EXIT) {
        if (dispatch_cap.object_ref != (uint64_t)(uintptr_t)parent) return K_ERR_CAP_OWNERSHIP;
        user_process_exit(parent, (int32_t)arg0);
    }
    if (dispatch_cap.type == CAP_TYPE_PROCESS) {
        if ((opcode >= BH_VM_OP_PROCESS_MAP && opcode <= BH_VM_OP_PROCESS_QUERY) ||
            opcode == BH_VM_OP_PROCESS_RESERVE)
            return vm_process_space_invoke(&dispatch_cap, opcode, arg0, arg1);
        /* The process exists as long as the capability, and its identity never changes. */
        if (opcode == BH_ENDPOINT_OP_PROBE) return K_OK;
        if (opcode == BH_PROCESS_OP_IS) {
            const bh_process_t *named = (const bh_process_t *)(uintptr_t)dispatch_cap.object_ref;
            return named && (uint32_t)named->object_id == arg0 &&
                   (uint32_t)(named->object_id >> 32) == arg1 ? K_OK : K_ERR_CAP_OWNERSHIP;
        }
        /* On the caller's own process this number is BH_VM_OP_CREATE. */
        if (opcode == BH_CAP_OP_CLOSE && dispatch_cap.object_ref != (uint64_t)(uintptr_t)parent)
            return close_capability(parent_table, (uint32_t)cap_id);
    }
    if (dispatch_cap.type == CAP_TYPE_VM_SPACE ||
        (dispatch_cap.type == CAP_TYPE_PROCESS && opcode == BH_VM_OP_CREATE))
        return vm_space_cap_invoke(cap_id, opcode, arg0, arg1);
    if (dispatch_cap.type == CAP_TYPE_PROCESS &&
        ((opcode >= BH_PROCESS_OP_START && opcode <= BH_PROCESS_OP_TERMINATE) ||
         opcode == BH_PROCESS_OP_SET_MEMORY_LIMIT || opcode == BH_PROCESS_OP_QUERY_MEMORY ||
         opcode == BH_PROCESS_OP_SET_OBJECT_LIMITS || opcode == BH_PROCESS_OP_QUERY_OBJECTS ||
         opcode == BH_PROCESS_OP_RESERVE_OBJECTS || opcode == BH_PROCESS_OP_SET_BUDGET ||
         opcode == BH_PROCESS_OP_END_PERIOD ||
         opcode == BH_PROCESS_OP_QUERY_EXIT || opcode == BH_PROCESS_OP_NOTIFY_EXIT ||
         opcode == BH_PROCESS_OP_OFFER_EXECUTABLE || opcode == BH_PROCESS_OP_SET_COPY_STRATEGY ||
         opcode == BH_PROCESS_OP_PLACE || opcode == BH_PROCESS_OP_BIND_NAMESVC)) {
        return invoke_process(parent, &dispatch_cap, (uint32_t)cap_id, opcode, arg0, arg1);
    }
    capability_entry_t authority;
    if (cap_table_lookup(parent_table, (uint32_t)cap_id, CAP_TYPE_BOOTSTRAP,
                         CAP_RIGHT_BOOTSTRAP_LAUNCH, &authority) != 0)
        return K_ERR_CAP_DENIED;
    if (authority.object_ref != (uint64_t)(uintptr_t)parent ||
        parent->owner_core_id != hal_cpu_get_id()) return K_ERR_CAP_OWNERSHIP;
    if (opcode == BH_BOOTSTRAP_OP_PROBE) return K_OK;
    if (opcode == BH_BOOTSTRAP_OP_TAKE_DISPLAY) {
#if BHARAT_BOOT_GUI
        return bh_display_take(parent_table, arg1);
#else
        return K_ERR_NOT_FOUND;
#endif
    }
    if (opcode >= BH_BOOTSTRAP_OP_QUERY_SYSTEM && opcode <= BH_BOOTSTRAP_OP_QUERY_BOOT_EVENT)
        return bh_system_query((uint32_t)opcode, arg0, arg1);
    if (opcode == BH_BOOTSTRAP_OP_TAKE_INPUT_DEVICE) {
#if BHARAT_BOOT_GUI
        return bh_input_device_take(parent_table, arg1);
#else
        return K_ERR_NOT_FOUND;
#endif
    }
    if (opcode == BH_BOOTSTRAP_OP_TAKE_GPU) {
#if BHARAT_BOOT_GUI
        return bh_gpu_take(parent_table, arg1);
#else
        return K_ERR_NOT_FOUND;
#endif
    }
    if (opcode >= BH_BOOTSTRAP_OP_ARM_WATCHDOG && opcode <= BH_BOOTSTRAP_OP_QUERY_WATCHDOG) {
        if ((authority.rights & CAP_RIGHT_BOOTSTRAP_WATCHDOG) == 0U) return K_ERR_CAP_DENIED;
#if defined(BHARAT_ENABLE_WATCHDOG)
        return bh_system_watchdog_invoke(opcode, arg0, arg1);
#else
        return K_ERR_NOT_FOUND;
#endif
    }
    if (opcode == BH_BOOTSTRAP_OP_GET_MODULE) {
        bh_bootstrap_module_request_t req;
        bh_status_t copy = bh_copy_from_user(&req, (const void *)arg0, sizeof(req));
        if (copy != BH_OK) return bh_status_to_kstatus(copy);
        copy = bh_user_range_validate((void *)arg1, sizeof(bh_bootstrap_module_result_t), BH_USER_ACCESS_WRITE);
        if (copy != BH_OK) return bh_status_to_kstatus(copy);

        if (req.version != BH_BOOTSTRAP_SERVICE_ABI || req.module_name[0] == 0 || req.module_name[31] != 0) {
            return K_ERR_INVALID_ARG;
        }

        const boot_module_t *module = find_module(req.module_name);
        if (!module || module->size == 0) return K_ERR_NOT_FOUND;
        const uint32_t module_idx = (uint32_t)(module - g_boot_info->modules);

        address_space_t *aspace = parent->addr_space;
        if (!aspace || !aspace->prot_domain) {
            return K_ERR_BAD_STATE;
        }

        phys_addr_t paddr_start = module->phys_start & ~(PAGE_SIZE - 1U);
        size_t offset_in_page = module->phys_start & (PAGE_SIZE - 1U);
        size_t aligned_len = ((module->size + offset_in_page) + PAGE_SIZE - 1U) & ~(PAGE_SIZE - 1U);

        uintptr_t cand_va = 0;
        kstatus_t found = aspace_find_free_from(aspace, 0x20000000U, aligned_len, &cand_va);
        if (found != K_OK) return found;

        for (size_t off = 0; off < aligned_len; off += PAGE_SIZE) {
            int mret = prot_domain_map_region(aspace->prot_domain,
                                              cand_va + off,
                                              paddr_start + off,
                                              PAGE_SIZE,
                                              VM_PROT_READ | VM_PROT_USER);
            if (mret != 0) {
                if (off > 0) {
                    prot_domain_unmap_region(aspace->prot_domain, cand_va, off);
                }
                return K_ERR_NO_MEMORY;
            }
        }

        int astatus = aspace_region_reserve(aspace, cand_va, aligned_len,
                                            VM_PROT_READ | VM_PROT_USER, 0, VM_INHERIT_NONE, NULL);
        if (astatus != K_OK) {
            prot_domain_unmap_region(aspace->prot_domain, cand_va, aligned_len);
            return astatus;
        }

        bh_bootstrap_module_result_t result = {
            .image_address = cand_va + offset_in_page,
            .image_size = module->size,
            .module_id = module_idx,
            .reserved = 0,
        };

        return bh_status_to_kstatus(bh_copy_to_user((void *)arg1, &result, sizeof(result)));
    }
    if (opcode == BH_BOOTSTRAP_OP_CREATE_EXECUTABLE) return create_executable(parent, arg0, arg1);
    const uintptr_t operation = opcode & ((1U << BH_BOOTSTRAP_ON_CPU_SHIFT) - 1U);
    if (operation == BH_BOOTSTRAP_OP_CREATE_IMAGE) return create_image(parent, opcode, arg0, arg1);
    if (operation == BH_BOOTSTRAP_OP_START_EXECUTABLE)
        return start_executable(parent, opcode, arg0, arg1);
    if (operation == BH_BOOTSTRAP_OP_LAUNCH) return launch_module(parent, &authority, opcode, arg0, arg1);
    return K_ERR_UNSUPPORTED;
}
