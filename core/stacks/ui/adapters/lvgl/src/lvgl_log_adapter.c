/* SPDX-License-Identifier: MIT */
#include "bharat_lvgl.h"
#include "lvgl.h"
#include <bharat/runtime/runtime.h>
#include <stdarg.h>

void bharat_lvgl_log(const char *format, ...) {
  char line[128];
  va_list args;

  va_start(args, format);
  lv_vsnprintf(line, sizeof(line), format, args);
  va_end(args);
  bharat_runtime_log(line);
}
