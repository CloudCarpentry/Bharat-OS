#ifndef BHARAT_INPUT_US_KEYBOARD_H
#define BHARAT_INPUT_US_KEYBOARD_H

#include <stdbool.h>
#include <stdint.h>

/* Codes of Linux input events, for keys and buttons */
enum {
    BH_KEY_ESCAPE = 1, BH_KEY_BACKSPACE = 14, BH_KEY_TAB = 15, BH_KEY_RETURN = 28,
    BH_KEY_LEFT_CTRL = 29, BH_KEY_K = 37, BH_KEY_LEFT_SHIFT = 42, BH_KEY_RIGHT_SHIFT = 54,
    BH_KEY_LEFT_ALT = 56, BH_KEY_SPACE = 57, BH_KEY_F4 = 62, BH_KEY_KEYPAD_ENTER = 96,
    BH_KEY_RIGHT_CTRL = 97, BH_KEY_RIGHT_ALT = 100, BH_KEY_HOME = 102, BH_KEY_UP = 103,
    BH_KEY_LEFT = 105, BH_KEY_RIGHT = 106, BH_KEY_END = 107, BH_KEY_DOWN = 108,
    BH_KEY_DELETE = 111, BH_KEY_LEFT_SUPER = 125, BH_KEY_RIGHT_SUPER = 126,
    BH_BUTTON_FIRST = 0x100, BH_BUTTON_LEFT = 0x110, BH_BUTTON_RIGHT = 0x111,
    BH_BUTTON_MIDDLE = 0x112, BH_BUTTON_LAST = 0x117, BH_BUTTON_TOUCH = 0x14A
};

/* The character of a key on a US keyboard, or 0 if it has none */
static inline char bh_us_keyboard_character(uint16_t code, bool shift) {
    static const char characters[2][BH_KEY_SPACE + 1] = {
        "  1234567890-=  qwertyuiop[]  asdfghjkl;'` \\zxcvbnm,./   ",
        "  !@#$%^&*()_+  QWERTYUIOP{}  ASDFGHJKL:\"~ |ZXCVBNM<>?   "};
    if (code == BH_KEY_SPACE) return ' ';
    if (code > BH_KEY_SPACE) return '\0';
    const char character = characters[shift ? 1 : 0][code];
    return character == ' ' ? '\0' : character;
}

#endif
