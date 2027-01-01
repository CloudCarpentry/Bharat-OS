#ifndef BHARAT_MEMORY_LIMIT_CHECK_H
#define BHARAT_MEMORY_LIMIT_CHECK_H

#include <shared_memory_check.h>
#include <bharat/memory/hmem.h>
#include <bharat/uapi/syscall/bh_syscall_numbers.h>

/*
 * A program takes all the memory, endpoints and programs that it can get. It must stop
 * at the limit that its creator set, the creator must still get memory meanwhile, and
 * everything must be there again after the program was ended. Both sides are here, because
 * init and rt-supervisor each start another program for this.
 */

#define BH_LIMIT_BLOCK 0x10000U /* the smallest that an MPU build gives */
#define BH_LIMIT_BLOCKS 2U
/* What the limit leaves besides the blocks: for a page of capabilities */
#define BH_LIMIT_REST 0x2000U
/* Every mapping this far apart needs a page table of its own */
#define BH_LIMIT_FAR 0x400000U
/* Besides those that the program has when it starts */
#define BH_LIMIT_ENDPOINTS 3U
#define BH_LIMIT_PROCESSES 1U
#define BH_LIMIT_FAR_MAPPINGS ((BH_LIMIT_BLOCKS * BH_LIMIT_BLOCK + BH_LIMIT_REST) / 0x1000U)

enum {
    BH_LIMIT_MSG_GO = 21, /* the limit is set */
    BH_LIMIT_MSG_FULL,    /* the program holds all that it can get */
};

static inline bool bh_limit_query(uint32_t process_cap, bh_process_memory_t *out) {
    return bh_shared_invoke(process_cap, BH_PROCESS_OP_QUERY_MEMORY, 0, out) == 0 &&
           out->version == BH_PROCESS_MEMORY_ABI_VERSION && out->struct_size == sizeof(*out);
}

static inline bool bh_limit_set(uint32_t process_cap, uint64_t limit) {
    const bh_process_memory_t request = {.version = BH_PROCESS_MEMORY_ABI_VERSION,
        .struct_size = sizeof(request), .limit = limit};
    return bh_shared_invoke(process_cap, BH_PROCESS_OP_SET_MEMORY_LIMIT, &request, 0) == 0;
}

static inline bool bh_limit_query_objects(uint32_t process_cap, bh_process_objects_t *out) {
    return bh_shared_invoke(process_cap, BH_PROCESS_OP_QUERY_OBJECTS, 0, out) == 0 &&
           out->version == BH_PROCESS_OBJECTS_ABI_VERSION && out->struct_size == sizeof(*out);
}

static inline bool bh_limit_set_objects(uint32_t process_cap, uint32_t endpoints,
                                        uint32_t processes, uint32_t threads) {
    const bh_process_objects_t request = {.version = BH_PROCESS_OBJECTS_ABI_VERSION,
        .struct_size = sizeof(request), .endpoint_limit = endpoints, .process_limit = processes,
        .thread_limit = threads};
    return bh_shared_invoke(process_cap, BH_PROCESS_OP_SET_OBJECT_LIMITS, &request, 0) == 0;
}

/* ---- The greedy program ---- */

/* What it starts: a program that waits for a message */
typedef struct {
    uint32_t bootstrap_cap;
    uint32_t mode;
    const char *module;
} bh_limit_starts_t;

typedef struct {
    uint32_t send;
    uint32_t receive;
} bh_limit_endpoint_t;

/* How many endpoints it gets until it is refused */
static inline uint32_t bh_limit_take_endpoints(bh_limit_endpoint_t *endpoints) {
    uint32_t count = 0;
    while (count <= BH_LIMIT_ENDPOINTS &&
           ipc_endpoint_create(&endpoints[count].send, &endpoints[count].receive) == 0) ++count;
    return count;
}

static inline bool bh_limit_has_objects(uint32_t process_cap, uint32_t endpoints,
                                        uint32_t processes) {
    bh_process_objects_t now = {0};
    return bh_limit_query_objects(process_cap, &now) && now.endpoints == endpoints &&
           now.processes == processes;
}

