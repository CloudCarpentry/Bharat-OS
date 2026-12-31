#include "sched/sched.h"
#include "sched_internal.h"
#include "hal/hal_timer.h"
#include "ipc/mk_proto.h"
#include "ipc_async.h"
#include "time/ktime.h"
#include "device/watchdog.h"

/*
 * An idle CPU stops its tick. It programs its timer for the next deadline that it has to
 * serve and sleeps until then, or until a device or another CPU interrupts it.
 *
 * Ticks stay the unit of all deadlines. An interrupt during a sleep first adds the ticks
 * that passed, measured with the counter of the monotonic clock, before anything reads them. The tick
 * runs again as soon as a thread other than the idle thread does.
 *
 * A CPU never sleeps longer than SCHED_IDLE_MAX_SECONDS, well below the time after which
 * the others call it silent (sched_cpu_watch.c).
 */
#define SCHED_IDLE_MAX_SECONDS 1U

/* A stop and a restart program the timer twice, so one tick has to be saved at least */
#define SCHED_IDLE_MIN_TICKS 2U

/* More ticks than this are never added at once. A machine that stood still as a whole goes on
 * with all its CPUs, and none of them may call another one silent for that time. */
#define SCHED_MAX_LOST_SECONDS 2U

void sched_tick_init(sched_rq_t *rq) {
  rq->tick_length = rq->tick_hz != 0U ? hal_timer_read_freq() / rq->tick_hz : 0U;
  rq->tick_time = hal_timer_read_counter();
  rq->charged_until = rq->tick_time;
  rq->ms_length = (uint32_t)(hal_timer_read_freq() / 1000U);
}

/* The whole ticks since total_ticks last changed. Runs in every tick and in every interrupt of a
 * sleeping CPU, so it divides only if one has passed. */
static uint64_t sched_tick_passed(const sched_rq_t *rq, uint64_t now) {
  if (rq->tick_length == 0U || now <= rq->tick_time || now - rq->tick_time < rq->tick_length) {
    return 0U;
  }
  return (now - rq->tick_time) / rq->tick_length;
}

static void sched_tick_add_passed(sched_rq_t *rq, uint64_t now) {
  const uint64_t passed = sched_tick_passed(rq, now);
  const uint64_t most = (uint64_t)SCHED_MAX_LOST_SECONDS * rq->tick_hz;
  if (passed > most) {
    rq->total_ticks += most;
    rq->tick_time = now;
  } else if (passed != 0U) {
    rq->total_ticks += passed;
    rq->tick_time += passed * rq->tick_length;
  }
}

/* One interrupt of the timer. It comes once, however many ticks passed while interrupts were off. */
void sched_tick_count(sched_rq_t *rq) {
  const uint64_t before = rq->total_ticks;
  if (rq->deferred_ticks == 0U) { /* those are still to come, one by one */
    sched_tick_add_passed(rq, hal_timer_read_counter());
  }
  if (rq->total_ticks == before) { /* the timer was a little early */
    rq->total_ticks++;
    rq->tick_time += rq->tick_length;
  }
}

/* With the ticks that this CPU has not counted yet. A deadline that starts from total_ticks
 * instead ends too early by those. */
uint64_t sched_tick_now(const sched_rq_t *rq) {
  if (!rq->tick_running) {
    return rq->total_ticks;
  }
  hal_irq_state_t irq_state = hal_irq_save_disable();
  const uint64_t passed = sched_tick_passed(rq, hal_timer_read_counter());
  const uint64_t most = (uint64_t)SCHED_MAX_LOST_SECONDS * rq->tick_hz;
  const uint64_t ticks = rq->total_ticks + (passed < most ? passed : most);
  hal_irq_restore(irq_state);
  return ticks;
}

void sched_tick_catch_up(sched_rq_t *rq) {
  if (rq->tick_stopped) {
    sched_tick_add_passed(rq, hal_timer_read_counter());
  }
}

void sched_tick_restart(sched_rq_t *rq) {
  if (rq->tick_stopped) {
    sched_tick_catch_up(rq);
    __atomic_store_n(&rq->tick_stopped, false, __ATOMIC_RELEASE);
    hal_timer_program_periodic(BH_KTIME_NS_PER_SEC / rq->tick_hz);
  }
}

static void sched_note_deadline(uint64_t *next, uint64_t deadline) {
  if (deadline < *next) {
    *next = deadline;
  }
}

