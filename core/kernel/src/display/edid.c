/* SPDX-License-Identifier: MIT */
#include "display/edid.h"

#define FIRST_TIMING 54U

bool bh_edid_preferred_size(const uint8_t block[BH_EDID_BLOCK_SIZE], uint32_t *width, uint32_t *height) {
    static const uint8_t header[8] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    uint8_t sum = 0;
    for (uint32_t i = 0; i < BH_EDID_BLOCK_SIZE; ++i) sum = (uint8_t)(sum + block[i]);
    if (sum != 0U) return false;
    for (uint32_t i = 0; i < sizeof(header); ++i) {
        if (block[i] != header[i]) return false;
    }

    /* A pixel clock of zero marks text, such as the name of the monitor, and not a timing */
    const uint8_t *timing = &block[FIRST_TIMING];
    if (timing[0] == 0U && timing[1] == 0U) return false;
    const uint32_t across = timing[2] | ((uint32_t)(timing[4] & 0xF0U) << 4);
    const uint32_t down = timing[5] | ((uint32_t)(timing[7] & 0xF0U) << 4);
    if (across == 0U || down == 0U) return false;
    *width = across;
    *height = down;
    return true;
}
