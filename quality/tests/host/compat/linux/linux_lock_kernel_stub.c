/* For tests that never use a lock with priority inheritance: see test_linux_locks.c */
#include <stdlib.h>

#include "process/user_thread.h"
#include "trap/user_word.h"

kstatus_t user_word_replace(uintptr_t address, uint32_t *expected, uint32_t value) {
    (void)address; (void)expected; (void)value;
    abort();
}
kstatus_t user_lock_wait(uintptr_t address, uint32_t expected, uint64_t holder, uint64_t ticks) {
    (void)address; (void)expected; (void)holder; (void)ticks;
    abort();
}
uint64_t thread_lock_choose(const bh_process_t *process, uint64_t address) {
    (void)process; (void)address;
    abort();
}
bool thread_lock_give(const bh_process_t *process, uint64_t address, uint64_t tid,
                      kstatus_t status) {
    (void)process; (void)address; (void)tid; (void)status;
    abort();
}
void thread_lock_release(const bh_process_t *process, uint64_t address) {
    (void)process; (void)address;
    abort();
}
void thread_lock_released(void) { abort(); }
__attribute__((weak)) uint64_t sched_find_thread_number(const bh_process_t *process, uint32_t number) {
    (void)process; (void)number;
    abort();
}
__attribute__((weak)) int sched_set_priority(uint64_t tid, uint32_t priority) {
    (void)tid; (void)priority;
    abort();
}
__attribute__((weak)) bh_thread_t *sched_find_thread_by_id(uint64_t tid) {
    (void)tid;
    abort();
}
