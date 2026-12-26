#include <bharat/ui/fbui_widgets.h>

/* The widget functions that take a fraction from 0.0 to 1.0. They are for programs: the
 * kernel is built without floating point, and uses the functions that take two numbers. */

#define FRACTION_WHOLE 65536U

static uint32_t fraction_part(float value) {
    if (!(value > 0.0f)) return 0U; /* also not a number */
    return value < 1.0f ? (uint32_t)(value * (float)FRACTION_WHOLE) : FRACTION_WHOLE;
}

fbui_widget_t* fbui_create_progress(int x, int y, int w, int h, float value) {
    return fbui_create_progress_share(x, y, w, h, fraction_part(value), FRACTION_WHOLE);
}

fbui_widget_t* fbui_create_slider(int x, int y, int w, int h, float value) {
    return fbui_create_slider_share(x, y, w, h, fraction_part(value), FRACTION_WHOLE);
}
