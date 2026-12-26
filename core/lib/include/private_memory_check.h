#ifndef BHARAT_PRIVATE_MEMORY_CHECK_H
#define BHARAT_PRIVATE_MEMORY_CHECK_H

#include <memory_limit_check.h>

/*
 * A program uses private memory of which the kernel supplies a page when somebody touches
 * it. First the program or the kernel touches it, on the home CPU of the program or on
 * another one. Then the program asks for more than its limit and touches that. Both sides
 * are here, because init and rt-supervisor each start another program for this.
 *
 * The same check runs where the pages are all there from the start.
 */

#define BH_PRIVATE_PAGE 0x1000U
#define BH_PRIVATE_PAGES 32U
#define BH_PRIVATE_LENGTH (BH_PRIVATE_PAGES * BH_PRIVATE_PAGE)
#define BH_PRIVATE_ADDRESS 0x60000000U
/* Far more than the limit, and in 32 bits still inside the program's range */
#define BH_PRIVATE_HUGE_ADDRESS 0x6C000000U
#define BH_PRIVATE_HUGE_LENGTH 0x10000000U
/* What the limit leaves besides BH_PRIVATE_LENGTH: for page tables, and for one object more,
 * which takes 64 KiB of an MPU build */
#define BH_PRIVATE_REST 0x18000U
#define BH_PRIVATE_ROUNDS 3U

enum {
    BH_PRIVATE_MSG_GO = 31, /* the limit is set, and the program on its CPU */
    BH_PRIVATE_MSG_FULL,    /* nothing is left, and the program will touch one page more */
};

static inline uint32_t bh_private_value(uint32_t round, uint32_t page) {
    return 0x50524956U ^ (round << 16) ^ page;
}

/* ---- The program that uses the memory ---- */

/* One life of such memory. *out_on_touch: whether the kernel supplied pages on a touch */
static inline int32_t bh_private_use(uint32_t me, uint32_t round, bool *out_on_touch) {
    const bh_memory_request_t request = {.version = BH_MEMORY_ABI_VERSION,
        .struct_size = sizeof(request), .length = BH_PRIVATE_PAGE};
    bh_private_memory_t memory = {0};
    bh_process_memory_t reserved = {0};
    bh_process_memory_t now = {0};
    bh_memory_result_t created = {0};

    if (bh_private_reserve(me, BH_PRIVATE_ADDRESS, BH_PRIVATE_LENGTH, BH_SHARE_RW, &memory) != 0)
        return 103;
    if (!bh_limit_query(me, &reserved)) return 104;
    uint8_t *const bytes = memory.address;
    const uint32_t in_page = BH_PRIVATE_PAGE / sizeof(uint32_t);
    uint32_t *const words = memory.address;

    /* The kernel is first: it reads zeros, which are no request, and writes a result
     * across the end of a page, where both pages are missing. */
    const long refused = bh_shared_invoke(me, BH_MEMORY_OP_CREATE, &bytes[0], &created);
    const long unreachable = bh_shared_invoke(me, BH_MEMORY_OP_CREATE,
                                              &bytes[BH_PRIVATE_LENGTH], &created);
    if (refused == 0 || unreachable == 0 || refused == unreachable) return 105;
    void *const across = &bytes[2U * BH_PRIVATE_PAGE - 4U];
    if (bh_shared_invoke(me, BH_MEMORY_OP_CREATE, &request, across) != 0) return 106;
    const uint32_t cap = words[2U * in_page - 1U];
    if (cap == 0U || bh_shared_close(cap) != 0) return 107;
    words[2U * in_page - 1U] = 0U;

    /* Every other page, from the end. The rest is read first and written later. */
    for (uint32_t i = BH_PRIVATE_PAGES; i > 0U; i -= 2U)
        words[(i - 1U) * in_page + 5U] = bh_private_value(round, i - 1U);
    if (!bh_limit_query(me, &now)) return 108;
    *out_on_touch = now.used > reserved.used;
    if (*out_on_touch && now.used - reserved.used >= BH_PRIVATE_LENGTH) return 109;
    for (uint32_t page = 0; page < BH_PRIVATE_PAGES; ++page) {
        const uint32_t expected = page % 2U != 0U ? bh_private_value(round, page) : 0U;
        for (uint32_t i = 0; i < in_page; ++i) {
            if (words[page * in_page + i] != (i == 5U ? expected : 0U)) return 110;
        }
        words[page * in_page + 5U] = bh_private_value(round, page);
    }

    /* The program keeps the contents, but nobody can write them any more */
    if (bh_private_protect(me, &memory, BH_VM_PROT_READ) != 0) return 111;
    if (bh_share_kernel_writes(me, &words[in_page])) return 112;
    if (bh_private_protect(me, &memory, BH_SHARE_RW) != 0) return 113;
    for (uint32_t page = 0; page < BH_PRIVATE_PAGES; ++page) {
        if (words[page * in_page + 5U] != bh_private_value(round, page)) return 114;
        words[page * in_page + 5U] = 0U;
    }

    if (bh_private_release(me, &memory) != 0) return 115;
    if (bh_share_kernel_writes(me, &words[in_page])) return 116;
    if (!bh_limit_query(me, &now) || now.used >= reserved.used + BH_PRIVATE_LENGTH / 2U)
        return 117;
    return 0;
}

