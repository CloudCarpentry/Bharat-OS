/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_DISPLAY_EDID_H
#define BHARAT_DISPLAY_EDID_H

#include <stdbool.h>
#include <stdint.h>

#define BH_EDID_BLOCK_SIZE 128U

/* The size in pixels that a monitor asks for: its first detailed timing (EDID 1.3 and 1.4).
 * False, and nothing written, if the block is damaged or names no size. */
bool bh_edid_preferred_size(const uint8_t block[BH_EDID_BLOCK_SIZE], uint32_t *width, uint32_t *height);

#endif
