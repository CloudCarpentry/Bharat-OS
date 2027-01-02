#include "rt/rt_sync.h"
#include "console/console_core.h"
#if defined(__riscv)
#include "hal/hal_timer.h"
#endif

#ifndef BHARAT_RT_MAX_TIMERS
#define BHARAT_RT_MAX_TIMERS 8U
#endif

static bh_rt_task_t g_rt_tasks[BHARAT_RT_MAX_TASKS];
static uint32_t g_rt_task_count = 0U;
static int g_rt_current_task = -1;
static uint32_t g_rt_rr_cursor = 0U;
static volatile uint32_t g_rt_ticks_ms = 0U;
static volatile uint64_t g_rt_hw_ticks = 0ULL;
static bh_rt_timer_t g_rt_timers[BHARAT_RT_MAX_TIMERS];
static bh_rt_sched_stats_t g_rt_stats;
static uint64_t g_sched_start_ns = 0ULL;

/* Linker symbols from riscv32_mcu_sram.ld.in (weak fallback for host tests) */
extern uint8_t __sram_origin[] __attribute__((weak));
extern uint8_t __sram_length[] __attribute__((weak));
extern uint8_t __sram_code_start[] __attribute__((weak));
extern uint8_t __sram_code_end[] __attribute__((weak));
extern uint8_t __rodata_start[] __attribute__((weak));
extern uint8_t __rodata_end[] __attribute__((weak));
extern uint8_t __data_start[] __attribute__((weak));
extern uint8_t __data_end[] __attribute__((weak));
extern uint8_t __bss_start[] __attribute__((weak));
extern uint8_t __bss_end[] __attribute__((weak));
extern uint8_t __heap_size[] __attribute__((weak));
extern uint8_t __stack_size[] __attribute__((weak));
extern uint8_t __static_end[] __attribute__((weak));
extern uint8_t __bootrom_reserved_start[] __attribute__((weak));
extern uint8_t __bootrom_reserved_end[] __attribute__((weak));

uint32_t bh_rt_irq_save(void) {
#if defined(__riscv)
    uint32_t mstatus = 0U;
    __asm__ volatile("csrrci %0, mstatus, 8" : "=r"(mstatus) :: "memory");
    return mstatus;
#else
    return 0U;
#endif
}

void bh_rt_irq_restore(uint32_t state) {
#if defined(__riscv)
    if (state & 8U) {
        __asm__ volatile("csrsi mstatus, 8" ::: "memory");
    }
#else
    (void)state;
#endif
}

uint32_t bh_rt_now_ms(void) {
    return g_rt_ticks_ms;
}

uint64_t bh_rt_now_ns(void) {
#if defined(__riscv)
    return hal_timer_read_ns();
#else
    return (uint64_t)g_rt_ticks_ms * 1000000ULL;
#endif
}

void bh_rt_hw_tick_isr(uint32_t delta_ms) {
    g_rt_ticks_ms += delta_ms;
    g_rt_hw_ticks += delta_ms;
}

void bh_rt_test_tick_advance(uint32_t delta_ms) {
#if !defined(__riscv) || defined(BHARAT_RT_ENABLE_TEST_TICK)
    uint32_t s = bh_rt_irq_save();
    g_rt_ticks_ms += delta_ms;
    g_rt_hw_ticks += delta_ms;
    bh_rt_irq_restore(s);
#else
    (void)delta_ms;
#endif
}

static void bh_rt_idle_wait(void) {
    g_rt_stats.idle_wfi_count++;
#if defined(__riscv)
    __asm__ volatile("wfi" ::: "memory");
#endif
}

void bh_rt_delay_ms(uint32_t ms) {
    uint32_t start = bh_rt_now_ms();
    while ((uint32_t)(bh_rt_now_ms() - start) < ms) {
        bh_rt_idle_wait();
    }
}

