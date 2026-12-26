#ifndef BHARAT_SHARED_MEMORY_CHECK_H
#define BHARAT_SHARED_MEMORY_CHECK_H

#include <stdbool.h>
#include <stdint.h>
#include <bharat/vm/memory.h>
#include <bharat/uapi/bootstrap/service_launch.h>

/*
 * Two programs use the same memory, on the same or on different CPUs. The one that starts
 * the other shares the memory, and takes it back while the other is using it. Both sides
 * are here, because init and rt-supervisor each start another program for this.
 */

#define BH_SHARE_LENGTH 0x2000U
#define BH_SHARE_WORDS (BH_SHARE_LENGTH / sizeof(uint32_t))
/* Inside the user range of every build with address translation, and not where the other
 * program maps the same memory */
#define BH_SHARE_PARENT_ADDRESS 0x68000000U
#define BH_SHARE_CHILD_ADDRESS 0x6A000000U
#define BH_SHARE_TURNS 40U
#define BH_SHARE_TICKS 3000U
#define BH_SHARE_RW (BH_VM_PROT_READ | BH_VM_PROT_WRITE)

/* What the parent sends, with a capability or 0 */
enum {
    BH_SHARE_MSG_WRITABLE = 1, /* answer in the memory, turn by turn */
    BH_SHARE_MSG_READ_ONLY,    /* try to write through it */
    BH_SHARE_MSG_ENDED,        /* the first capability has been closed */
    BH_SHARE_MSG_COUNT,        /* count in the memory until that is taken away */
};

static inline void bh_share_sleep(void) {
    (void)bh_syscall(SYSCALL_SCHED_SLEEP, 1, 0, 0, 0, 0, 0);
}

/* False if the word never gets the value */
static inline bool bh_share_wait(const uint32_t *word, uint32_t value) {
    for (uint32_t tick = 0; tick < BH_SHARE_TICKS; ++tick) {
        for (uint32_t i = 0; i < 2000U; ++i) {
            if (__atomic_load_n(word, __ATOMIC_ACQUIRE) == value) return true;
        }
        bh_share_sleep();
    }
    return false;
}

static inline uint32_t bh_share_value(uint32_t turn, uint32_t i) {
    return (turn * 0x01000193U) ^ (i * 0x9E3779B9U);
}

/* Word 0 counts the turns. Whoever has the turn checks what the other wrote, fills all
 * other words, and gives the turn to the other. */
static inline bool bh_share_take_turns(uint32_t *words, uint32_t first) {
    for (uint32_t turn = first; turn < BH_SHARE_TURNS; turn += 2U) {
        if (!bh_share_wait(&words[0], turn)) return false;
        for (uint32_t i = 1; i < BH_SHARE_WORDS; ++i) {
            if (words[i] != (turn == 0U ? 0U : bh_share_value(turn - 1U, i))) return false;
            words[i] = bh_share_value(turn, i);
        }
        __atomic_store_n(&words[0], turn + 1U, __ATOMIC_RELEASE);
    }
    return bh_share_wait(&words[0], BH_SHARE_TURNS);
}

/* Whether the kernel writes a result to the address for this program */
static inline bool bh_share_kernel_writes(uint32_t process_cap, void *address) {
    const bh_memory_request_t request = {.version = BH_MEMORY_ABI_VERSION,
        .struct_size = sizeof(request), .length = 0x1000U};
    if (bh_shared_invoke(process_cap, BH_MEMORY_OP_CREATE, &request, address) != 0) return false;
    return bh_shared_close(((volatile bh_memory_result_t *)address)->memory_cap) == 0;
}

/* ---- The program that receives the memory ---- */

typedef struct {
    uint32_t process_cap;
    uint32_t receive_cap;
    uint32_t event_cap;
} bh_share_child_t;

static inline bool bh_share_report(const bh_share_child_t *self, uint32_t type, int32_t status) {
    const bh_bootstrap_service_event_t event = {.version = BH_BOOTSTRAP_SERVICE_ABI,
        .type = type, .status = status};
    return ipc_endpoint_send(self->event_cap, &event, sizeof(event), BH_SHARE_TICKS, 0, 0) == 0;
}

static inline bool bh_share_receive(const bh_share_child_t *self, uint32_t expected,
                                    uint32_t *out_cap) {
    uint32_t message = 0;
    uint32_t length = 0;
    *out_cap = 0;
    return ipc_endpoint_receive(self->receive_cap, &message, sizeof(message), &length,
                                BH_SHARE_TICKS, out_cap) == 0 &&
           length == sizeof(message) && message == expected;
}