static inline bool bh_limit_start(const bh_limit_starts_t *starts,
                                  bh_bootstrap_launch_result_t *out) {
    bh_bootstrap_launch_request_t request = {.version = BH_BOOTSTRAP_SERVICE_ABI,
        .service_id = starts->mode};
    for (uint32_t i = 0; i + 1U < sizeof(request.module_name) && starts->module[i]; ++i)
        request.module_name[i] = starts->module[i];
    return bh_shared_invoke(starts->bootstrap_cap, BH_BOOTSTRAP_OP_LAUNCH, &request, out) == 0;
}

static inline bool bh_limit_end(const bh_bootstrap_launch_result_t *program) {
    if (ipc_endpoint_close(program->service_send_cap) != 0 ||
        bh_shared_invoke(program->process_cap, BH_PROCESS_OP_TERMINATE, 0, 0) != 0) return false;
    for (uint32_t tick = 0; tick < BH_SHARE_TICKS; ++tick) {
        if (bh_shared_invoke(program->process_cap, BH_PROCESS_OP_REAP, 0, 0) == 0)
            return ipc_endpoint_close(program->event_receive_cap) == 0;
        bh_share_sleep();
    }
    return false;
}

/* Returns the step that failed, or 0 */
static inline int32_t bh_limit_use_objects(uint32_t me, const bh_limit_starts_t *starts) {
    bh_limit_endpoint_t endpoints[BH_LIMIT_ENDPOINTS + 1U];
    bh_process_objects_t before = {0};

    if (!bh_limit_query_objects(me, &before) || before.processes != 0U ||
        before.endpoint_limit != before.endpoints + BH_LIMIT_ENDPOINTS ||
        before.process_limit != BH_LIMIT_PROCESSES) return 115;
    if (bh_limit_set_objects(me, before.endpoint_limit, before.process_limit, 1U)) return 116;
#if BH_BUDGET_REQUIRED
    /* The product does not name this module as a system component */
    if (bh_shared_invoke(me, BH_PROCESS_OP_PLACE, (const void *)1,
                         (void *)(uintptr_t)BH_PROCESS_PRIORITY_SYSTEM) !=
        BH_ERR_INSUFFICIENT_RIGHTS) return 128;
#endif

    for (uint32_t round = 0; round < 3U; ++round) {
        if (bh_limit_take_endpoints(endpoints) != BH_LIMIT_ENDPOINTS) return 117;
        if (!bh_limit_has_objects(me, before.endpoint_limit, 0U)) return 118;
        for (uint32_t i = 0; i < BH_LIMIT_ENDPOINTS; ++i) {
            /* It counts until nobody can use it any more */
            if (ipc_endpoint_close(endpoints[i].receive) != 0 ||
                !bh_limit_has_objects(me, before.endpoint_limit - i, 0U)) return 119;
            if (ipc_endpoint_close(endpoints[i].send) != 0) return 120;
        }
        if (!bh_limit_has_objects(me, before.endpoints, 0U)) return 121;

        bh_bootstrap_launch_result_t program = {0};
        bh_bootstrap_launch_result_t refused = {0};
        if (!bh_limit_start(starts, &program)) return 122;
        /* One endpoint for the reports of the program */
        if (bh_limit_start(starts, &refused)) return 123;
        if (!bh_limit_has_objects(me, before.endpoints + 1U, BH_LIMIT_PROCESSES)) return 124;
        if (bh_limit_set_objects(program.process_cap, before.endpoint_limit + 1U, 0U, 1U) ||
            bh_limit_set_objects(program.process_cap, 0U, BH_LIMIT_PROCESSES + 1U, 1U) ||
            bh_limit_set_objects(program.process_cap, 0U, 0U, before.thread_limit + 1U)) return 125;
        if (!bh_limit_end(&program)) return 126;
        if (!bh_limit_has_objects(me, before.endpoints, 0U)) return 127;
    }
    return 0;
}

/* The kernel must not run code of the program with its own rights. */
static inline bool bh_limit_gets_thread(uint32_t process_cap) {
    uint64_t thread_id = 0;
    const bharat_sys_thread_create_args_t args = {.process_cap = process_cap,
        .entry_point = (uintptr_t)bh_share_sleep, .out_tid_ptr = (uintptr_t)&thread_id};
    return bh_syscall(SYSCALL_THREAD_CREATE, (uintptr_t)&args, 0, 0, 0, 0, 0) == 0;
}