void bh_rt_sched_init(void) {
    uint32_t s = bh_rt_irq_save();
    g_rt_task_count = 0U;
    g_rt_current_task = -1;
    g_rt_rr_cursor = 0U;
    g_rt_ticks_ms = 0U;
    g_rt_hw_ticks = 0ULL;
    g_rt_stats.hw_ticks = 0ULL;
    g_rt_stats.idle_wfi_count = 0ULL;
    g_rt_stats.busy_us = 0ULL;
    g_rt_stats.total_us = 0ULL;
    g_rt_stats.sched_dispatches = 0U;
    g_sched_start_ns = bh_rt_now_ns();
    for (uint32_t i = 0; i < BHARAT_RT_MAX_TASKS; i++) {
        g_rt_tasks[i].state = BH_RT_TASK_UNUSED;
    }
    for (uint32_t i = 0; i < BHARAT_RT_MAX_TIMERS; i++) {
        g_rt_timers[i].active = false;
        g_rt_timers[i].fire_count = 0U;
    }
    bh_rt_irq_restore(s);
}

int bh_rt_task_create(const char *name, bh_rt_task_fn_t entry, void *arg,
                      uint8_t priority, uint32_t period_ms, uint32_t watchdog_ms) {
    if (!entry || g_rt_task_count >= BHARAT_RT_MAX_TASKS) {
        return BH_RT_ERR_NOMEM;
    }
    uint32_t s = bh_rt_irq_save();
    int id = (int)g_rt_task_count++;
    bh_rt_task_t *t = &g_rt_tasks[id];
    t->name = name ? name : "rt_task";
    t->entry = entry;
    t->arg = arg;
    t->priority = priority;
    t->period_ms = period_ms;
    t->next_run_ms = g_rt_ticks_ms;
    t->run_count = 0U;
    t->missed_deadlines = 0U;
    t->last_exec_us = 0U;
    t->max_exec_us = 0U;
    t->total_exec_us = 0ULL;
    t->state = BH_RT_TASK_READY;
    t->watchdog_enabled = (watchdog_ms > 0U);
    t->watchdog_timeout_ms = watchdog_ms;
    t->last_heartbeat_ms = g_rt_ticks_ms;
    bh_rt_irq_restore(s);
    return id;
}

void bh_rt_task_heartbeat(int task_id) {
    if (task_id >= 0 && (uint32_t)task_id < g_rt_task_count) {
        g_rt_tasks[task_id].last_heartbeat_ms = g_rt_ticks_ms;
    }
}

bh_rt_status_t bh_rt_task_wake(int task_id) {
    if (task_id < 0 || (uint32_t)task_id >= g_rt_task_count) {
        return BH_RT_ERR_INVALID;
    }
    uint32_t s = bh_rt_irq_save();
    if (g_rt_tasks[task_id].state == BH_RT_TASK_BLOCKED ||
        g_rt_tasks[task_id].state == BH_RT_TASK_SUSPENDED) {
        g_rt_tasks[task_id].state = BH_RT_TASK_READY;
        g_rt_tasks[task_id].next_run_ms = g_rt_ticks_ms;
    }
    bh_rt_irq_restore(s);
    return BH_RT_OK;
}

bh_rt_status_t bh_rt_task_block(int task_id) {
    if (task_id < 0 || (uint32_t)task_id >= g_rt_task_count) {
        return BH_RT_ERR_INVALID;
    }
    uint32_t s = bh_rt_irq_save();
    if (g_rt_tasks[task_id].state == BH_RT_TASK_READY ||
        g_rt_tasks[task_id].state == BH_RT_TASK_RUNNING) {
        g_rt_tasks[task_id].state = BH_RT_TASK_BLOCKED;
    }
    bh_rt_irq_restore(s);
    return BH_RT_OK;
}

