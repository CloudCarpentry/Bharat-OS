#include "hal/hal_freshness.h"

#define CMOS_INDEX 0x70U
#define CMOS_DATA 0x71U

static uint8_t cmos_read(uint8_t number) {
    uint8_t value;
    __asm__ volatile("outb %0, %1" : : "a"(number), "Nd"((uint16_t)CMOS_INDEX));
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"((uint16_t)CMOS_DATA));
    return value;
}

/* Seconds, minutes, hours, day, month and year as the chip has them, which is enough to tell
 * one start from another. So this needs not wait while the chip counts. */
bool hal_wall_clock_bits(uint64_t *out) {
    static const uint8_t registers[] = {0x00U, 0x02U, 0x04U, 0x07U, 0x08U, 0x09U};
    uint64_t bits = 0U;
    uint8_t all = 0xFFU;
    uint8_t any = 0U;
    for (uint32_t i = 0U; i < sizeof(registers); ++i) {
        const uint8_t value = cmos_read(registers[i]);
        bits = bits << 8 | value;
        all &= value;
        any |= value;
    }
    *out = bits;
    return all != 0xFFU && any != 0U; /* without the chip every register reads the same */
}
