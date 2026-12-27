/* SPDX-License-Identifier: MIT */
#include "windows_internal.h"

#include "lib/base/string.h"
#include "slab.h"

/*
 * Per-process Windows personality state management.
 * Owned by the process's home CPU and torn down via personality_ops_t.process_ended.
 */

win_process_state_t *windows_get_or_create_process_state(bh_process_t *proc) {
    if (!proc) {
        return NULL;
    }
    if (proc->personality_data) {
        return (win_process_state_t *)proc->personality_data;
    }

    win_process_state_t *st = (win_process_state_t *)kmalloc(sizeof(*st));
    if (!st) {
        return NULL;
    }
    memset(st, 0, sizeof(*st));
    st->next_generation = 1U;
    st->active_thread_count = 1U;

    uint32_t slot = 0U;
    uint32_t gen = 0U;
    if (win_object_alloc(st, WIN_OBJ_PROCESS, 0U, &slot, &gen) != NT_STATUS_SUCCESS) {
        kfree(st);
        return NULL;
    }

    win_object_header_t *proc_obj = win_object_get(st, slot, gen);
    if (proc_obj) {
        proc_obj->kernel_id = proc->process_id;
        proc_obj->exit_status = NT_STATUS_PENDING;
        proc_obj->signaled = 0U;
        proc_obj->terminated = 0U;
    }

    st->self_proc_slot = slot;
    st->self_proc_gen = gen;
    proc->personality_data = st;
    return st;
}

win_object_header_t *windows_get_self_process_object(win_process_state_t *st) {
    if (!st) {
        return NULL;
    }
    return win_object_get(st, st->self_proc_slot, st->self_proc_gen);
}

void windows_destroy_process_state(bh_process_t *proc) {
    if (!proc || !proc->personality_data) {
        return;
    }

    win_process_state_t *st = (win_process_state_t *)proc->personality_data;
    proc->personality_data = NULL;

    win_object_header_t *self_obj = windows_get_self_process_object(st);
    if (self_obj && !self_obj->terminated) {
        self_obj->terminated = 1U;
        self_obj->signaled = 1U;
        if (self_obj->exit_status == NT_STATUS_PENDING) {
            self_obj->exit_status = NT_STATUS_SUCCESS;
        }
    }

    /* Close all remaining handles cleanly, bypassing protect-from-close on teardown. */
    for (uint32_t i = 0U; i < WIN_MAX_HANDLES; ++i) {
        if (st->handles[i].in_use) {
            win_object_header_t *obj =
                win_object_get(st, st->handles[i].obj_slot, st->handles[i].obj_generation);
            if (obj) {
                if (obj->handle_count > 0U) {
                    obj->handle_count--;
                }
                win_object_unref(obj);
            }
            st->handles[i].in_use = 0U;
        }
    }

    if (self_obj) {
        win_object_unref(self_obj);
    }

    kfree(st);
}