bool bh_rt_sched_run_once(void) {
    bh_rt_timers_poll();
    uint32_t now = g_rt_ticks_ms;
    int best = -1;
    uint8_t best_prio = 255U;

    if (g_rt_task_count > 0U) {
        for (uint32_t offset = 0U; offset < g_rt_task_count; offset++) {
            uint32_t i = (g_rt_rr_cursor + offset) % g_rt_task_count;
            bh_rt_task_t *t = &g_rt_tasks[i];
            if (t->state == BH_RT_TASK_READY && (int32_t)(now - t->next_run_ms) >= 0) {
                if (best < 0 || t->priority < best_prio) {
                    best_prio = t->priority;
                    best = (int)i;
                }
            }
            if (t->watchdog_enabled && t->state != BH_RT_TASK_COMPLETED &&
                (uint32_t)(now - t->last_heartbeat_ms) > t->watchdog_timeout_ms) {
                t->missed_deadlines++;
                t->last_heartbeat_ms = now;
            }
        }
    }

    if (best >= 0) {
        bh_rt_task_t *t = &g_rt_tasks[best];
        g_rt_current_task = best;
        g_rt_rr_cursor = ((uint32_t)best + 1U) % g_rt_task_count;
        t->state = BH_RT_TASK_RUNNING;

        uint64_t t0_ns = bh_rt_now_ns();
        t->entry(t->arg);
        uint64_t t1_ns = bh_rt_now_ns();

        uint32_t exec_us = (t1_ns >= t0_ns) ? (uint32_t)((t1_ns - t0_ns) / 1000ULL) : 0U;
        t->last_exec_us = exec_us;
        t->total_exec_us += exec_us;
        if (exec_us > t->max_exec_us) {
            t->max_exec_us = exec_us;
        }
        g_rt_stats.busy_us += exec_us;
        g_rt_stats.sched_dispatches++;

        t->run_count++;
        uint32_t after_ms = g_rt_ticks_ms;
        t->last_heartbeat_ms = after_ms;

        if (t->state == BH_RT_TASK_RUNNING) {
            if (t->period_ms > 0U) {
                t->next_run_ms += t->period_ms;
                if ((int32_t)(after_ms - t->next_run_ms) > 0) {
                    t->missed_deadlines++;
                    t->next_run_ms = after_ms + t->period_ms;
                }
                t->state = BH_RT_TASK_READY;
            } else {
                t->state = BH_RT_TASK_COMPLETED;
            }
        }
        g_rt_current_task = -1;
        return true;
    }
    return false;
}

void bh_rt_sched_run_for_ms(uint32_t duration_ms) {
    uint32_t start = bh_rt_now_ms();
    while ((uint32_t)(bh_rt_now_ms() - start) < duration_ms) {
        if (!bh_rt_sched_run_once()) {
            bh_rt_idle_wait();
        }
    }
}

void bh_rt_sched_get_stats(bh_rt_sched_stats_t *out) {
    if (!out) return;
    uint32_t s = bh_rt_irq_save();
    g_rt_stats.hw_ticks = g_rt_hw_ticks;
    uint64_t now_ns = bh_rt_now_ns();
    g_rt_stats.total_us = (now_ns >= g_sched_start_ns) ? ((now_ns - g_sched_start_ns) / 1000ULL) : 0ULL;
    out->hw_ticks = g_rt_stats.hw_ticks;
    out->idle_wfi_count = g_rt_stats.idle_wfi_count;
    out->busy_us = g_rt_stats.busy_us;
    out->total_us = g_rt_stats.total_us;
    out->sched_dispatches = g_rt_stats.sched_dispatches;
    bh_rt_irq_restore(s);
}

const bh_rt_task_t *bh_rt_task_info(int task_id) {
    if (task_id < 0 || (uint32_t)task_id >= g_rt_task_count) {
        return NULL;
    }
    return &g_rt_tasks[task_id];
}

uint32_t bh_rt_task_count(void) {
    return g_rt_task_count;
}

void bh_rt_mutex_init(bh_rt_mutex_t *m) {
    if (!m) return;
    m->locked = 0U;
    m->owner_task = 0xFFFFFFFFU;
    m->lock_count = 0U;
}