/* The first tick at which this CPU has something to do, if nothing interrupts it before.
 * The current tick means that work is left that only the next tick looks at. */
static uint64_t sched_idle_until(sched_rq_t *rq) {
  if (rq->throttled != 0U || rq->runnable_count != 0U ||
      rq->ready_added || rq->move_needs_switch || rq->idle_irq_pending ||
      rq->deferred_ticks != 0U || rq->irq_work != NULL || rq->reap_head != UINT32_MAX ||
      !list_empty(&rq->retired_list) || rq->remote.resched_pending != 0U ||
      !sched_cmd_ring_empty(&rq->remote.cmd_ring) || bh_mk_local_work_pending()) {
    return rq->total_ticks;
  }
  /* Requests to other CPUs: most answers do not ring, and they can time out. */
  for (uint32_t word = 0; word < SCHED_CMD_BITMAP_WORDS; ++word) {
    if (__atomic_load_n(&rq->outbound_alloc_bitmap[word], __ATOMIC_ACQUIRE) != 0U) {
      return rq->total_ticks;
    }
  }

  uint64_t next = rq->total_ticks + (uint64_t)SCHED_IDLE_MAX_SECONDS * rq->tick_hz;
  for (list_head_t *node = rq->sleeping_list.next; node != &rq->sleeping_list;
       node = node->next) {
    const thread_slot_t *slot =
        (thread_slot_t *)(void *)((char *)node - offsetof(thread_slot_t, wait_node));
    sched_note_deadline(&next, slot->thread.wake_deadline_ticks);
  }
  for (list_head_t *node = rq->blocked_list.next; node != &rq->blocked_list;
       node = node->next) {
    const thread_slot_t *slot =
        (thread_slot_t *)(void *)((char *)node - offsetof(thread_slot_t, wait_node));
    if (slot->thread.ipc_deadline_ticks != 0U) {
      sched_note_deadline(&next, slot->thread.ipc_deadline_ticks);
    }
  }
  sched_note_deadline(&next, sched_budget_next_tick(rq));
#if defined(BHARAT_ENABLE_SW_WATCHDOG)
  const uint64_t watchdog_ns = bh_virtual_watchdog_remaining_ns();
  if (watchdog_ns != UINT64_MAX) {
    sched_note_deadline(&next, rq->total_ticks + sched_ticks_for_ns(watchdog_ns));
  }
#endif
  if (sched_current_core_or_panic() == 0U) { /* it serves these for all CPUs */
    const ipc_async_request_t *request = ipc_async_timeout_peek();
    if (request && request->deadline_ticks != 0U) {
      sched_note_deadline(&next, request->deadline_ticks);
    }
  }
  return next;
}

/* Called with interrupts off, so whatever arrives from here on ends the wait. */
void sched_tick_prepare_idle(void) {
  sched_rq_t *rq = sched_local_rq();
  if (!rq->tick_running || !rq->idle_for_a_tick || rq->tick_length == 0U) {
    return;
  }
  uint64_t until = sched_idle_until(rq);
  if (rq->tick_stopped && rq->tick_stopped_until <= until) {
    return; /* The timer is set. Interrupts must not push the longest sleep further out. */
  }

  uint64_t now = hal_timer_read_counter();
  if (!rq->tick_stopped && now < rq->tick_time) {
    rq->tick_time = now;
  }
  uint64_t wake_time = rq->tick_time + (until - rq->total_ticks) * rq->tick_length;
  if (until <= rq->total_ticks || wake_time < now + SCHED_IDLE_MIN_TICKS * rq->tick_length) {
    sched_tick_restart(rq);
    return;
  }
  sched_tick_add_passed(rq, now);
  rq->tick_stopped_until = until;
  __atomic_store_n(&rq->tick_stopped, true, __ATOMIC_RELEASE);
  hal_timer_program_oneshot((wake_time - now) * (BH_KTIME_NS_PER_SEC / rq->tick_hz) /
                            rq->tick_length);
}

void sched_idle_loop(void) {
  while (1) {
    hal_irq_state_t irq_state = hal_irq_save_disable();
    if (!sched_local_rq()->tick_running) {
      hal_irq_restore(irq_state);
      hal_cpu_halt();
      continue;
    }
    sched_tick_prepare_idle();
    hal_cpu_wait_for_interrupt();
  }
}
