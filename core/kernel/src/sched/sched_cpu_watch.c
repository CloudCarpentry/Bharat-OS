#include "sched/sched.h"
#include "sched_internal.h"
#include "console/console_core.h"

/*
 * Which CPUs still answer requests. Each CPU counts how often it served its queues, and
 * every other CPU watches that count with its own ticks, so no clocks are compared.
 *
 * Silence only means that nothing new should depend on that CPU. It may be slow and
 * continue later, so whatever it owns, or may still use, has to be left alone.
 */
#define SCHED_CPU_SILENT_SECONDS 5U

void sched_note_served(void) {
  sched_rq_t *rq = sched_local_rq();
  __atomic_store_n(&rq->served, rq->served + 1U, __ATOMIC_RELEASE);

  for (uint32_t cpu = 0; cpu < g_active_core_count; ++cpu) {
    uint32_t served = __atomic_load_n(&g_cpu_locals[cpu].runqueue.served, __ATOMIC_ACQUIRE);
    if (served != rq->watched[cpu].served) {
      rq->watched[cpu].served = served;
      rq->watched[cpu].tick = rq->total_ticks;
    }
  }
}

bool sched_cpu_is_silent(uint32_t cpu) {
  const sched_rq_t *rq = sched_local_rq();
  /* Without a tick here nothing measures the time */
  return sched_core_id_valid(cpu) && cpu != sched_current_core_or_panic() && rq->tick_running &&
         __atomic_load_n(&g_cpu_locals[cpu].runqueue.tick_running, __ATOMIC_ACQUIRE) &&
         rq->total_ticks - rq->watched[cpu].tick > SCHED_CPU_SILENT_SECONDS * rq->tick_hz;
}

/* Called by each CPU's monitor thread. Every CPU reports on the next one, so one line
 * appears for each change, also if the boot CPU is the silent one. */
void sched_report_silence(void) {
  static bool reported[MAX_SUPPORTED_CORES];
  uint32_t cpu = (sched_current_core_or_panic() + 1U) % g_active_core_count;
  bool silent = sched_cpu_is_silent(cpu);
  if (silent != reported[cpu]) {
    reported[cpu] = silent;
    console_log(CONSOLE_LEVEL_WARN, "SCHED: CPU %u %s\n", cpu,
                silent ? "does not answer" : "answers again");
  }
}