/* Returns the step that failed, and never returns if all is well: the parent ends it. */
static inline int32_t bh_share_run_child(const bh_share_child_t *self) {
    const uint32_t me = self->process_cap;
    uint32_t cap = 0;
    uint32_t copy = 0;
    void *address = 0;
    void *other = 0;

    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, 0)) return 101;
    if (!bh_share_receive(self, BH_SHARE_MSG_WRITABLE, &cap) || cap == 0U) return 102;
    if (bh_shared_map(me, cap, BH_SHARE_CHILD_ADDRESS, BH_SHARE_LENGTH, BH_SHARE_RW,
                      &address) != 0) return 103;
    uint32_t *words = address;
    if (!bh_share_take_turns(words, 1U)) return 104;
    if (!bh_share_kernel_writes(me, &words[8])) return 105;
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, BH_SHARE_MSG_WRITABLE)) return 106;

    /* The parent has closed what it sent first */
    if (!bh_share_receive(self, BH_SHARE_MSG_ENDED, &copy) || copy != 0U) return 107;
    if (bh_share_kernel_writes(me, &words[8])) return 108;
    if (bh_shared_unmap(me, words, BH_SHARE_LENGTH) == 0) return 109;
    if (bh_shared_map(me, cap, BH_SHARE_CHILD_ADDRESS, BH_SHARE_LENGTH, BH_VM_PROT_READ,
                      &other) == 0) return 110;
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, BH_SHARE_MSG_ENDED)) return 111;

    if (!bh_share_receive(self, BH_SHARE_MSG_READ_ONLY, &cap) || cap == 0U) return 112;
    if (bh_shared_map(me, cap, BH_SHARE_CHILD_ADDRESS, BH_SHARE_LENGTH, BH_SHARE_RW,
                      &other) == 0) return 113;
    /* A copy must not be worth more than the original */
    if (bh_shared_derive(cap, 0U, &copy) != 0) return 114;
    if (bh_shared_map(me, copy, BH_SHARE_CHILD_ADDRESS, BH_SHARE_LENGTH, BH_SHARE_RW,
                      &other) == 0) return 115;
    if (bh_shared_map(me, copy, BH_SHARE_CHILD_ADDRESS, BH_SHARE_LENGTH, BH_VM_PROT_READ,
                      &address) != 0) return 116;
    words = address;
    for (uint32_t i = 1; i < BH_SHARE_WORDS; ++i) {
        if (words[i] != bh_share_value(BH_SHARE_TURNS, i)) return 117;
    }
    if (bh_shared_protect(me, words, BH_SHARE_LENGTH, BH_SHARE_RW) == 0) return 118;
    if (bh_share_kernel_writes(me, &words[8])) return 119;
    if (bh_shared_unmap(me, words, BH_SHARE_LENGTH) != 0) return 120;
    if (bh_shared_close(copy) != 0) return 121;
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, BH_SHARE_MSG_READ_ONLY)) return 122;

    if (!bh_share_receive(self, BH_SHARE_MSG_COUNT, &cap) || cap == 0U) return 123;
    if (bh_shared_map(me, cap, BH_SHARE_CHILD_ADDRESS, BH_SHARE_LENGTH, BH_SHARE_RW,
                      &address) != 0) return 124;
    words = address;
    /* Without a system call, so only an interrupt can stop it */
    for (;;) (void)__atomic_add_fetch(&words[0], 1U, __ATOMIC_RELAXED);
}

/* ---- The program that shares the memory ---- */

typedef struct {
    uint32_t self_process_cap;
    uint32_t process_cap; /* the other program, which has just been started */
    uint32_t event_cap;
    uint32_t send_cap;
    uint64_t online;     /* CPUs that run programs */
    uint32_t child_home; /* the CPU of the other program */
} bh_share_parent_t;

/* The step at which the other program gave up, or 0 */
static int32_t bh_share_child_failed_step;

static inline bool bh_share_child_says(const bh_share_parent_t *p, uint32_t step) {
    bh_bootstrap_service_event_t event = {0};
    uint32_t length = 0;
    if (ipc_endpoint_receive(p->event_cap, &event, sizeof(event), &length,
                             2U * BH_SHARE_TICKS, 0) != 0 || length != sizeof(event)) return false;
    if (event.type != BH_BOOTSTRAP_EVENT_READY) bh_share_child_failed_step = event.status;
    return event.type == BH_BOOTSTRAP_EVENT_READY && event.status == (int32_t)step;
}

static inline bool bh_share_tell(const bh_share_parent_t *p, uint32_t message, uint32_t cap) {
    if (cap != 0U) return bh_shared_send(p->send_cap, cap, &message, sizeof(message),
                                         BH_SHARE_TICKS) == 0;
    return ipc_endpoint_send(p->send_cap, &message, sizeof(message), BH_SHARE_TICKS, 0, 0) == 0;
}

