/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_SHELL_TASKBAR_H
#define BHARAT_SHELL_TASKBAR_H

#include "bharat_shell.h"
#include "lvgl.h"

/* The bar at the bottom of a desktop, with the menu of the programs and a button for each
 * window. Only shell_ui.c uses this. */

/* 0 where the shell has no windows, see bh_shell_set_desktop() */
int32_t bh_shell_taskbar_height(void);
/* Before the styles or the screen change */
void bh_shell_taskbar_remove(void);
/* add_logo puts the logo for the start button into its parent */
void bh_shell_taskbar_create(lv_obj_t *(*add_logo)(lv_obj_t *parent));
/* A program of the menu, BH_PROGRAM_* */
void bh_shell_taskbar_start_program(int32_t id);
void bh_shell_taskbar_theme_changed(uint32_t theme);

#endif
