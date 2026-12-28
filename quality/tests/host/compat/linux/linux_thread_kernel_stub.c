/* What linux_thread.c needs from the kernel, for tests that start no thread */
#include "process/user_thread.h"

kstatus_t arch_user_entry_copy(arch_user_entry_t *out, address_space_t *space,
                               const trap_frame_t *frame, uintptr_t sp) {
    (void)out; (void)space; (void)frame; (void)sp;
    return K_ERR_UNSUPPORTED;
}
bool arch_user_entry_set_thread_pointer(arch_user_entry_t *e, const uintptr_t *v) { (void)e; (void)v; return false; }
bh_thread_t *user_thread_create(bh_process_t *p, const arch_user_entry_t *e) { (void)p; (void)e; return NULL; }
kstatus_t user_thread_release(bh_thread_t *t, uint32_t c, uint32_t p) { (void)t; (void)c; (void)p; return K_OK; }
kstatus_t user_thread_wait_for_end(const bh_process_t *p, uint64_t id) { (void)p; (void)id; return K_OK; }
kstatus_t thread_destroy(bh_thread_t *t) { (void)t; return K_OK; }
void user_process_exit(bh_process_t *p, int32_t status) { (void)p; (void)status; for (;;) {} }
bh_thread_t *process_next_thread(uint64_t id, uint32_t *cursor) { (void)id; (void)cursor; return NULL; }
uint32_t thread_wait_move(const bh_process_t *p, uint64_t from, uint64_t to, uint32_t max) {
    (void)p; (void)from; (void)to; (void)max;
    return 0U;
}
void thread_wait_begin(thread_wait_kind_t kind, uint64_t key, uint32_t bits) { (void)kind; (void)key; (void)bits; }
bool thread_wait_cancel(void) { return false; }
/* Nobody else runs, so every wait ends with its time */
kstatus_t thread_wait_finish(uint64_t ticks) {
    if (ticks == THREAD_WAIT_FOREVER) __builtin_trap();
    return K_ERR_TIMEOUT;
}
kstatus_t sched_give_thread_pointer(bh_thread_t *t, uintptr_t v) { t->thread_pointer = v; return K_OK; }
uintptr_t sched_thread_pointer(void) { return 0U; }
uint64_t sched_ticks_for_ns(uint64_t ns) { return ns; }
uint32_t sched_allowed_cpus(const bh_thread_t *t) { (void)t; return 1U; }
