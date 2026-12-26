/* SPDX-License-Identifier: MIT */
#include "png.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK_MAX 65535U

static void put32(uint8_t *to, uint32_t value) {
    to[0] = (uint8_t)(value >> 24);
    to[1] = (uint8_t)(value >> 16);
    to[2] = (uint8_t)(value >> 8);
    to[3] = (uint8_t)value;
}

static uint32_t crc32(const uint8_t *data, size_t size) {
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
    return ~crc;
}

/* data has 4 free bytes in front for the type. */
static bool write_chunk(FILE *file, const char *type, uint8_t *data, size_t size) {
    uint8_t number[4];
    memcpy(data, type, 4);
    put32(number, (uint32_t)size);
    if (fwrite(number, 1, 4, file) != 4 || fwrite(data, 1, size + 4U, file) != size + 4U) return false;
    put32(number, crc32(data, size + 4U));
    return fwrite(number, 1, 4, file) == 4;
}

bool bh_png_write(const char *path, const uint32_t *pixels, uint32_t width, uint32_t height) {
    const size_t row = 1U + (size_t)width * 3U;
    const size_t raw_size = row * height;
    const size_t blocks = (raw_size + BLOCK_MAX - 1U) / BLOCK_MAX;
    const size_t size = 2U + blocks * 5U + raw_size + 4U;
    uint8_t *raw = malloc(raw_size);
    uint8_t *data = malloc(size + 4U);
    FILE *file = raw != NULL && data != NULL ? fopen(path, "wb") : NULL;
    bool done = false;
    if (file != NULL) {
        uint32_t a = 1, b = 0; /* Adler-32 */
        for (uint32_t y = 0; y < height; ++y) {
            uint8_t *to = raw + y * row;
            *to++ = 0; /* no filter */
            for (uint32_t x = 0; x < width; ++x) {
                const uint32_t rgb = pixels[(size_t)y * width + x];
                *to++ = (uint8_t)(rgb >> 16);
                *to++ = (uint8_t)(rgb >> 8);
                *to++ = (uint8_t)rgb;
            }
        }
        for (size_t i = 0; i < raw_size; ++i) {
            a = (a + raw[i]) % 65521U;
            b = (b + a) % 65521U;
        }
        uint8_t *to = data + 4;
        *to++ = 0x78;
        *to++ = 0x01;
        for (size_t at = 0; at < raw_size; at += BLOCK_MAX) {
            const size_t part = raw_size - at < BLOCK_MAX ? raw_size - at : BLOCK_MAX;
            *to++ = at + part == raw_size;
            *to++ = (uint8_t)part;
            *to++ = (uint8_t)(part >> 8);
            *to++ = (uint8_t)~part;
            *to++ = (uint8_t)(~part >> 8);
            memcpy(to, raw + at, part);
            to += part;
        }
        put32(to, b << 16 | a);

        uint8_t header[4 + 13] = {0}, end[4];
        put32(header + 4, width);
        put32(header + 8, height);
        header[12] = 8; /* bits per channel */
        header[13] = 2; /* RGB */
        done = fwrite("\x89PNG\r\n\x1a\n", 1, 8, file) == 8 && write_chunk(file, "IHDR", header, 13) &&
               write_chunk(file, "IDAT", data, size) && write_chunk(file, "IEND", end, 0);
        done = fclose(file) == 0 && done;
    }
    free(raw);
    free(data);
    return done;
}