bh_rt_status_t bh_rt_mutex_trylock(bh_rt_mutex_t *m) {
    if (!m) return BH_RT_ERR_INVALID;
    uint32_t s = bh_rt_irq_save();
    if (m->locked == 0U) {
        m->locked = 1U;
        m->owner_task = (uint32_t)g_rt_current_task;
        m->lock_count = 1U;
        bh_rt_irq_restore(s);
        return BH_RT_OK;
    }
    bh_rt_irq_restore(s);
    return BH_RT_ERR_BUSY;
}

bh_rt_status_t bh_rt_mutex_lock(bh_rt_mutex_t *m) {
    return bh_rt_mutex_trylock(m);
}

bh_rt_status_t bh_rt_mutex_unlock(bh_rt_mutex_t *m) {
    if (!m) return BH_RT_ERR_INVALID;
    uint32_t s = bh_rt_irq_save();
    if (m->locked == 0U) {
        bh_rt_irq_restore(s);
        return BH_RT_ERR_INVALID;
    }
    if (m->owner_task != (uint32_t)g_rt_current_task) {
        bh_rt_irq_restore(s);
        return BH_RT_ERR_PERM;
    }
    m->locked = 0U;
    m->owner_task = 0xFFFFFFFFU;
    m->lock_count = 0U;
    bh_rt_irq_restore(s);
    return BH_RT_OK;
}

void bh_rt_sem_init(bh_rt_sem_t *s, int32_t initial, int32_t max_count) {
    if (!s) return;
    s->count = initial;
    s->max_count = max_count > 0 ? max_count : 1;
}

bh_rt_status_t bh_rt_sem_take(bh_rt_sem_t *s) {
    if (!s) return BH_RT_ERR_INVALID;
    uint32_t irq = bh_rt_irq_save();
    if (s->count > 0) {
        s->count--;
        bh_rt_irq_restore(irq);
        return BH_RT_OK;
    }
    bh_rt_irq_restore(irq);
    return BH_RT_ERR_BUSY;
}

bh_rt_status_t bh_rt_sem_give(bh_rt_sem_t *s) {
    if (!s) return BH_RT_ERR_INVALID;
    uint32_t irq = bh_rt_irq_save();
    if (s->count < s->max_count) {
        s->count++;
        bh_rt_irq_restore(irq);
        return BH_RT_OK;
    }
    bh_rt_irq_restore(irq);
    return BH_RT_ERR_FULL;
}

void bh_rt_event_init(bh_rt_event_t *e) {
    if (e) e->flags = 0U;
}

void bh_rt_event_set(bh_rt_event_t *e, uint32_t mask) {
    if (!e) return;
    uint32_t irq = bh_rt_irq_save();
    e->flags |= mask;
    bh_rt_irq_restore(irq);
}

uint32_t bh_rt_event_take(bh_rt_event_t *e, uint32_t mask) {
    if (!e) return 0U;
    uint32_t irq = bh_rt_irq_save();
    uint32_t matched = e->flags & mask;
    e->flags &= ~matched;
    bh_rt_irq_restore(irq);
    return matched;
}

uint32_t bh_rt_event_peek(const bh_rt_event_t *e) {
    return e ? e->flags : 0U;
}

bh_rt_status_t bh_rt_mqueue_init(bh_rt_mqueue_t *q, void *storage, uint16_t item_size, uint16_t capacity) {
    if (!q || !storage || item_size == 0U || capacity == 0U) {
        return BH_RT_ERR_INVALID;
    }
    q->buffer = (uint8_t *)storage;
    q->item_size = item_size;
    q->capacity = capacity;
    q->count = 0U;
    q->head = 0U;
    q->tail = 0U;
    q->dropped = 0U;
    return BH_RT_OK;
}

