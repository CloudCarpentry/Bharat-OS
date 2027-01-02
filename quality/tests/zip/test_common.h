/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_ZIP_TEST_COMMON_H
#define BHARAT_ZIP_TEST_COMMON_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline unsigned char *tc_read_file(const char *path, size_t *out_size) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "cannot open %s\n", path);
        exit(1);
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        exit(1);
    }
    long n = ftell(f);
    if (n < 0) {
        fclose(f);
        exit(1);
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        exit(1);
    }
    unsigned char *buf = (unsigned char *)malloc((size_t)n + 1u);
    if (!buf) {
        fclose(f);
        exit(1);
    }
    if (n > 0 && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        fclose(f);
        free(buf);
        exit(1);
    }
    fclose(f);
    buf[n] = 0;
    *out_size = (size_t)n;
    return buf;
}

static inline void tc_join(char *out, size_t cap, const char *a, const char *b) {
    size_t alen = strlen(a);
    size_t blen = strlen(b);
    if (alen + blen + 1 > cap) {
        fprintf(stderr, "path too long\n");
        exit(1);
    }
    memcpy(out, a, alen);
    memcpy(out + alen, b, blen + 1);
}

static inline unsigned char hex_nibble(char c) {
    if (c >= '0' && c <= '9') return (unsigned char)(c - '0');
    if (c >= 'a' && c <= 'f') return (unsigned char)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (unsigned char)(c - 'A' + 10);
    return 0;
}

static inline size_t hex_decode(const char *hex, char *out, size_t out_cap) {
    size_t hlen = strlen(hex);
    size_t n = hlen / 2;
    if (n + 1 > out_cap) {
        fprintf(stderr, "hex name too long\n");
        exit(1);
    }
    for (size_t i = 0; i < n; i++) {
        out[i] = (char)((hex_nibble(hex[i * 2]) << 4) | hex_nibble(hex[i * 2 + 1]));
    }
    out[n] = 0;
    return n;
}

static inline void tc_must(int cond, const char *msg) {
    if (!cond) {
        fprintf(stderr, "ASSERT FAILED: %s\n", msg);
        exit(1);
    }
}

#endif