/* Waits until the other program has counted on */
static inline bool bh_share_counts(const uint32_t *word) {
    const uint32_t before = __atomic_load_n(word, __ATOMIC_ACQUIRE);
    for (uint32_t tick = 0; tick < BH_SHARE_TICKS; ++tick) {
        bh_share_sleep();
        if (__atomic_load_n(word, __ATOMIC_ACQUIRE) != before) return true;
    }
    return false;
}

/* Taking the memory back can fail while a CPU does not answer, and may then be repeated. */
static inline bool bh_share_take_back(uint32_t cap) {
    for (uint32_t tick = 0; tick < BH_SHARE_TICKS; ++tick) {
        if (bh_shared_close(cap) == 0) return true;
        bh_share_sleep();
    }
    return false;
}

/* Returns 0, or the step that failed. The caller then ends the other program, which may
 * have ended already. */
static inline int32_t bh_share_run_parent(const bh_share_parent_t *p) {
    uint32_t memory = 0;
    uint32_t lent = 0;
    void *address = 0;

    if (!bh_share_child_says(p, 0U)) return 1;
    if (bh_shared_create(p->self_process_cap, BH_SHARE_LENGTH, &memory) != 0) return 2;
    if (bh_shared_map(p->self_process_cap, memory, BH_SHARE_PARENT_ADDRESS, BH_SHARE_LENGTH,
                      BH_SHARE_RW, &address) != 0) return 3;
    uint32_t *words = address;
    for (uint32_t i = 0; i < BH_SHARE_WORDS; ++i) {
        if (words[i] != 0U) return 4;
    }

    if (bh_shared_derive(memory, 0U, &lent) != 0) return 5;
    if (!bh_share_tell(p, BH_SHARE_MSG_WRITABLE, lent)) return 6;
    if (!bh_share_take_turns(words, 0U)) return 7;
    if (!bh_share_child_says(p, BH_SHARE_MSG_WRITABLE)) return 8;
    if (!bh_share_take_back(lent)) return 9;
    if (!bh_share_tell(p, BH_SHARE_MSG_ENDED, 0U)) return 10;
    if (!bh_share_child_says(p, BH_SHARE_MSG_ENDED)) return 11;

    /* It ended for the other program alone */
    for (uint32_t i = 1; i < BH_SHARE_WORDS; ++i) words[i] = bh_share_value(BH_SHARE_TURNS, i);
    if (bh_shared_derive(memory, BH_MEMORY_DERIVE_READ_ONLY, &lent) != 0) return 12;
    if (!bh_share_tell(p, BH_SHARE_MSG_READ_ONLY, lent)) return 13;
    if (!bh_share_child_says(p, BH_SHARE_MSG_READ_ONLY)) return 14;
    for (uint32_t i = 1; i < BH_SHARE_WORDS; ++i) {
        if (words[i] != bh_share_value(BH_SHARE_TURNS, i)) return 15;
    }
    if (!bh_share_take_back(lent)) return 16;

    /* Taken away in the middle of an access, also on a CPU that is not the program's home */
    if (bh_shared_derive(memory, 0U, &lent) != 0) return 17;
    if (!bh_share_tell(p, BH_SHARE_MSG_COUNT, lent)) return 18;
    if (!bh_share_counts(&words[0])) return 19;
    for (uint32_t i = 1; i < 32U; ++i) {
        const uint32_t cpu = (p->child_home + i) % 32U;
        /* Where CPUs are partitioned, some refuse the program */
        if ((p->online & (1ULL << cpu)) != 0U &&
            bh_shared_invoke(p->process_cap, BH_PROCESS_OP_PLACE,
                             (const void *)(uintptr_t)(1UL << cpu),
                             (void *)(uintptr_t)BH_PROCESS_PRIORITY_TASK) == 0) break;
    }
    for (uint32_t i = 0; i < 5U; ++i) {
        if (!bh_share_counts(&words[0])) return 21;
    }
    if (!bh_share_take_back(lent)) return 22;
    const uint32_t last = __atomic_load_n(&words[0], __ATOMIC_ACQUIRE);
    bh_process_image_result_t info = {0};
    for (uint32_t tick = 0; bh_shared_invoke(p->process_cap, BH_PROCESS_OP_QUERY, 0, &info) == 0;
         ++tick) {
        if (tick == BH_SHARE_TICKS) return 23; /* its next access must have ended it */
        bh_share_sleep();
    }
    if (__atomic_load_n(&words[0], __ATOMIC_ACQUIRE) != last) return 24;

    if (!bh_share_take_back(memory)) return 25;
    return bh_share_kernel_writes(p->self_process_cap, &words[8]) ? 26 : 0;
}

#endif
