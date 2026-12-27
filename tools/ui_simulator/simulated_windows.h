/* SPDX-License-Identifier: MIT */
#ifndef BH_SIM_WINDOWS_H
#define BH_SIM_WINDOWS_H

#include "bharat_shell.h"

#include <stdbool.h>
#include <stdint.h>

/* In place of the display broker and init. The windows are only a list: the simulator shows the
 * shell alone, and the programs do not run here. */

/* Forgets all windows. enabled: this device has windows at all. */
void bh_sim_windows_start(bool enabled);

/* Opens two windows and the menu. False if this device has none. */
bool bh_sim_open_menu(void);

/* For tests */
#define BH_SIM_START_MS 500U /* from the request until the window is there */
size_t bh_sim_windows(bh_shell_window_t *out);
void bh_sim_window_focus(const char *title); /* NULL: the desktop */
void bh_sim_window_close(const char *title);
extern struct bh_sim_front {
    uint32_t panel_height;
    bh_shell_area_t menu; /* width 0: none */
    uint32_t theme;
    bool init_is_busy; /* it takes no request */
    bool starts_fail;  /* it takes them, and nothing comes */
    bool news_is_late; /* the shell is not told about what it changed */
} bh_sim_front;

#endif