/* How many blocks it gets until it is refused */
static inline uint32_t bh_limit_take_blocks(uint32_t process_cap, uint32_t *caps) {
    uint32_t count = 0;
    while (count <= BH_LIMIT_BLOCKS &&
           bh_shared_create(process_cap, BH_LIMIT_BLOCK, &caps[count]) == 0) ++count;
    return count;
}

#if defined(BHARAT_PROFILE_MMU_FULL)
static inline long bh_limit_hmem_create(uint64_t size, bharat_hmem_handle_t *out_handle) {
    bh_hmem_create_args_t args = {
        .struct_size = sizeof(args),
        .desc = {
            .version = BH_HMEM_DESC_VERSION_1,
            .struct_size = sizeof(args.desc),
            .size = size,
            .alignment = 0x1000U,
            .usage_flags = BH_HMEM_USAGE_CPU_READ | BH_HMEM_USAGE_CPU_WRITE,
            .preferred_domain = BH_HMEM_DOMAIN_SYSTEM,
        },
        .rights = BH_HMEM_RIGHT_READ | BH_HMEM_RIGHT_DESTROY,
    };
    const long status = bh_syscall(BH_SYS_HMEM_CREATE, (uintptr_t)&args, 0, 0, 0, 0, 0);
    if (status == 0) *out_handle = args.out_handle;
    return status;
}

static inline long bh_limit_hmem_destroy(bharat_hmem_handle_t handle) {
    return bh_syscall(BH_SYS_HMEM_DESTROY, (uintptr_t)handle, 0, 0, 0, 0, 0);
}
#endif

/* Returns the step that failed, and never returns if all is well: the parent ends it. */
static inline int32_t bh_limit_run_child(const bh_share_child_t *self,
                                         const bh_limit_starts_t *starts) {
    const uint32_t me = self->process_cap;
    uint32_t caps[BH_LIMIT_BLOCKS + 1U];
    uint32_t none = 0;
    bh_process_memory_t before = {0};
    bh_process_memory_t now = {0};

    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, 0)) return 101;
    if (!bh_share_receive(self, BH_LIMIT_MSG_GO, &none)) return 102;
    if (!bh_limit_query(me, &before) || before.used >= before.limit) return 103;
    if (bh_limit_set(me, before.limit) || bh_limit_set(me, before.limit - 1U)) return 104;

#if defined(BHARAT_PROFILE_MMU_FULL)
    bharat_hmem_handle_t hmem = 0;
    if (bh_limit_hmem_create(0x1000U, &hmem) != 0 || hmem == 0U) return 129;
    if (!bh_limit_query(me, &now) || now.used <= before.used || now.used > now.limit)
        return 130;
    if (bh_limit_hmem_destroy(hmem) != 0 || !bh_limit_query(me, &now) ||
        now.used != before.used) return 131;
#endif

    for (uint32_t round = 0; round < 3U; ++round) {
        if (bh_limit_take_blocks(me, caps) != BH_LIMIT_BLOCKS) return 105;
        if (!bh_limit_query(me, &now) || now.used > now.limit ||
            now.used < before.used + BH_LIMIT_BLOCKS * BH_LIMIT_BLOCK) return 106;
#if defined(BHARAT_PROFILE_MMU_FULL)
        hmem = 0;
        if (bh_limit_hmem_create(BH_LIMIT_BLOCK, &hmem) == 0) {
            if (hmem != 0U) (void)bh_limit_hmem_destroy(hmem);
            return 132;
        }
        if (!bh_limit_query(me, &now) || now.used > now.limit) return 133;
#endif
        for (uint32_t i = 0; i < BH_LIMIT_BLOCKS; ++i) {
            if (bh_shared_close(caps[i]) != 0) return 107;
        }
        if (!bh_limit_query(me, &now) || now.used != before.used) return 108;
    }

    /* A single page, mapped at many places, uses up page tables */
    void *address = 0;
    if (bh_shared_create(me, 0x1000U, &caps[0]) != 0) return 109;
    if (bh_shared_map(me, caps[0], BH_SHARE_CHILD_ADDRESS, 0x1000U, BH_SHARE_RW, &address) != 0)
        return 110;
    if ((uintptr_t)address == BH_SHARE_CHILD_ADDRESS) { /* not on an MPU build */
        uint32_t count = 1;
        while (count <= BH_LIMIT_FAR_MAPPINGS &&
               bh_shared_map(me, caps[0], BH_SHARE_CHILD_ADDRESS + count * BH_LIMIT_FAR, 0x1000U,
                             BH_SHARE_RW, &address) == 0) ++count;
        if (count < 8U || count > BH_LIMIT_FAR_MAPPINGS) return 111;
        if (!bh_limit_query(me, &now) || now.used > now.limit) return 112;
    }
    if (bh_shared_close(caps[0]) != 0) return 113;

    const int32_t step = bh_limit_use_objects(me, starts);
    if (step != 0) return step;
    if (bh_limit_gets_thread(me)) return 128;

    bh_limit_endpoint_t endpoints[BH_LIMIT_ENDPOINTS + 1U];
    (void)bh_limit_take_blocks(me, caps);
    (void)bh_limit_take_endpoints(endpoints);
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, BH_LIMIT_MSG_FULL)) return 114;
    for (;;) bh_share_sleep();
}

