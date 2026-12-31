#ifndef BHARAT_RESERVED_OBJECTS_CHECK_H
#define BHARAT_RESERVED_OBJECTS_CHECK_H

#include <time_budget_check.h>

/*
 * For kernels in which a real-time program gets only objects that its CPU keeps
 * (BHARAT_KMEM_ALLOCATOR=RT_POOL_STRICT). Two programs run on the same CPU. One takes as many
 * capabilities as it can get, for which the kernel needs objects of 4096 bytes. The other one got a
 * part of its own before, and must still get all of that.
 */

/* What the CPU keeps for real-time programs, see the YAML file of the target */
#define BH_RESERVED_BLOCKS 4U
#define BH_RESERVED_OWN 2U
#define BH_RESERVED_PER_BLOCK 25U /* capabilities */
#define BH_RESERVED_MOST 200U
/* A program starts with room for 20 capabilities, some of which it has already. */
#define BH_RESERVED_AT_START 20U
#define BH_RESERVED_MSG_GO 41U

/* Returns the step that failed, and never returns if all is well: the parent ends it. */
static inline int32_t bh_reserved_run_child(const bh_share_child_t *self) {
    uint32_t cap = 0;
    uint32_t copy = 0;
    uint32_t count = 0;
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, 0)) return 101;
    if (!bh_share_receive(self, BH_RESERVED_MSG_GO, &cap)) return 102;
    if (bh_shared_create(self->process_cap, 0x1000U, &cap) != 0) return 103;
    while (count < BH_RESERVED_MOST && bh_shared_derive(cap, 0U, &copy) == 0) ++count;
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, (int32_t)count)) return 104;
    for (;;) bh_share_sleep();
}

static inline long bh_reserved_give(uint32_t process_cap, uint32_t cpu, uint32_t blocks) {
    const bh_process_reserve_t request = {.version = BH_PROCESS_RESERVE_ABI_VERSION,
        .struct_size = sizeof(request), .cpu = cpu,
        .objects = {[BH_PROCESS_RESERVE_SIZES - 1U] = (uint16_t)blocks}};
    return bh_shared_invoke(process_cap, BH_PROCESS_OP_RESERVE_OBJECTS, &request, 0);
}

/* Makes it a real-time program and lets it take all that it can get. 0: it failed */
static inline uint32_t bh_reserved_let_take(const bh_share_parent_t *p) {
    bh_bootstrap_service_event_t event = {0};
    uint32_t length = 0;
#if BH_BUDGET_REQUIRED
    if (bh_budget_give(p->process_cap, p->child_home, BH_BUDGET_PERIODIC_US) != 0) return 0U;
#endif
    if (bh_shared_invoke(p->process_cap, BH_PROCESS_OP_PLACE,
                         (const void *)(uintptr_t)(1UL << p->child_home),
                         (void *)(uintptr_t)BH_PROCESS_PRIORITY_TASK) != 0 ||
        !bh_share_tell(p, BH_RESERVED_MSG_GO, 0U) ||
        ipc_endpoint_receive(p->event_cap, &event, sizeof(event), &length, 2U * BH_SHARE_TICKS,
                             0) != 0 || length != sizeof(event) ||
        event.type != BH_BOOTSTRAP_EVENT_READY || event.status <= 0) return 0U;
    return (uint32_t)event.status;
}

/* Both programs have just been started on the same CPU. Returns 0, or the step that failed. */
static inline int32_t bh_reserved_run_parent(const bh_share_parent_t *admitted,
                                             const bh_share_parent_t *greedy) {
    const uint32_t cpu = admitted->child_home;
    if (!bh_share_child_says(admitted, 0U) || !bh_share_child_says(greedy, 0U)) return 1;
    /* More than there is changes nothing */
    if (bh_reserved_give(admitted->process_cap, cpu, BH_RESERVED_BLOCKS + 1U) !=
        BH_ERR_RESOURCE_EXHAUSTED) return 2;
    if (bh_reserved_give(admitted->process_cap, cpu, 0U) != BH_ERR_INVALID_ARGUMENT) return 3;
    if (bh_reserved_give(admitted->self_process_cap, cpu, 1U) == 0) return 4;
    if (bh_reserved_give(admitted->process_cap, cpu, BH_RESERVED_OWN) != 0) return 5;
    if (bh_reserved_give(admitted->process_cap, cpu, 1U) != BH_ERR_BAD_STATE) return 6;
    if (bh_reserved_give(greedy->process_cap, cpu, BH_RESERVED_BLOCKS - BH_RESERVED_OWN + 1U) !=
        BH_ERR_RESOURCE_EXHAUSTED) return 7;

    const uint32_t others = BH_RESERVED_BLOCKS - BH_RESERVED_OWN;
    const uint32_t taken = bh_reserved_let_take(greedy);
    if (taken < others * BH_RESERVED_PER_BLOCK ||
        taken > others * BH_RESERVED_PER_BLOCK + BH_RESERVED_AT_START) return 8;
    const uint32_t kept = bh_reserved_let_take(admitted);
    return kept >= BH_RESERVED_OWN * BH_RESERVED_PER_BLOCK &&
           kept <= BH_RESERVED_OWN * BH_RESERVED_PER_BLOCK + BH_RESERVED_AT_START ? 0 : 9;
}

#endif
