#ifndef BHARAT_RT_SYNC_H
#define BHARAT_RT_SYNC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef BHARAT_RT_MAX_TASKS
#define BHARAT_RT_MAX_TASKS 8U
#endif

#ifndef BHARAT_RT_TASK_STACK_SIZE
#define BHARAT_RT_TASK_STACK_SIZE 1536U
#endif

typedef enum {
    BH_RT_OK = 0,
    BH_RT_ERR_INVALID = -1,
    BH_RT_ERR_NOMEM = -2,
    BH_RT_ERR_TIMEOUT = -3,
    BH_RT_ERR_BUSY = -4,
    BH_RT_ERR_FULL = -5,
    BH_RT_ERR_EMPTY = -6,
    BH_RT_ERR_PERM = -7
} bh_rt_status_t;

typedef enum {
    BH_RT_TASK_UNUSED = 0,
    BH_RT_TASK_READY = 1,
    BH_RT_TASK_RUNNING = 2,
    BH_RT_TASK_BLOCKED = 3,
    BH_RT_TASK_SUSPENDED = 4,
    BH_RT_TASK_COMPLETED = 5
} bh_rt_task_state_t;

typedef void (*bh_rt_task_fn_t)(void *arg);

typedef struct {
    const char *name;
    bh_rt_task_fn_t entry;
    void *arg;
    uint32_t period_ms;
    uint32_t next_run_ms;
    uint32_t run_count;
    uint32_t missed_deadlines;
    uint32_t last_exec_us;
    uint32_t max_exec_us;
    uint64_t total_exec_us;
    uint8_t priority;
    bh_rt_task_state_t state;
    bool watchdog_enabled;
    uint32_t last_heartbeat_ms;
    uint32_t watchdog_timeout_ms;
} bh_rt_task_t;

typedef struct {
    volatile uint32_t locked;
    uint32_t owner_task;
    uint32_t lock_count;
} bh_rt_mutex_t;

typedef struct {
    volatile int32_t count;
    int32_t max_count;
} bh_rt_sem_t;

typedef struct {
    volatile uint32_t flags;
} bh_rt_event_t;

typedef struct {
    uint8_t *buffer;
    uint16_t item_size;
    uint16_t capacity;
    uint16_t count;
    uint16_t head;
    uint16_t tail;
    uint32_t dropped;
} bh_rt_mqueue_t;

typedef void (*bh_rt_timer_cb_t)(void *arg);

typedef struct {
    bool active;
    bool periodic;
    uint32_t period_ms;
    uint32_t next_expiry_ms;
    uint32_t fire_count;
    bh_rt_timer_cb_t cb;
    void *arg;
} bh_rt_timer_t;

typedef struct {
    uint32_t sram_origin;
    uint32_t sram_usable_bytes;
    uint32_t bootrom_reserved_bytes;
    uint32_t text_bytes;
    uint32_t rodata_bytes;
    uint32_t data_bytes;
    uint32_t bss_bytes;
    uint32_t heap_bytes;
    uint32_t stack_bytes;
    uint32_t total_static_bytes;
    uint32_t headroom_bytes;
} bh_rt_memory_stats_t;

typedef struct {
    uint64_t hw_ticks;
    uint64_t idle_wfi_count;
    uint64_t busy_us;
    uint64_t total_us;
    uint32_t sched_dispatches;
} bh_rt_sched_stats_t;

/* Critical section (interrupt-safe, single-core RV32IM) */
uint32_t bh_rt_irq_save(void);
void bh_rt_irq_restore(uint32_t state);

/* Monotonic RT tick (milliseconds) and high-res time (nanoseconds) */
uint32_t bh_rt_now_ms(void);
uint64_t bh_rt_now_ns(void);
void bh_rt_hw_tick_isr(uint32_t delta_ms);
void bh_rt_delay_ms(uint32_t ms);

/* Explicit test-only synthetic tick advancement (host unit tests only) */
void bh_rt_test_tick_advance(uint32_t delta_ms);

/*
 * Static trusted task composition & cooperative/periodic RT scheduler.
 * Note: Tasks are callback-based run-to-completion units scheduled by
 * priority and round-robin fairness on hardware timer ticks (not preemptive
 * independent thread stacks).
 */
void bh_rt_sched_init(void);
int bh_rt_task_create(const char *name, bh_rt_task_fn_t entry, void *arg,
                      uint8_t priority, uint32_t period_ms, uint32_t watchdog_ms);
void bh_rt_task_heartbeat(int task_id);
bh_rt_status_t bh_rt_task_wake(int task_id);
bh_rt_status_t bh_rt_task_block(int task_id);
bool bh_rt_sched_run_once(void);
void bh_rt_sched_run_for_ms(uint32_t duration_ms);
void bh_rt_sched_get_stats(bh_rt_sched_stats_t *out);
const bh_rt_task_t *bh_rt_task_info(int task_id);
uint32_t bh_rt_task_count(void);

/* Mutexes (with strict ownership checking) */
void bh_rt_mutex_init(bh_rt_mutex_t *m);
bh_rt_status_t bh_rt_mutex_lock(bh_rt_mutex_t *m);
bh_rt_status_t bh_rt_mutex_trylock(bh_rt_mutex_t *m);
bh_rt_status_t bh_rt_mutex_unlock(bh_rt_mutex_t *m);

/* Semaphores */
void bh_rt_sem_init(bh_rt_sem_t *s, int32_t initial, int32_t max_count);
bh_rt_status_t bh_rt_sem_take(bh_rt_sem_t *s);
bh_rt_status_t bh_rt_sem_give(bh_rt_sem_t *s);

/* Event notifications (ISR-safe) */
void bh_rt_event_init(bh_rt_event_t *e);
void bh_rt_event_set(bh_rt_event_t *e, uint32_t mask);
uint32_t bh_rt_event_take(bh_rt_event_t *e, uint32_t mask);
uint32_t bh_rt_event_peek(const bh_rt_event_t *e);

/* Bounded message queues (ISR-safe) */
bh_rt_status_t bh_rt_mqueue_init(bh_rt_mqueue_t *q, void *storage, uint16_t item_size, uint16_t capacity);
bh_rt_status_t bh_rt_mqueue_send(bh_rt_mqueue_t *q, const void *item);
bh_rt_status_t bh_rt_mqueue_recv(bh_rt_mqueue_t *q, void *out_item);

/* Periodic & one-shot software timers */
int bh_rt_timer_start(uint32_t period_ms, bool periodic, bh_rt_timer_cb_t cb, void *arg);
void bh_rt_timer_stop(int timer_id);
bh_rt_status_t bh_rt_timer_restart(int timer_id, uint32_t period_ms);
const bh_rt_timer_t *bh_rt_timer_info(int timer_id);
void bh_rt_timers_poll(void);

/* Memory accounting */
void bh_rt_get_memory_stats(bh_rt_memory_stats_t *out);
void bh_rt_print_memory_report(void);

/* Application entry point selected at build time (returns 0 on PASS, nonzero on FAIL) */
int bh_aries_app_main(void);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_RT_SYNC_H */