bh_rt_status_t bh_rt_mqueue_send(bh_rt_mqueue_t *q, const void *item) {
    if (!q || !item || !q->buffer) return BH_RT_ERR_INVALID;
    uint32_t irq = bh_rt_irq_save();
    if (q->count >= q->capacity) {
        q->dropped++;
        bh_rt_irq_restore(irq);
        return BH_RT_ERR_FULL;
    }
    uint8_t *dst = q->buffer + ((uint32_t)q->tail * q->item_size);
    const uint8_t *src = (const uint8_t *)item;
    for (uint16_t i = 0; i < q->item_size; i++) {
        dst[i] = src[i];
    }
    q->tail = (uint16_t)((q->tail + 1U) % q->capacity);
    q->count++;
    bh_rt_irq_restore(irq);
    return BH_RT_OK;
}

bh_rt_status_t bh_rt_mqueue_recv(bh_rt_mqueue_t *q, void *out_item) {
    if (!q || !out_item || !q->buffer) return BH_RT_ERR_INVALID;
    uint32_t irq = bh_rt_irq_save();
    if (q->count == 0U) {
        bh_rt_irq_restore(irq);
        return BH_RT_ERR_EMPTY;
    }
    const uint8_t *src = q->buffer + ((uint32_t)q->head * q->item_size);
    uint8_t *dst = (uint8_t *)out_item;
    for (uint16_t i = 0; i < q->item_size; i++) {
        dst[i] = src[i];
    }
    q->head = (uint16_t)((q->head + 1U) % q->capacity);
    q->count--;
    bh_rt_irq_restore(irq);
    return BH_RT_OK;
}

int bh_rt_timer_start(uint32_t period_ms, bool periodic, bh_rt_timer_cb_t cb, void *arg) {
    if (!cb || period_ms == 0U) return BH_RT_ERR_INVALID;
    uint32_t s = bh_rt_irq_save();
    for (uint32_t i = 0; i < BHARAT_RT_MAX_TIMERS; i++) {
        if (!g_rt_timers[i].active) {
            g_rt_timers[i].active = true;
            g_rt_timers[i].periodic = periodic;
            g_rt_timers[i].period_ms = period_ms;
            g_rt_timers[i].next_expiry_ms = g_rt_ticks_ms + period_ms;
            g_rt_timers[i].fire_count = 0U;
            g_rt_timers[i].cb = cb;
            g_rt_timers[i].arg = arg;
            bh_rt_irq_restore(s);
            return (int)i;
        }
    }
    bh_rt_irq_restore(s);
    return BH_RT_ERR_NOMEM;
}

void bh_rt_timer_stop(int timer_id) {
    if (timer_id >= 0 && (uint32_t)timer_id < BHARAT_RT_MAX_TIMERS) {
        uint32_t s = bh_rt_irq_save();
        g_rt_timers[timer_id].active = false;
        bh_rt_irq_restore(s);
    }
}

bh_rt_status_t bh_rt_timer_restart(int timer_id, uint32_t period_ms) {
    if (timer_id < 0 || (uint32_t)timer_id >= BHARAT_RT_MAX_TIMERS || period_ms == 0U) {
        return BH_RT_ERR_INVALID;
    }
    uint32_t s = bh_rt_irq_save();
    bh_rt_timer_t *tm = &g_rt_timers[timer_id];
    if (!tm->cb) {
        bh_rt_irq_restore(s);
        return BH_RT_ERR_INVALID;
    }
    /* Policy: restart schedules next expiry at now + period_ms (no catch-up burst) */
    tm->period_ms = period_ms;
    tm->next_expiry_ms = g_rt_ticks_ms + period_ms;
    tm->active = true;
    bh_rt_irq_restore(s);
    return BH_RT_OK;
}

const bh_rt_timer_t *bh_rt_timer_info(int timer_id) {
    if (timer_id < 0 || (uint32_t)timer_id >= BHARAT_RT_MAX_TIMERS) {
        return NULL;
    }
    return &g_rt_timers[timer_id];
}

