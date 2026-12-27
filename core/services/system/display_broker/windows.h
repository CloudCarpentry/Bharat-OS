#ifndef BHARAT_DISPLAY_WINDOWS_H
#define BHARAT_DISPLAY_WINDOWS_H

#include <stdbool.h>
#include <stdint.h>
#include <bharat/uapi/display/bharat_display_broker_v2_types.h>
#include <bharat/uapi/input/input_service.h>

#include "paint.h"

/* The windows on the screen: their pixels, their order, their frames, and who gets which
 * key and click. broker.c checks what programs ask for, and this file trusts its caller. */

#define BH_WINDOWS_MAX BH_WINDOW_PLACES
#define BH_WINDOW_TITLE_HEIGHT 28
#define BH_WINDOW_BORDER 1
#define BH_WINDOW_MIN_SIDE 64U
/* A program that was asked to close its window has this long to do it */
#define BH_WINDOW_CLOSE_NS 2000000000ULL

/* The pixels are XRGB8888. step: pixels from one row to the next. */
void bh_windows_init(uint32_t *screen, uint32_t width, uint32_t height, uint32_t step);

typedef struct {
    uint32_t width, height;
    bool desktop;
    const char *title; /* up to 31 characters, the rest is left out */
} bh_window_shape_t;

/* Returns the slot, or -1 if there is no room. content: width * height pixels, which stay
 * valid until bh_windows_remove(). The window is not visible yet. */
int32_t bh_windows_free_slot(void);
void bh_windows_add(uint32_t slot, const bh_window_shape_t *shape, uint32_t *content);
void bh_windows_remove(uint32_t slot);

/* The pixels in this part of the content have changed. The first call shows the window. */
void bh_windows_update(uint32_t slot, const bh_rect_t *part);
bool bh_windows_is_visible(uint32_t slot);
/* The part of the screen that has changed since the last call. False if there is none. */
bool bh_windows_take_changed(bh_rect_t *out);
/* Where the content is on the screen */
bh_rect_t bh_windows_place(uint32_t slot);
const char *bh_windows_title(uint32_t slot);

/* Says if keys would write something in the window, and so if a finger needs a keyboard */
void bh_windows_set_wants_text(uint32_t slot, bool wants_text);
/* The first row of the keyboard on the screen, or the height of the screen without it */
int32_t bh_windows_keyboard_top(void);

/* BH_WINDOW_STATE_* */
uint32_t bh_windows_state(uint32_t slot);
void bh_windows_activate(uint32_t slot);
void bh_windows_minimize(uint32_t slot);
void bh_windows_close(uint32_t slot, uint64_t now_ns);
/* Which parts of the desktop are above all windows. Both must be inside the screen. */
void bh_windows_set_front(int32_t panel_height, const bh_rect_t *menu);
void bh_windows_set_theme(uint32_t theme);

/* One event of the keyboard, the mouse or the touch screen */
void bh_windows_input(const bh_input_service_event_t *event, uint64_t now_ns);
/* Takes up to max events of a window */
uint32_t bh_windows_take(uint32_t slot, bharat_display_broker_v2_WindowEvent_t *out, uint32_t max);
/* True if there is an event to take */
bool bh_windows_has_events(uint32_t slot);
/* True if the user closed the window and the program did not react in time */
bool bh_windows_close_overdue(uint32_t slot, uint64_t now_ns);

#endif