/* Returns the step that failed, or 0 where the program is not ended by touching a page. */
static inline int32_t bh_private_run_child(const bh_share_child_t *self) {
    const uint32_t me = self->process_cap;
    uint32_t none = 0;
    bool on_touch = false;
    bh_private_memory_t huge = {0};
    bh_process_memory_t first = {0};
    bh_process_memory_t now = {0};

    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, 0)) return 101;
    if (!bh_share_receive(self, BH_PRIVATE_MSG_GO, &none)) return 102;
    for (uint32_t round = 0; round < BH_PRIVATE_ROUNDS; ++round) {
        const int32_t step = bh_private_use(me, round, &on_touch);
        if (step != 0) return step;
        if (!bh_limit_query(me, &now)) return 118;
        if (round == 0U) first = now; /* now the page tables are there */
        if (now.used != first.used) return 119;
    }

    const long status = bh_private_reserve(me, BH_PRIVATE_HUGE_ADDRESS, BH_PRIVATE_HUGE_LENGTH,
                                           BH_SHARE_RW, &huge);
    if ((status == 0) != on_touch) return 120;
    if (!on_touch) {
        if (!bh_limit_query(me, &now) || now.used > now.limit ||
            now.used >= first.used + BH_PRIVATE_LENGTH) return 121;
        return bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, BH_PRIVATE_MSG_FULL) ? 0 : 122;
    }

    /* The kernel finds out that no memory is left, and says so */
    uint8_t *const bytes = huge.address;
    uint32_t page = 0;
    while (page < BH_PRIVATE_HUGE_LENGTH / BH_PRIVATE_PAGE &&
           bh_share_kernel_writes(me, &bytes[page * BH_PRIVATE_PAGE])) ++page;
    if (page < BH_PRIVATE_PAGES / 2U ||
        page > (BH_PRIVATE_LENGTH + BH_PRIVATE_REST) / BH_PRIVATE_PAGE) return 123;
    if (!bh_limit_query(me, &now) || now.used > now.limit) return 124;
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, BH_PRIVATE_MSG_FULL)) return 125;
    /* The program itself cannot be told. It must not get past its limit. */
    for (; page < BH_PRIVATE_HUGE_LENGTH / BH_PRIVATE_PAGE; ++page)
        ((volatile uint8_t *)bytes)[page * BH_PRIVATE_PAGE] = 1U;
    return 126;
}

/* ---- The program that starts it ---- */

/* Returns 0, or the step that failed. The other program has ended when it returns 0. */
static inline int32_t bh_private_run_parent(const bh_share_parent_t *p) {
    bh_process_memory_t own = {0};
    bh_process_memory_t child = {0};
    bh_process_image_result_t info = {0};

    if (!bh_share_child_says(p, 0U)) return 71;
    if (!bh_limit_query(p->self_process_cap, &own)) return 72;
    if (!bh_limit_query(p->process_cap, &child)) return 73;
    if (!bh_limit_set(p->process_cap, child.used + BH_PRIVATE_LENGTH + BH_PRIVATE_REST))
        return 74;
    /* From an odd CPU it goes to another one, so that every touch has to be served at home */
    for (uint32_t i = 1; p->child_home % 2U != 0U && i < 32U; ++i) {
        const uint32_t cpu = (p->child_home + i) % 32U;
        if ((p->online & (1ULL << cpu)) != 0U &&
            bh_shared_invoke(p->process_cap, BH_PROCESS_OP_PLACE,
                             (const void *)(uintptr_t)(1UL << cpu),
                             (void *)(uintptr_t)BH_PROCESS_PRIORITY_TASK) == 0) break;
    }
    if (!bh_share_tell(p, BH_PRIVATE_MSG_GO, 0U)) return 75;
    if (!bh_share_child_says(p, BH_PRIVATE_MSG_FULL)) return 76;
    for (uint32_t tick = 0; bh_shared_invoke(p->process_cap, BH_PROCESS_OP_QUERY, 0, &info) == 0;
         ++tick) {
        if (tick == BH_SHARE_TICKS) return 77; /* it got more than its limit */
        bh_share_sleep();
    }
    const uint64_t used = own.used;
    return bh_limit_query(p->self_process_cap, &own) && own.used == used ? 0 : 78;
}

#endif