void bh_rt_timers_poll(void) {
    uint32_t now = g_rt_ticks_ms;
    for (uint32_t i = 0; i < BHARAT_RT_MAX_TIMERS; i++) {
        bh_rt_timer_cb_t cb = NULL;
        void *arg = NULL;
        uint32_t s = bh_rt_irq_save();
        bh_rt_timer_t *tm = &g_rt_timers[i];
        if (tm->active && (int32_t)(now - tm->next_expiry_ms) >= 0) {
            cb = tm->cb;
            arg = tm->arg;
            tm->fire_count++;
            if (tm->periodic) {
                tm->next_expiry_ms += tm->period_ms;
                /* Missed-release policy: no catch-up storm after long IRQ mask */
                if ((int32_t)(now - tm->next_expiry_ms) >= 0) {
                    tm->next_expiry_ms = now + tm->period_ms;
                }
            } else {
                tm->active = false;
            }
        }
        bh_rt_irq_restore(s);
        if (cb) {
            cb(arg);
        }
    }
}

void bh_rt_get_memory_stats(bh_rt_memory_stats_t *out) {
    if (!out) return;
    uintptr_t sram_orig = (uintptr_t)__sram_origin;
    uintptr_t sram_len = (uintptr_t)__sram_length;
    uintptr_t code_bytes = (uintptr_t)__sram_code_end - (uintptr_t)__sram_code_start;
    uintptr_t ro_bytes = (uintptr_t)__rodata_end - (uintptr_t)__rodata_start;
    uintptr_t d_bytes = (uintptr_t)__data_end - (uintptr_t)__data_start;
    uintptr_t b_bytes = (uintptr_t)__bss_end - (uintptr_t)__bss_start;
    uintptr_t h_bytes = (uintptr_t)__heap_size;
    uintptr_t st_bytes = (uintptr_t)__stack_size;
    uintptr_t total = (uintptr_t)__static_end - sram_orig + st_bytes;
    uintptr_t res_bytes = (uintptr_t)__bootrom_reserved_end - (uintptr_t)__bootrom_reserved_start;

    out->sram_origin = (uint32_t)sram_orig;
    out->sram_usable_bytes = (uint32_t)sram_len;
    out->bootrom_reserved_bytes = (uint32_t)res_bytes;
    out->text_bytes = (uint32_t)code_bytes;
    out->rodata_bytes = (uint32_t)ro_bytes;
    out->data_bytes = (uint32_t)d_bytes;
    out->bss_bytes = (uint32_t)b_bytes;
    out->heap_bytes = (uint32_t)h_bytes;
    out->stack_bytes = (uint32_t)st_bytes;
    out->total_static_bytes = (uint32_t)total;
    out->headroom_bytes = (sram_len > total) ? (uint32_t)(sram_len - total) : 0U;
}

static void print_u32(uint32_t v) {
    char buf[12];
    int idx = 11;
    buf[idx] = '\0';
    if (v == 0U) {
        console_write_raw("0", 1U);
        return;
    }
    while (v > 0U && idx > 0) {
        buf[--idx] = (char)('0' + (v % 10U));
        v /= 10U;
    }
    console_write_raw(&buf[idx], (size_t)(11 - idx));
}

void bh_rt_print_memory_report(void) {
    bh_rt_memory_stats_t st;
    bh_rt_get_memory_stats(&st);
    console_write_raw("[ARIES-RT] SRAM Memory Report (bytes): text=", 44U);
    print_u32(st.text_bytes);
    console_write_raw(" rodata=", 8U);
    print_u32(st.rodata_bytes);
    console_write_raw(" data=", 6U);
    print_u32(st.data_bytes);
    console_write_raw(" bss=", 5U);
    print_u32(st.bss_bytes);
    console_write_raw(" heap=", 6U);
    print_u32(st.heap_bytes);
    console_write_raw(" stack=", 7U);
    print_u32(st.stack_bytes);
    console_write_raw(" total=", 7U);
    print_u32(st.total_static_bytes);
    console_write_raw(" headroom=", 10U);
    print_u32(st.headroom_bytes);
    console_write_raw("\n", 1U);
}

__attribute__((weak)) int bh_aries_app_main(void) {
    console_write_raw("[ARIES-RT] Default idle Native RT payload running.\n", 51U);
    bh_rt_sched_run_for_ms(500U);
    return 0;
}
