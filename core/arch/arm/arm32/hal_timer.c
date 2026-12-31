#include "hal/hal_timer.h"
#include "hal/hal_discovery.h"
#include "hal/hal.h"
#include "hal/hal_irq.h"

static inline uint64_t arm32_read_cntpct(void) {
  uint32_t lo, hi;
  __asm__ volatile("mrrc p15, 0, %0, %1, c14" : "=r"(lo), "=r"(hi));
  return ((uint64_t)hi << 32) | lo;
}

static inline uint32_t arm32_read_cntfrq(void) {
  uint32_t frq;
  __asm__ volatile("mrc p15, 0, %0, c14, c0, 0" : "=r"(frq));
  return frq;
}

static inline void arm32_write_cntp_ctl(uint32_t val) {
  __asm__ volatile("mcr p15, 0, %0, c14, c2, 1" : : "r"(val));
}

static uint64_t g_arm32_timer_freq = 0;
static hal_timer_rate_t g_arm32_timer_rate = HAL_TIMER_RATE_GUESSED;

void hal_timer_init(void) {
  uint32_t frq = arm32_read_cntfrq();
  if (frq > 0) {
    g_arm32_timer_freq = frq;
    g_arm32_timer_rate = HAL_TIMER_RATE_STATED;
  } else {
    system_discovery_t *discovery = hal_get_system_discovery();
    if (discovery && discovery->timers[0].frequency > 0) {
      g_arm32_timer_freq = discovery->timers[0].frequency;
      g_arm32_timer_rate = HAL_TIMER_RATE_STATED;
    } else {
      g_arm32_timer_freq = 62500000ULL; /* a guess */
    }
  }
}

void hal_timer_init_cpu_local(uint32_t cpu_id) {
  (void)cpu_id;
  hal_timer_set_deadline(UINT64_MAX); /* silent until a time is set */
  arm32_write_cntp_ctl(1);
}

void hal_timer_set_deadline(uint64_t when) {
  __asm__ volatile("mcrr p15, 2, %0, %1, c14\n\tisb" : : "r"((uint32_t)when), "r"((uint32_t)(when >> 32)));
}

int hal_timer_event_start(void) {
  arm32_write_cntp_ctl(1U);
  __asm__ volatile("isb");
  return hal_interrupt_route((uint32_t)hal_irq_timer_vector(), hal_cpu_get_id());
}

uint64_t hal_timer_read_counter(void) { return arm32_read_cntpct(); }

uint64_t hal_timer_read_freq(void) {
  if (g_arm32_timer_freq == 0) {
    uint32_t frq = arm32_read_cntfrq();
    if (frq > 0)
      return (uint64_t)frq;
    return 62500000ULL;
  }
  return g_arm32_timer_freq;
}

bool hal_timer_is_per_cpu(void) { return true; }

void hal_timer_arch_get_caps(hal_timer_caps_t *caps) {
  caps->has_counter = true;
  caps->has_monotonic_ns = true;
  caps->has_precise_oneshot = true;
  caps->has_native_absolute_deadline = true;
  caps->is_per_cpu = true;
  caps->rate = g_arm32_timer_rate;
}
