/* SPDX-License-Identifier: MIT */
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "bharat/ui/images.h"
#include "bharat/ui/theme_tokens.h"

#define BACKGROUND_565                                                                                    \
    ((((BH_THEME_COLOR_BACKGROUND >> 16 & 0xFFu) * 31u + 127u) / 255u) << 11 |                            \
     (((BH_THEME_COLOR_BACKGROUND >> 8 & 0xFFu) * 63u + 127u) / 255u) << 5 |                              \
     (((BH_THEME_COLOR_BACKGROUND & 0xFFu) * 31u + 127u) / 255u))

static void check_shape(const bh_ui_image_t *image, bh_ui_image_format_t format, uint16_t side, uint32_t stride) {
    assert(image->format == format);
    assert(image->width == side && image->height == side);
    assert(image->stride_bytes == stride);
    assert(image->size_bytes == stride * side);
    assert(((uintptr_t)image->pixels & 3u) == 0);
}

static uint16_t pixel_565(const bh_ui_image_t *image, uint32_t x, uint32_t y) {
    const uint8_t *p = image->pixels + y * image->stride_bytes + x * 2u;
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t pixel_8888(const bh_ui_image_t *image, uint32_t x, uint32_t y) {
    const uint8_t *p = image->pixels + y * image->stride_bytes + x * 4u;
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int main(void) {
    const bh_ui_image_t *mono = &bh_image_logo_monochrome_16x16_mono1;
    check_shape(mono, BH_UI_IMAGE_MONO1, 16, 2);
    assert(mono->pixels[0] == 0x00 && mono->pixels[1] == 0x00);     /* empty first row */
    assert(mono->pixels[14] == 0x03 && mono->pixels[15] == 0xC0);   /* row 7: only the chip, x 6 to 9 */
    check_shape(&bh_image_logo_monochrome_32x32_mono1, BH_UI_IMAGE_MONO1, 32, 4);
    check_shape(&bh_image_anku_monochrome_32x32_mono1, BH_UI_IMAGE_MONO1, 32, 4);
    check_shape(&bh_image_icon_home_24x24_mono1, BH_UI_IMAGE_MONO1, 24, 3);

    const bh_ui_image_t *small = &bh_image_logo_small_32x32_rgb565;
    check_shape(small, BH_UI_IMAGE_RGB565, 32, 64);
    assert(pixel_565(small, 0, 0) == BACKGROUND_565);
    assert(pixel_565(small, 6, 4) == 0xFCC6);  /* saffron */
    assert(pixel_565(small, 6, 28) == 0x1441); /* green */

    const bh_ui_image_t *compact = &bh_image_logo_compact_64x64_xrgb8888;
    check_shape(compact, BH_UI_IMAGE_XRGB8888, 64, 256);
    assert(pixel_8888(compact, 0, 0) == (0xFF000000u | BH_THEME_COLOR_BACKGROUND));
    assert(pixel_8888(compact, 32, 32) == 0xFFFF9933u); /* saffron of the logo, whatever the theme */
    check_shape(&bh_image_logo_compact_64x64_rgb565, BH_UI_IMAGE_RGB565, 64, 128);

    printf("UI image tests PASSED\n");
    return 0;
}
