#include <bharat/ui/fbui_widgets.h>
#include <assert.h>
#include <limits.h>
#include <stdio.h>

#define THUMB_COLOR 0xFF123456U

static uint32_t fill_width;
static uint32_t thumb_x;

void fbui_render_fill_rect(fbui_render_context_t *ctx, uint32_t x, uint32_t y,
                           uint32_t width, uint32_t height, uint32_t color) {
    (void)ctx; (void)y; (void)height;
    if (color == THUMB_COLOR) thumb_x = x;
    if (color == 0xFF00FF00U) fill_width = width;
}

int main(void) {
    const uint32_t values[] = {0, 50, 100, UINT_MAX};
    const uint32_t expected[] = {0, 50, 100, 100};
    fbui_render_context_t ctx = {0};
    for (unsigned i = 0; i < 4; ++i) {
        fbui_widget_t *w = fbui_create_progress_percent(0, 0, 104, 16, values[i]);
        assert(w);
        fill_width = 0;
        w->ops->draw(w, &ctx);
        assert(fill_width == expected[i]);
    }
    /* Preserve the existing floating-point API for userspace callers. */
    fbui_widget_t *legacy = fbui_create_progress(0, 0, 104, 16, 0.25f);
    assert(legacy);
    fill_width = 0;
    legacy->ops->draw(legacy, &ctx);
    assert(fill_width == 25);
    assert(fbui_create_progress_percent(0, 0, 104, 16, 100) == NULL);

    /* A width of 116 with a thumb of 8: the thumb moves by 108. */
    fbui_widget_t *slider = fbui_create_slider(10, 0, 116, 16, 0.5f);
    assert(slider);
    slider->fg_color = THUMB_COLOR;
    slider->ops->draw(slider, &ctx);
    assert(thumb_x == 10U + 54U);
    const struct { int touch, thumb; } moves[] = {{39, 27}, {10, 0}, {-500, 0}, {126, 108}, {9000, 108}};
    fbui_event_t event = {.type = FBUI_EVENT_TOUCH_DOWN, .x = 11, .y = 5};
    assert(slider->ops->handle_event(slider, &event));
    for (unsigned i = 0; i < sizeof(moves) / sizeof(moves[0]); ++i) {
        event.type = FBUI_EVENT_TOUCH_MOVE;
        event.x = moves[i].touch;
        assert(slider->ops->handle_event(slider, &event));
        slider->focused = false;
        slider->ops->draw(slider, &ctx);
        slider->focused = true;
        assert(thumb_x == 10U + (unsigned)moves[i].thumb);
    }
    puts("PASS: integer boot progress, clamping, legacy fraction, pool bounds, slider");
}
