/* SPDX-License-Identifier: MIT */
#ifndef BH_SIM_PNG_H
#define BH_SIM_PNG_H

#include <stdbool.h>
#include <stdint.h>

/* Writes 0x00RRGGBB pixels. The file is not compressed, and the same pixels always give the
 * same bytes. */
bool bh_png_write(const char *path, const uint32_t *pixels, uint32_t width, uint32_t height);

#endif
