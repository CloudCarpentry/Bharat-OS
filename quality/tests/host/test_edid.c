/* The size that a monitor asks for, and blocks that must not be believed. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "display/edid.h"

#define TIMING 54U

static void finish(uint8_t *block) {
    uint8_t sum = 0;
    block[127] = 0;
    for (uint32_t i = 0; i < 127U; ++i) sum = (uint8_t)(sum + block[i]);
    block[127] = (uint8_t)(0U - sum);
}

static void make(uint8_t *block, uint32_t width, uint32_t height) {
    static const uint8_t header[8] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    memset(block, 0, BH_EDID_BLOCK_SIZE);
    memcpy(block, header, sizeof(header));
    block[TIMING] = 0x64; /* pixel clock */
    block[TIMING + 1U] = 0x19;
    block[TIMING + 2U] = (uint8_t)width;
    block[TIMING + 3U] = 0xA0; /* blanking, which is not part of the size */
    block[TIMING + 4U] = (uint8_t)((width >> 8) << 4 | 0x0FU);
    block[TIMING + 5U] = (uint8_t)height;
    block[TIMING + 6U] = 0x1E;
    block[TIMING + 7U] = (uint8_t)((height >> 8) << 4 | 0x0FU);
    finish(block);
}

static void refused(const uint8_t *block) {
    uint32_t width = 7, height = 9;
    assert(!bh_edid_preferred_size(block, &width, &height));
    assert(width == 7U && height == 9U);
}

int main(void) {
    static const uint32_t sizes[][2] = {{240, 240}, {480, 800}, {800, 480}, {1280, 480}, {1920, 1080}, {4095, 4095}};
    uint8_t block[BH_EDID_BLOCK_SIZE];
    for (uint32_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        uint32_t width = 0, height = 0;
        make(block, sizes[i][0], sizes[i][1]);
        assert(bh_edid_preferred_size(block, &width, &height));
        assert(width == sizes[i][0] && height == sizes[i][1]);
    }

    make(block, 800, 480);
    block[60] ^= 1U; /* the sum is wrong */
    refused(block);
    make(block, 800, 480);
    block[1] = 0xFE; /* the sum is right, but this is not an EDID */
    finish(block);
    refused(block);
    make(block, 800, 480);
    block[TIMING] = block[TIMING + 1U] = 0; /* a text, not a timing */
    finish(block);
    refused(block);
    make(block, 0, 480);
    refused(block);
    make(block, 800, 0);
    refused(block);
    memset(block, 0, sizeof(block)); /* no monitor: the sum of nothing is right */
    refused(block);
    memset(block, 0xFF, sizeof(block));
    refused(block);
    puts("EDID: PASS");
    return 0;
}
