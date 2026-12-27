/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LVGL_H
#define BHARAT_LVGL_H

#include <stdbool.h>
#include <stdint.h>
#include <bharat/uapi/input/input_service.h>
#include "bharat_display_client.h"
#include "lvgl.h"

uint32_t bharat_lvgl_now_ms(void);
void bharat_lvgl_wait_ms(uint32_t delay_ms);
void bharat_lvgl_tick_init(void);

/* One line for the system log, which holds up to 127 characters */
void bharat_lvgl_log(const char *format, ...) __attribute__((format(printf, 1, 2)));

/* Starts LVGL and opens the window of this program, which becomes the display of LVGL, with
 * a pointer and a keyboard. title and size: as for bh_client_window_open(). NULL if it did
 * not work, and then there is a line in the log. */
const bh_client_window_t *bharat_lvgl_window_open(const char *title, uint32_t width,
                                                  uint32_t height);
/* The objects that Tab and the other keys can reach */
void bharat_lvgl_window_set_group(lv_group_t *group);
/* False once the user has closed the window. The program should then end soon. */
bool bharat_lvgl_window_is_open(void);
/* The main loop of a program with nothing else to do. Returns when the window is closed. */
void bharat_lvgl_window_run(void);

/* What the display broker tells about the window. They run between two frames, and each may be
 * NULL. */
typedef struct {
    /* The user chose another theme, which is active now: build the screen again */
    void (*theme)(void);
    /* These two are for the desktop: a window opened, closed or got the focus, and the user asked
     * for the menu with the keyboard */
    void (*windows)(void);
    void (*menu)(void);
} bharat_lvgl_window_events_t;
/* Copies them */
void bharat_lvgl_window_set_events(const bharat_lvgl_window_events_t *events);

/* Keeps bh_system_info_view() of <bharat/system_info/client.h> up to date, about once a second.
 * changed runs after each time. The program never waits for it. */
void bharat_lvgl_system_info_start(void (*changed)(void));

/* What LVGL has no events for. Such an event goes to the object at the place, and then to its
 * parents, until one sets used. What nobody uses scrolls, except for the buttons. */
typedef struct {
    uint32_t wheel;   /* notches, sideways */
    uint32_t button;  /* button: right, middle or a side button was pressed */
    uint32_t gesture; /* two fingers: whoever uses BEGIN gets the rest. phase, moved, scale, turn */
} bharat_lvgl_event_ids_t;
extern bharat_lvgl_event_ids_t bharat_lvgl_events; /* set when the window is open */

typedef enum {
    BHARAT_LVGL_GESTURE_BEGIN,
    BHARAT_LVGL_GESTURE_MOVE,
    BHARAT_LVGL_GESTURE_END
} bharat_lvgl_gesture_phase_t;

/* The parameter of these events */
typedef struct {
    bool used;       /* for the object to set */
    lv_point_t at;   /* on the screen; of a gesture, the middle between the fingers */
    int32_t notches; /* up, or to the right, is positive */
    bool sideways;
    uint16_t button; /* BH_BUTTON_* of us_keyboard.h */
    bharat_lvgl_gesture_phase_t phase;
    lv_point_t moved; /* these three since the gesture began */
    int32_t scale;    /* LV_SCALE_NONE: the fingers are as far from each other as then */
    int32_t turn;     /* clockwise, in tenths of a degree */
} bharat_lvgl_input_t;

/* The parts that bharat_lvgl_window_open() puts together */
lv_display_t *bharat_lvgl_display_create(const bh_client_window_t *window);
lv_indev_t *bharat_lvgl_pointer_create(void);
lv_indev_t *bharat_lvgl_keyboard_create(void);
/* What the input devices need: the first takes the oldest events of the window, without
 * waiting, and returns how many. The second is told when one was used. */
int bh_input_client_drain(bh_input_service_event_t *out_events, int max_events);
void bh_lvgl_input_observed(void);
/* True if a key would write something now */
bool bh_lvgl_wants_text(void);
bool bh_lvgl_input_is_busy(void);
/* Sleeps like bharat_lvgl_wait_ms(), but until there is an event at most. False: no window. */
bool bh_lvgl_window_wait(uint32_t delay_ms);

#endif /* BHARAT_LVGL_H */
