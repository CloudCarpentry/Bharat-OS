/* SPDX-License-Identifier: MIT */
#include "bharat_lvgl.h"
#include "lvgl.h"
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#include <bharat/uapi/syscall/bh_syscall_numbers.h>
#include <stdint.h>

#define BHARAT_LVGL_MAX_SLEEP_MS UINT32_C(1000)
#define BHARAT_NS_PER_MS UINT64_C(1000000)

uint32_t bharat_lvgl_now_ms(void) {
  uint64_t now_ns = 0;

  if (bharat_runtime_now_ns(&now_ns) != 0) {
    return 0;
  }

  /* LVGL defines its tick source as a wrapping 32-bit millisecond counter. */
  return (uint32_t)(now_ns / BHARAT_NS_PER_MS);
}

void bharat_lvgl_wait_ms(uint32_t delay_ms) {
  /* A program that never sleeps would keep the CPU from programs of lower priority */
  if (delay_ms == 0) {
    delay_ms = 1;
  }
  /* LVGL says "no timer is ready" with a very long delay */
  if (delay_ms > BHARAT_LVGL_MAX_SLEEP_MS) {
    delay_ms = BHARAT_LVGL_MAX_SLEEP_MS;
  }
  if (!bh_lvgl_window_wait(delay_ms)) {
    bharat_syscall(BH_SYS_SCHED_SLEEP, (long)delay_ms, 0, 0, 0, 0, 0);
  }
}

void bharat_lvgl_tick_init(void) { lv_tick_set_cb(bharat_lvgl_now_ms); }
