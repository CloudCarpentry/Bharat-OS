#include "thejas32_display.h"
#include "thejas32_spi.h"
#include "thejas32_gpio.h"

/* Single-scanline RGB565 buffer: 160 * 2 = 320 bytes (no 40 KiB full framebuffer) */
static uint16_t g_scanline_buf[ARIES_DISP_WIDTH];

static void disp_write_cmd(uint8_t cmd) {
    thejas32_gpio_write(16U, false); /* DC = 0 */
    thejas32_spi_cs(THEJAS32_SPI1_BASE, 0x01U, true);
    (void)thejas32_spi_xfer_byte(THEJAS32_SPI1_BASE, cmd);
    thejas32_spi_cs(THEJAS32_SPI1_BASE, 0x01U, false);
}

static void disp_write_data(const uint8_t *data, uint32_t len) {
    thejas32_gpio_write(16U, true); /* DC = 1 */
    thejas32_spi_cs(THEJAS32_SPI1_BASE, 0x01U, true);
    (void)thejas32_spi_transfer(THEJAS32_SPI1_BASE, data, NULL, len);
    thejas32_spi_cs(THEJAS32_SPI1_BASE, 0x01U, false);
}

static void disp_set_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
    uint8_t col[4] = {(uint8_t)(x >> 8), (uint8_t)x, (uint8_t)((x + w - 1U) >> 8), (uint8_t)(x + w - 1U)};
    uint8_t row[4] = {(uint8_t)(y >> 8), (uint8_t)y, (uint8_t)((y + h - 1U) >> 8), (uint8_t)(y + h - 1U)};
    disp_write_cmd(0x2AU);
    disp_write_data(col, 4U);
    disp_write_cmd(0x2BU);
    disp_write_data(row, 4U);
    disp_write_cmd(0x2CU);
}

void thejas32_display_init(void) {
    thejas32_gpio_set_dir(16U, true);
    thejas32_spi_init(THEJAS32_SPI1_BASE, 2U);
    disp_write_cmd(0x11U); /* Sleep out */
    disp_write_cmd(0x29U); /* Display ON */
}

void thejas32_display_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t rgb565) {
    if (x >= ARIES_DISP_WIDTH || y >= ARIES_DISP_HEIGHT || w == 0U || h == 0U) return;
    if (x + w > ARIES_DISP_WIDTH) w = (uint16_t)(ARIES_DISP_WIDTH - x);
    if (y + h > ARIES_DISP_HEIGHT) h = (uint16_t)(ARIES_DISP_HEIGHT - y);

    for (uint16_t i = 0; i < w; i++) {
        g_scanline_buf[i] = rgb565;
    }
    disp_set_window(x, y, w, h);
    for (uint16_t row = 0; row < h; row++) {
        disp_write_data((const uint8_t *)g_scanline_buf, (uint32_t)w * 2U);
    }
}

void thejas32_display_draw_text(uint16_t x, uint16_t y, const char *text, uint16_t fg, uint16_t bg) {
    if (!text) return;
    uint16_t cx = x;
    while (*text && cx + 6U <= ARIES_DISP_WIDTH) {
        /* 5x7 glyph bounding box via scanline fill for minimal SRAM footprint */
        thejas32_display_fill_rect(cx, y, 5U, 7U, (*text == ' ') ? bg : fg);
        cx = (uint16_t)(cx + 6U);
        text++;
    }
}

void thejas32_display_flush_dirty(const thejas32_dirty_rect_t *rect) {
    if (!rect) return;
    disp_set_window(rect->x, rect->y, rect->w, rect->h);
}
