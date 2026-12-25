#include <assert.h>
#include <stdio.h>

#include "exception_table.h"
#include "bharat/console.h"
#include "panic.h"
#include "personality_ops.h"
#include "sched/sched.h"
#include "trap_api.h"

/* A program whose fault nobody handles must be stopped, not sent back to repeat it. */

static bh_thread_t g_thread;
static bh_process_t g_process;
static int g_raised;
static int g_handler_result;

bh_thread_t *sched_current_thread(void) { return &g_thread; }
void bh_thread_yield(void) { assert(0); }
bool trap_try_exception_fixup(trap_frame_t *frame) { (void)frame; return false; }
void kernel_panic_ex(const panic_context_t *context) { (void)context; assert(0); }
kstatus_t thread_raise_fault(bh_thread_t *thread, thread_fault_t fault) {
    assert(thread == &g_thread && fault == THREAD_FAULT_SEGV);
    g_raised++;
    return K_OK;
}

static int handle_user_fault(struct bh_thread *thread, struct trap_frame *frame,
                             const struct trap_info *info) {
    (void)thread;
    (void)frame;
    (void)info;
    return g_handler_result;
}

void console_log(console_log_level_t level, const char *fmt, ...) { (void)level; (void)fmt; }

int main(void) {
    const personality_ops_t ops = {.handle_user_fault = handle_user_fault};
    const personality_ops_t no_handler = {0};
    const trap_info_t info = {.origin = TRAP_ORIGIN_USER};
    g_thread.process = &g_process;

    g_process.personality_ops = &ops;
    g_handler_result = 0;
    assert(trap_handle_fault(NULL, &info) == K_OK);
    assert(g_raised == 0);

    g_handler_result = -1;
    (void)trap_handle_fault(NULL, &info);
    assert(g_raised == 1);

    g_process.personality_ops = &no_handler;
    (void)trap_handle_fault(NULL, &info);
    assert(g_raised == 2);

    printf("trap fault tests passed\n");
    return 0;
}
