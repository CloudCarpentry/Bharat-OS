#include "sched/sched.h"
#include "sched_internal.h"
#include "hal/hal_boot.h"
#include "hal/hal_ipi.h"
#include "console/console_core.h"

/*
 * Boot-time proof that every online CPU schedules threads and exchanges
 * interrupts. Each CPU sets only its own bit, from its own monitor thread or
 * interrupt handler, so a CPU that is merely ONLINE never appears in a mask.
 */
#define SMP_CHECK_POLL_TICKS 20U
#define SMP_CHECK_MAX_POLLS 100U

static uint32_t g_ran_mask;  /* a thread ran, slept on the local tick and woke */
static uint32_t g_ping_mask; /* a HAL_IPI_NOP was handled */

void sched_smp_check_ping(void) {
  uint32_t core = sched_current_core_or_panic();
  __atomic_fetch_or(&g_ping_mask, 1U << core, __ATOMIC_RELEASE);
  if (core != 0U) {
    hal_ipi_send(0U, HAL_IPI_NOP); /* proves the way back */
  }
}

static bool wait_for_mask(const uint32_t *mask, uint32_t expected) {
  for (uint32_t i = 0; i < SMP_CHECK_MAX_POLLS; ++i) {
    if ((__atomic_load_n(mask, __ATOMIC_ACQUIRE) & expected) == expected) {
      return true;
    }
    sched_sleep(SMP_CHECK_POLL_TICKS);
  }
  return false;
}

static void print_mask(const char *name, uint32_t mask) {
  static const char hex[] = "0123456789ABCDEF";
  char line[48];
  size_t n = 0;
  while (*name != '\0' && n < 24U) {
    line[n++] = *name++;
  }
  for (int shift = 28; shift >= 0; shift -= 4) {
    line[n++] = hex[(mask >> shift) & 0xFU];
  }
  line[n++] = '\n';
  console_write_raw(line, n);
}

/* Runs once in each CPU's monitor thread; the boot CPU reports. */
void sched_smp_check_run(uint32_t core) {
  static bool done[MAX_SUPPORTED_CORES];
  uint32_t online = bh_smp_get_online_core_count();
  if (done[core] || online < 2U || online > 32U) {
    return;
  }
  done[core] = true;

  sched_sleep(1U);
  __atomic_fetch_or(&g_ran_mask, 1U << sched_current_core_or_panic(), __ATOMIC_RELEASE);
  if (core != 0U) {
    return;
  }

  uint32_t expected = (online == 32U) ? UINT32_MAX : ((1U << online) - 1U);
  (void)wait_for_mask(&g_ran_mask, expected);
  print_mask("SMP_SCHED_MASK: ", __atomic_load_n(&g_ran_mask, __ATOMIC_ACQUIRE));

  for (uint32_t cpu = 1; cpu < online; ++cpu) {
    hal_ipi_send(cpu, HAL_IPI_NOP);
  }
  (void)wait_for_mask(&g_ping_mask, expected);
  print_mask("SMP_IPI_MASK: ", __atomic_load_n(&g_ping_mask, __ATOMIC_ACQUIRE));
}
