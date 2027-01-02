/* SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zip.h"
#include "deflate.h"
#include "test_common.h"

#define MAX_ENTRIES 128
#define NAME_ARENA 16384

static uint32_t parse_hex32(const char *s) {
    uint32_t v = 0;
    for (int i = 0; i < 8; i++) {
        char c = s[i];
        uint32_t d;
        if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
        else return 0;
        v = (v << 4) | d;
    }
    return v;
}

static int check_case(const char *root, const char *case_name) {
    char cdir[512], apath[512], mpath[512], epath[512], cpath[512];
    tc_join(cdir, sizeof(cdir), root, "/valid/");
    tc_join(cdir, sizeof(cdir), cdir, case_name);
    tc_join(apath, sizeof(apath), cdir, "/archive.zip");
    tc_join(mpath, sizeof(mpath), cdir, "/meta.tsv");

    size_t arch_size = 0;
    unsigned char *arch = tc_read_file(apath, &arch_size);

    static bh_zip_entry_t entries[MAX_ENTRIES];
    static char name_buf[NAME_ARENA];
    bh_zip_mem_ctx_t mctx;
    bh_zip_io_t io;
    bh_zip_io_memory_init(&io, &mctx, arch, arch_size);
    bh_zip_t zip;
    bh_zip_status_t st = bh_zip_init(&zip, io, NULL, entries, MAX_ENTRIES,
                                     name_buf, sizeof(name_buf));
    tc_must(st == BH_ZIP_OK, "zip init");
    st = bh_zip_validate(&zip);
    if (st != BH_ZIP_OK) {
        fprintf(stderr, "case %s validate failed: %s\n", case_name, bh_zip_status_string(st));
        return 1;
    }
    /* Re-validate must be idempotent. */
    st = bh_zip_validate(&zip);
    tc_must(st == BH_ZIP_OK, "zip re-validate");

    size_t meta_size = 0;
    unsigned char *meta = tc_read_file(mpath, &meta_size);
    char *meta_str = (char *)meta;
    size_t meta_pos = 0;
    uint32_t expected_count = 0;

    static bh_deflate_workspace_t ws;
    int have_file = 0;

    while (meta_pos < meta_size) {
        size_t line_end = meta_pos;
        while (line_end < meta_size && meta_str[line_end] != '\n') line_end++;
        if (line_end == meta_pos) break;
        char *line = meta_str + meta_pos;
        *((char *)meta + line_end) = '\0';
        meta_pos = line_end + 1;
        expected_count++;

        char name[1024];
        if (line[0] == 'D') {
            tc_must(line[1] == ' ', "meta dir format");
            hex_decode(line + 2, name, sizeof(name));
            size_t nlen = strlen(name);
            const bh_zip_entry_t *e = bh_zip_find(&zip, name, nlen);
            tc_must(e != NULL, "directory find");
            tc_must(bh_zip_entry_type(e) == BH_ZIP_ENTRY_DIRECTORY, "directory type");
            tc_must(e->uncompressed_size == 0 && e->compressed_size == 0, "directory sizes");
            size_t got_len = 0;
            const char *got_name = bh_zip_entry_name(&zip, e, &got_len);
            tc_must(got_name != NULL && got_len == nlen && memcmp(got_name, name, nlen) == 0,
                    "entry name");
        } else {
            tc_must(line[0] == 'F' && line[1] == ' ', "meta file format");
            char *p = line + 2;
            char *sp = strchr(p, ' ');
            tc_must(sp != NULL, "meta name sep");
            *sp = '\0';
            size_t nlen = hex_decode(p, name, sizeof(name));
            char *size_str = sp + 1;
            char *sp2 = strchr(size_str, ' ');
            tc_must(sp2 != NULL, "meta size sep");
            *sp2 = '\0';
            size_t expected_size = (size_t)strtoull(size_str, NULL, 10);
            uint32_t expected_crc = parse_hex32(sp2 + 1);

            const bh_zip_entry_t *e = bh_zip_find(&zip, name, nlen);
            if (e == NULL) {
                fprintf(stderr, "case %s: missing entry %s\n", case_name, name);
                return 1;
            }
            tc_must(bh_zip_entry_type(e) == BH_ZIP_ENTRY_FILE, "file type");
            tc_must(e->uncompressed_size == expected_size, "entry uncompressed size");
            tc_must(e->crc32 == expected_crc, "entry crc metadata");

            tc_join(epath, sizeof(epath), cdir, "/expected/");
            tc_join(epath, sizeof(epath), epath, name);
            size_t exp_size = 0;
            unsigned char *exp = tc_read_file(epath, &exp_size);
            tc_must(exp_size == expected_size, "expected size");

            unsigned char *dst = (unsigned char *)malloc(expected_size ? expected_size : 1u);
            tc_must(dst != NULL, "dst alloc");
            size_t got = 0;
            st = bh_zip_read_entry(&zip, e, dst, expected_size ? expected_size : 1u, &ws, &got);
            if (st != BH_ZIP_OK) {
                fprintf(stderr, "case %s entry %s read failed: %s\n",
                        case_name, name, bh_zip_status_string(st));
                return 1;
            }
            tc_must(got == expected_size, "read size");
            tc_must(expected_size == 0 || memcmp(dst, exp, expected_size) == 0, "read bytes");

            /* Byte-for-byte lookup by name. */
            size_t got2 = 0;
            st = bh_zip_read_entry_by_name(&zip, name, nlen, dst,
                                           expected_size ? expected_size : 1u, &ws, &got2);
            tc_must(st == BH_ZIP_OK && got2 == expected_size, "read by name");

            /* Method 8 requires a workspace. */
            if (e->method == 8) {
                st = bh_zip_read_entry(&zip, e, dst, expected_size ? expected_size : 1u, NULL, &got2);
                tc_must(st == BH_ZIP_ERR_INVALID_ARGUMENT, "workspace required");
            }
            /* Small output buffer must be rejected. */
            if (!have_file && expected_size > 0) {
                st = bh_zip_read_entry(&zip, e, dst, expected_size - 1u, &ws, &got2);
                tc_must(st == BH_ZIP_ERR_BUFFER_TOO_SMALL, "small buffer");
                have_file = 1;
            }
            free(dst);
            free(exp);
        }
    }
    tc_must(expected_count == bh_zip_entry_count(&zip), "entry count");
    for (uint32_t i = 0; i < bh_zip_entry_count(&zip); i++) {
        tc_must(bh_zip_entry_at(&zip, i) != NULL, "entry_at");
        tc_must(bh_zip_entry_at(&zip, i + 1) == NULL || i + 1 < bh_zip_entry_count(&zip),
                "entry_at range");
    }

    /* Comment check when present. */
    tc_join(cpath, sizeof(cpath), cdir, "/comment.txt");
    FILE *cf = fopen(cpath, "rb");
    if (cf != NULL) {
        fseek(cf, 0, SEEK_END);
        long clen = ftell(cf);
        fseek(cf, 0, SEEK_SET);
        unsigned char *cbuf = (unsigned char *)malloc((size_t)clen + 1u);
        tc_must(cbuf != NULL, "comment buf");
        tc_must(fread(cbuf, 1, (size_t)clen, cf) == (size_t)clen, "comment read");
        fclose(cf);
        char *gotc = (char *)malloc((size_t)clen + 1u);
        size_t got_len = 0;
        st = bh_zip_read_comment(&zip, gotc, (size_t)clen, &got_len);
        tc_must(st == BH_ZIP_OK && got_len == (size_t)clen, "comment length");
        tc_must(memcmp(gotc, cbuf, (size_t)clen) == 0, "comment bytes");
        free(gotc);
        free(cbuf);
    } else {
        size_t got_len = 99;
        char cbuf[1];
        st = bh_zip_read_comment(&zip, cbuf, 0, &got_len);
        tc_must(st == BH_ZIP_OK && got_len == 0, "empty comment");
    }

    bh_zip_close(&zip);
    free(meta);
    free(arch);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <fixture-dir>\n", argv[0]);
        return 2;
    }
    char cpath[512];
    tc_join(cpath, sizeof(cpath), argv[1], "/valid_cases.txt");
    size_t list_size = 0;
    unsigned char *list = tc_read_file(cpath, &list_size);
    char *s = (char *)list;
    size_t pos = 0;
    int cases = 0;
    while (pos < list_size) {
        size_t end = pos;
        while (end < list_size && s[end] != '\n') end++;
        if (end == pos) break;
        s[end] = '\0';
        if (check_case(argv[1], s + pos) != 0) return 1;
        cases++;
        pos = end + 1;
    }
    printf("zip valid fixture cases: %d PASSED\n", cases);

    /* Argument validation. */
    {
        static bh_zip_entry_t entries[4];
        static char names[64];
        bh_zip_t zip;
        bh_zip_io_t bad_io;
        memset(&bad_io, 0, sizeof(bad_io));
        tc_must(bh_zip_init(&zip, bad_io, NULL, entries, 4, names, sizeof(names)) ==
                BH_ZIP_ERR_INVALID_ARGUMENT, "null io");
        tc_must(bh_zip_init(NULL, bad_io, NULL, entries, 4, names, sizeof(names)) ==
                BH_ZIP_ERR_INVALID_ARGUMENT, "null zip");
        tc_must(bh_zip_entry_count(NULL) == 0, "count null");
        tc_must(bh_zip_find(NULL, "x", 1) == NULL, "find null");
        bh_zip_close(NULL);
    }
    free(list);
    return 0;
}
