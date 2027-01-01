/* SPDX-License-Identifier: MIT */
/*
 * Minimal host-test kernel stubs for the Bharat-OS Windows/NT personality.
 * Mirrors quality/tests/host/compat/linux/linux_thread_kernel_stub.c with
 * injectable failure hooks for rollback and timeout verification.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "bh_personality_registry.h"
#include "mm/mem_model.h"
#include "process/user_thread.h"
#include "sched/sched.h"
#include "syscall/usercopy.h"
#include "time/ktime.h"

/* Controllable test hooks */
int g_win_stub_fail_release = 0;
int g_win_stub_fail_usercopy = 0;
uint64_t g_win_stub_now_ns = 1000000ULL;
uint32_t g_win_stub_yield_count = 0U;
uint32_t g_win_stub_wake_count = 0U;
uint32_t g_win_stub_thread_exit_count = 0U;
uint32_t g_win_stub_process_end_count = 0U;
uint32_t g_win_stub_thread_destroy_count = 0U;
kstatus_t g_win_stub_word_wait_result = K_OK;
bh_process_t *g_win_stub_current_process = NULL;
static uint64_t g_next_tid = 100ULL;

void *kmalloc(size_t size) { return malloc(size); }
void kfree(void *ptr) { free(ptr); }

bh_process_t *sched_current_process(void) { return g_win_stub_current_process; }

long bh_syscall_gate(trap_frame_t *frame, const trap_info_t *info) {
    (void)frame;
    (void)info;
    return 0;
}

bool bh_vm_satisfies(const bh_vm_caps_t *req) {
    (void)req;
    return true;
}

static const void *g_registered_ops[BH_PERSONALITY_MAX + 1];

void bh_personality_registry_register(bh_personality_kind_t kind, const void *ops) {
    if (kind <= BH_PERSONALITY_MAX) {
        g_registered_ops[kind] = ops;
    }
}

const void *bh_personality_registry_get_ops(bh_personality_kind_t kind) {
    if (kind <= BH_PERSONALITY_MAX) {
        return g_registered_ops[kind];
    }
    return NULL;
}

bh_status_t bh_copy_from_user(void *dst, const void *src, size_t n) {
    if (g_win_stub_fail_usercopy || !dst || !src) {
        return BH_ERR_FAULT;
    }
    memcpy(dst, src, n);
    return BH_OK;
}

bh_status_t bh_copy_to_user(void *dst, const void *src, size_t n) {
    if (g_win_stub_fail_usercopy || !dst || !src) {
        return BH_ERR_FAULT;
    }
    memcpy(dst, src, n);
    return BH_OK;
}

uint64_t bh_ktime_now(void) { return g_win_stub_now_ns; }

uint64_t sched_time_at_ns(uint64_t ns) { return ns; }

void sched_sleep_until(uint64_t time) { g_win_stub_now_ns = time; }

void sched_sleep(uint64_t ticks) {
    g_win_stub_now_ns += (ticks != 0U ? ticks : 1U) * 1000000ULL;
}

void bh_thread_yield(void) { g_win_stub_yield_count++; }

kstatus_t arch_user_entry_copy(arch_user_entry_t *out, address_space_t *space,
                               const trap_frame_t *frame, uintptr_t sp) {
    (void)space;
    (void)frame;
    if (!out || sp == 0U) {
        return K_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    return K_OK;
}

bool arch_user_entry_set_thread_pointer(arch_user_entry_t *e, const uintptr_t *v) {
    (void)e;
    (void)v;
    return false;
}

bh_thread_t *user_thread_create(bh_process_t *p, const arch_user_entry_t *e) {
    (void)e;
    bh_thread_t *t = (bh_thread_t *)calloc(1U, sizeof(*t));
    if (!t) {
        return NULL;
    }
    t->process = p;
    t->thread_id = g_next_tid++;
    return t;
}

kstatus_t user_thread_release(bh_thread_t *t, uint32_t c, uint32_t p) {
    (void)c;
    (void)p;
    if (g_win_stub_fail_release) {
        free(t);
        return K_ERR_NO_RESOURCES;
    }
    return K_OK;
}

kstatus_t user_thread_wait_for_end(const bh_process_t *p, uint64_t id) {
    (void)p;
    (void)id;
    return K_OK;
}

kstatus_t user_word_wait(uintptr_t address, uint32_t expected, uint32_t bits, uint64_t ticks) {
    (void)address;
    (void)expected;
    (void)bits;
    (void)ticks;
    return g_win_stub_word_wait_result;
}

uint32_t thread_wake(const bh_process_t *p, thread_wait_kind_t kind, uint64_t key,
                     uint32_t bits, uint32_t max_wake) {
    (void)p;
    (void)kind;
    (void)key;
    (void)bits;
    (void)max_wake;
    g_win_stub_wake_count++;
    return 1U;
}

kstatus_t thread_destroy(bh_thread_t *t) {
    g_win_stub_thread_destroy_count++;
    free(t);
    return K_OK;
}

kstatus_t process_end_threads(bh_process_t *p) {
    (void)p;
    g_win_stub_process_end_count++;
    return K_OK;
}

bh_thread_t *process_next_thread(uint64_t id, uint32_t *cursor) {
    (void)id;
    (void)cursor;
    return NULL;
}

kstatus_t sched_give_thread_pointer(bh_thread_t *t, uintptr_t v) {
    if (!t) {
        return K_ERR_INVALID_ARG;
    }
    t->thread_pointer = v;
    return K_OK;
}

uint32_t sched_allowed_cpus(const bh_thread_t *t) {
    (void)t;
    return 0xFU;
}

bh_operation_result_t bh_sys_thread_exit(bh_syscall_ctx_t *ctx) {
    (void)ctx;
    g_win_stub_thread_exit_count++;
    return bh_op_result_value(0);
}
