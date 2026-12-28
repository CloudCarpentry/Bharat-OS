#ifndef BHARAT_PROCESS_REPLACE_H
#define BHARAT_PROCESS_REPLACE_H

#include "kernel/status.h"
#include "process/user_image_loader.h"
#include "sched/sched.h"

/*
 * Another program in the place of the calling one, for personalities whose programs expect that.
 * It keeps the number, the capabilities, the limits and the home CPU, and gets new memory and one
 * new thread. Call all of this on the home CPU of the program.
 *
 * process_replace_prepare() loads the image beside the program, which notices nothing of it, and
 * then ends its other threads. After it, one of the next two is called:
 * process_replace_cancel() takes back what was prepared, or
 * process_replace_finish() starts the new program and does not return. It cannot fail.
 *
 * If prepare fails before it ended a thread, the program goes on unchanged. It returns
 * K_ERR_INTERRUPTED if the calling thread is itself to end, which happens when it leaves the
 * kernel. K_ERR_UNSUPPORTED without address translation, as in MPU builds.
 */
typedef struct {
    address_space_t *aspace;
    uint64_t thread_id;
    bh_user_image_result_t loaded;
} process_replacement_t;

kstatus_t process_replace_prepare(const bh_user_image_t *image, process_replacement_t *out);
/* The new thread, for what the personality keeps for each. It does not run yet. */
bh_thread_t *process_replace_thread(const process_replacement_t *next);
void process_replace_cancel(process_replacement_t *next);
void process_replace_finish(process_replacement_t *next) __attribute__((noreturn));

#endif