/* ---- The program that sets the limit ---- */

/* Returns 0, or the step that failed. The other program has ended when it returns 0. */
static inline int32_t bh_limit_run_parent(const bh_share_parent_t *p) {
    bh_process_memory_t own = {0};
    bh_process_memory_t child = {0};
    bh_process_objects_t own_objects = {0};
    bh_process_objects_t objects = {0};
    bh_limit_endpoint_t endpoint = {0};
    uint32_t memory = 0;

    if (!bh_share_child_says(p, 0U)) return 51;
    if (!bh_limit_query(p->self_process_cap, &own) || own.used == 0U || own.used > own.limit)
        return 52;
    if (!bh_limit_query(p->process_cap, &child) || child.used == 0U || child.limit > own.limit)
        return 53;
    /* Nobody can give more than it has */
    if (bh_limit_set(p->process_cap, own.limit + 1U)) return 54;
    if (!bh_limit_set(p->process_cap, child.used + BH_LIMIT_BLOCKS * BH_LIMIT_BLOCK +
                                          BH_LIMIT_REST)) return 55;
    if (!bh_limit_query_objects(p->self_process_cap, &own_objects) ||
        own_objects.endpoints == 0U || own_objects.processes == 0U) return 63;
    /* It has less than the whole table from the start */
    if (!bh_limit_query_objects(p->process_cap, &objects) || objects.endpoints == 0U ||
        objects.endpoint_limit > 64U || objects.process_limit > 32U) return 64;
    if (!bh_limit_set_objects(p->process_cap, objects.endpoints + BH_LIMIT_ENDPOINTS,
                              BH_LIMIT_PROCESSES, 1U)) return 65;
    if (!bh_share_tell(p, BH_LIMIT_MSG_GO, 0U)) return 56;
    if (!bh_share_child_says(p, BH_LIMIT_MSG_FULL)) return 57;

    if (!bh_limit_query(p->process_cap, &child) || child.used > child.limit) return 58;
    if (bh_shared_create(p->self_process_cap, BH_LIMIT_BLOCK, &memory) != 0) return 59;
    if (bh_shared_close(memory) != 0) return 60;
    if (ipc_endpoint_create(&endpoint.send, &endpoint.receive) != 0 ||
        ipc_endpoint_close(endpoint.receive) != 0 || ipc_endpoint_close(endpoint.send) != 0 ||
        !bh_limit_has_objects(p->self_process_cap, own_objects.endpoints, own_objects.processes))
        return 66;

    bh_process_image_result_t info = {0};
    for (uint32_t tick = 0; bh_shared_invoke(p->process_cap, BH_PROCESS_OP_QUERY, 0, &info) == 0;
         ++tick) {
        if (tick == BH_SHARE_TICKS) return 61;
        (void)bh_shared_invoke(p->process_cap, BH_PROCESS_OP_TERMINATE, 0, 0);
        bh_share_sleep();
    }
    const uint64_t used = own.used;
    return bh_limit_query(p->self_process_cap, &own) && own.used == used ? 0 : 62;
}

#endif
