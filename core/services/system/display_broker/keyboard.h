#ifndef BHARAT_DISPLAY_KEYBOARD_H
#define BHARAT_DISPLAY_KEYBOARD_H

#include <stdbool.h>
#include <stdint.h>

#include "paint.h"

/* The keys of the keyboard on the screen: where they are and how they look. windows.c decides
 * when it is there and what a key does. All places are from its upper left corner. */

#define BH_KEYBOARD_NO_KEY (-1)
#define BH_KEYBOARD_HIDE 0xFFFFU /* the code of the key that takes the keyboard away */

int32_t bh_keyboard_height(void);
/* The number of the key, or BH_KEYBOARD_NO_KEY. width: of the whole keyboard. */
int32_t bh_keyboard_key_at(int32_t width, int32_t x, int32_t y);
uint16_t bh_keyboard_code(int32_t key);
bh_rect_t bh_keyboard_key_place(int32_t width, int32_t key);

typedef struct {
    int32_t width;
    bool shift;
    uint64_t pressed; /* one bit for each key */
} bh_keyboard_look_t;

void bh_keyboard_draw(uint32_t *line, const bh_rect_t *clip, const bh_keyboard_look_t *look,
                      int32_t row);

#endif
