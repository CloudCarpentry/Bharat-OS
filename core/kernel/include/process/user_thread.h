#ifndef BHARAT_PROCESS_USER_THREAD_H
#define BHARAT_PROCESS_USER_THREAD_H

#include <stdint.h>

#include "kernel/status.h"
#include "sched/sched.h"

/* BH_PROCESS_OP_START_THREAD and BH_PROCESS_OP_HAS_THREAD, for the calling program */
kstatus_t user_thread_start(bh_process_t *process, uintptr_t request, uintptr_t result);
kstatus_t user_thread_exists(const bh_process_t *process, uint64_t thread_id);

#endif
