/* SPDX-License-Identifier: MIT */
/*
 * Bounded JSON parser and draft v1 application manifest decoder.
 *
 * This is a strict, single-pass parser for the bounded draft manifest schema.
 * It never allocates, never accepts duplicate object keys, rejects invalid
 * UTF-8, rejects control characters and unknown fields, enforces a maximum
 * nesting depth and copies every value into fixed-size manifest storage.
 */
#include "pkg.h"
#include "bh_utf8.h"

#include <string.h>

/* ---------- public name tables ---------- */

static const char *const k_arch_names[BH_PKG_ARCH_COUNT] = {
    "unknown", "x86_64", "arm64", "riscv64", "arm32", "riscv32"
};

static const char *const k_personality_names[BH_PKG_PERSONALITY_COUNT] = {
    "native", "linux", "android"
};

static const char *const k_memory_profile_names[4] = {
    "any", "mpu_only", "mmu_lite", "mmu_full"
};

static const char *const k_permission_names[BH_PKG_PERM_COUNT] = {
    "network", "storage", "display", "sensors", "mmu", "can", "actuator",
    "power", "accelerator", "crypto", "ipc", "hmem", "process_manage",
    "fault_domain_manage"
};

static const char *const k_capability_names[BH_PKG_CAP_COUNT] = {
    "console.write", "ipc.call", "time.monotonic", "vm.map",
    "crypto.sha256", "storage.read", "display.present", "hmem.alloc"
};

const char *bh_pkg_arch_name(bh_pkg_arch_t arch) {
    unsigned idx = (unsigned)arch;
    return idx < BH_PKG_ARCH_COUNT ? k_arch_names[idx] : "unknown";
}

const char *bh_pkg_personality_name(bh_pkg_personality_t personality) {
    unsigned idx = (unsigned)personality;
    return idx < BH_PKG_PERSONALITY_COUNT ? k_personality_names[idx] : "unknown";
}

const char *bh_pkg_memory_profile_name(bh_pkg_memory_profile_t profile) {
    unsigned idx = (unsigned)profile;
    return idx < 4u ? k_memory_profile_names[idx] : "unknown";
}

const char *bh_pkg_permission_name(unsigned index) {
    return index < BH_PKG_PERM_COUNT ? k_permission_names[index] : NULL;
}

const char *bh_pkg_capability_name(unsigned index) {
    return index < BH_PKG_CAP_COUNT ? k_capability_names[index] : NULL;
}

static int name_lookup(const char *name, size_t len, const char *const *table,
                       unsigned count) {
    if (name == NULL) return -1;
    for (unsigned i = 0; i < count; i++) {
        size_t tlen = strlen(table[i]);
        if (tlen == len && memcmp(table[i], name, len) == 0) {
            return (int)i;
        }
    }
    return -1;
}

int bh_pkg_permission_from_name(const char *name, size_t len) {
    return name_lookup(name, len, k_permission_names, BH_PKG_PERM_COUNT);
}

int bh_pkg_capability_from_name(const char *name, size_t len) {
    return name_lookup(name, len, k_capability_names, BH_PKG_CAP_COUNT);
}

int bh_pkg_arch_from_name(const char *name, size_t len) {
    int idx = name_lookup(name, len, k_arch_names, BH_PKG_ARCH_COUNT);
    return idx > 0 ? idx : -1;
}

int bh_pkg_personality_from_name(const char *name, size_t len) {
    return name_lookup(name, len, k_personality_names, BH_PKG_PERSONALITY_COUNT);
}

int bh_pkg_memory_profile_from_name(const char *name, size_t len) {
    return name_lookup(name, len, k_memory_profile_names, 4u);
}

/* ---------- bounded JSON reader ---------- */

typedef struct {
    const uint8_t *p;
    const uint8_t *end;
    uint32_t depth;
    uint32_t max_depth;
} jp_t;

static int jp_peek_raw(jp_t *j) {
    return j->p < j->end ? (int)*j->p : -1;
}

static void jp_skip_ws(jp_t *j) {
    while (j->p < j->end) {
        uint8_t c = *j->p;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            j->p++;
        } else {
            break;
        }
    }
}

static int jp_peek(jp_t *j) {
    jp_skip_ws(j);
    return jp_peek_raw(j);
}

static bh_pkg_status_t jp_expect(jp_t *j, uint8_t c) {
    if (jp_peek(j) != (int)c) {
        return BH_PKG_ERR_MANIFEST_SYNTAX;
    }
    j->p++;
    return BH_PKG_OK;
}

static int hex_val(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bh_pkg_status_t jp_u16_escape(jp_t *j, uint32_t *out) {
    if (j->end - j->p < 4) return BH_PKG_ERR_MANIFEST_SYNTAX;
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int h = hex_val(j->p[i]);
        if (h < 0) return BH_PKG_ERR_MANIFEST_ENCODING;
        v = (v << 4) | (uint32_t)h;
    }
    j->p += 4;
    *out = v;
    return BH_PKG_OK;
}

static bh_pkg_status_t jp_append_utf8(char *out, size_t out_cap, size_t *len,
                                      uint32_t cp) {
    uint8_t bytes[4];
    size_t n;
    if (cp < 0x20u || cp == 0x7Fu) {
        return BH_PKG_ERR_MANIFEST_ENCODING;
    }
    if (cp < 0x80u) {
        bytes[0] = (uint8_t)cp;
        n = 1;
    } else if (cp < 0x800u) {
        bytes[0] = (uint8_t)(0xC0u | (cp >> 6));
        bytes[1] = (uint8_t)(0x80u | (cp & 0x3Fu));
        n = 2;
    } else if (cp < 0x10000u) {
        bytes[0] = (uint8_t)(0xE0u | (cp >> 12));
        bytes[1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
        bytes[2] = (uint8_t)(0x80u | (cp & 0x3Fu));
        n = 3;
    } else {
        bytes[0] = (uint8_t)(0xF0u | (cp >> 18));
        bytes[1] = (uint8_t)(0x80u | ((cp >> 12) & 0x3Fu));
        bytes[2] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
        bytes[3] = (uint8_t)(0x80u | (cp & 0x3Fu));
        n = 4;
    }
    if (*len + n + 1 > out_cap) {
        return BH_PKG_ERR_MANIFEST_FIELD;
    }
    for (size_t i = 0; i < n; i++) {
        out[*len + i] = (char)bytes[i];
    }
    *len += n;
    return BH_PKG_OK;
}

/* Parse a JSON string into out (NUL-terminated). Rejects invalid UTF-8,
   control characters and unsupported escapes. */
static bh_pkg_status_t jp_string(jp_t *j, char *out, size_t out_cap) {
    if (out == NULL || out_cap == 0) return BH_PKG_ERR_INVALID_ARGUMENT;
    if (jp_peek(j) != '"') return BH_PKG_ERR_MANIFEST_SYNTAX;
    j->p++;
    size_t len = 0;
    for (;;) {
        if (j->p >= j->end) return BH_PKG_ERR_MANIFEST_SYNTAX;
        uint8_t c = *j->p++;
        if (c == '"') break;
        if (c < 0x20u || c == 0x7Fu) return BH_PKG_ERR_MANIFEST_ENCODING;
        if (c == '\\') {
            if (j->p >= j->end) return BH_PKG_ERR_MANIFEST_SYNTAX;
            uint8_t e = *j->p++;
            if (e == '"' || e == '\\' || e == '/') {
                if (len + 1 >= out_cap) return BH_PKG_ERR_MANIFEST_FIELD;
                out[len++] = (char)e;
            } else if (e == 'u') {
                uint32_t cp = 0;
                bh_pkg_status_t st = jp_u16_escape(j, &cp);
                if (st != BH_PKG_OK) return st;
                if (cp >= 0xD800u && cp <= 0xDBFFu) {
                    if (j->end - j->p < 2 || j->p[0] != '\\' || j->p[1] != 'u') {
                        return BH_PKG_ERR_MANIFEST_ENCODING;
                    }
                    j->p += 2;
                    uint32_t lo = 0;
                    st = jp_u16_escape(j, &lo);
                    if (st != BH_PKG_OK) return st;
                    if (lo < 0xDC00u || lo > 0xDFFFu) {
                        return BH_PKG_ERR_MANIFEST_ENCODING;
                    }
                    cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                    return BH_PKG_ERR_MANIFEST_ENCODING;
                }
                st = jp_append_utf8(out, out_cap, &len, cp);
                if (st != BH_PKG_OK) return st;
            } else {
                /* \b \f \n \r \t decode to control characters; manifest
                   text does not use embedded control characters. */
                return BH_PKG_ERR_MANIFEST_ENCODING;
            }
        } else {
            if (len + 1 >= out_cap) return BH_PKG_ERR_MANIFEST_FIELD;
            out[len++] = (char)c;
        }
    }
    out[len] = '\0';
    if (bh_utf8_validate(out, len) != BH_UTF8_OK) {
        return BH_PKG_ERR_MANIFEST_ENCODING;
    }
    return BH_PKG_OK;
}

/* Parse a non-negative JSON integer. Fractions, signs and exponents are
   rejected. */
static bh_pkg_status_t jp_uint(jp_t *j, uint64_t *out) {
    if (jp_peek(j) < 0) return BH_PKG_ERR_MANIFEST_SYNTAX;
    int c = jp_peek_raw(j);
    if (c < '0' || c > '9') return BH_PKG_ERR_MANIFEST_SYNTAX;
    uint64_t v = 0;
    if (j->p[0] == '0' && j->p + 1 < j->end &&
        j->p[1] >= '0' && j->p[1] <= '9') {
        return BH_PKG_ERR_MANIFEST_SYNTAX;
    }
    while (j->p < j->end && *j->p >= '0' && *j->p <= '9') {
        uint64_t d = (uint64_t)(*j->p - '0');
        if (v > (UINT64_MAX - d) / 10u) {
            return BH_PKG_ERR_MANIFEST_FIELD;
        }
        v = v * 10u + d;
        j->p++;
    }
    if (j->p < j->end) {
        int next = *j->p;
        if (next == '.' || next == 'e' || next == 'E' || next == '+' || next == '-') {
            return BH_PKG_ERR_MANIFEST_FIELD;
        }
    }
    *out = v;
    return BH_PKG_OK;
}

/* ---------- object / array iteration ---------- */

static bh_pkg_status_t jp_enter(jp_t *j) {
    if (j->depth >= j->max_depth) {
        return BH_PKG_ERR_MANIFEST_NESTING;
    }
    j->depth++;
    return BH_PKG_OK;
}

static bh_pkg_status_t jp_obj_begin(jp_t *j) {
    bh_pkg_status_t st = jp_expect(j, '{');
    if (st != BH_PKG_OK) return st;
    return jp_enter(j);
}

static bh_pkg_status_t jp_arr_begin(jp_t *j) {
    bh_pkg_status_t st = jp_expect(j, '[');
    if (st != BH_PKG_OK) return st;
    return jp_enter(j);
}

/* Returns 1 when a member follows (key and colon not yet consumed), 0 when
   the object closed. */
static bh_pkg_status_t jp_obj_next(jp_t *j, int *first, int *has_member) {
    jp_skip_ws(j);
    if (*first) {
        if (jp_peek_raw(j) == '}') {
            j->p++;
            *has_member = 0;
            return BH_PKG_OK;
        }
        *first = 0;
        *has_member = 1;
        return BH_PKG_OK;
    }
    int c = jp_peek_raw(j);
    if (c == '}') {
        j->p++;
        *has_member = 0;
        return BH_PKG_OK;
    }
    if (c != ',') return BH_PKG_ERR_MANIFEST_SYNTAX;
    j->p++;
    jp_skip_ws(j);
    if (jp_peek_raw(j) == '}') return BH_PKG_ERR_MANIFEST_SYNTAX;
    *has_member = 1;
    return BH_PKG_OK;
}

static bh_pkg_status_t jp_arr_next(jp_t *j, int *first, int *has_item) {
    jp_skip_ws(j);
    if (*first) {
        if (jp_peek_raw(j) == ']') {
            j->p++;
            *has_item = 0;
            return BH_PKG_OK;
        }
        *first = 0;
        *has_item = 1;
        return BH_PKG_OK;
    }
    int c = jp_peek_raw(j);
    if (c == ']') {
        j->p++;
        *has_item = 0;
        return BH_PKG_OK;
    }
    if (c != ',') return BH_PKG_ERR_MANIFEST_SYNTAX;
    j->p++;
    jp_skip_ws(j);
    if (jp_peek_raw(j) == ']') return BH_PKG_ERR_MANIFEST_SYNTAX;
    *has_item = 1;
    return BH_PKG_OK;
}

static bh_pkg_status_t jp_member_key(jp_t *j, char *key, size_t key_cap,
                                     const char *const *names, unsigned count) {
    bh_pkg_status_t st = jp_string(j, key, key_cap);
    if (st != BH_PKG_OK) return st;
    if (name_lookup(key, strlen(key), names, count) < 0) {
        return BH_PKG_ERR_MANIFEST_FIELD;
    }
    return jp_expect(j, ':');
}

/* Returns the field index, or -1 on duplicate/unknown. */
static int take_field(const char *key, const char *const *names, unsigned count,
                      uint32_t *seen) {
    int idx = name_lookup(key, strlen(key), names, count);
    if (idx < 0) return -1;
    if (*seen & (1u << (unsigned)idx)) return -1;
    *seen |= 1u << (unsigned)idx;
    return idx;
}

/* ---------- field validators ---------- */

static bool is_blank(const char *s) {
    for (; *s; s++) {
        if (*s != ' ' && *s != '\t') return false;
    }
    return true;
}

static bool valid_id(const char *s) {
    size_t len = strlen(s);
    if (len < 3 || len >= BH_PKG_ID_MAX) return false;
    if (s[0] == '.' || s[len - 1] == '.') return false;
    bool has_dot = false;
    size_t label = 0;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c == '.') {
            if (label == 0) return false;
            has_dot = true;
            label = 0;
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                   c == '_' || c == '-') {
            label++;
        } else {
            return false;
        }
    }
    return label > 0 && has_dot;
}

static bool valid_version(const char *s) {
    size_t len = strlen(s);
    if (len == 0 || len >= BH_PKG_VERSION_MAX) return false;
    unsigned components = 1;
    size_t digits = 0;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c == '.') {
            if (digits == 0 || digits > 9) return false;
            components++;
            if (components > 3) return false;
            digits = 0;
        } else if (c >= '0' && c <= '9') {
            if (digits == 1 && s[i - 1] == '0') return false; /* leading zero */
            digits++;
        } else {
            return false;
        }
    }
    return digits > 0 && digits <= 9;
}

static bool valid_rel_path(const char *s, uint32_t max_len, uint32_t max_depth) {
    size_t len = strlen(s);
    if (len == 0 || len > max_len) return false;
    size_t start = 0;
    uint32_t depth = 0;
    for (size_t i = 0; i <= len; i++) {
        if (i == len || s[i] == '/') {
            size_t seg = i - start;
            if (seg == 0) return false;
            if (seg == 1 && s[start] == '.') return false;
            if (seg == 2 && s[start] == '.' && s[start + 1] == '.') return false;
            depth++;
            if (depth > max_depth) return false;
            start = i + 1;
        } else {
            uint8_t c = (uint8_t)s[i];
            if (c < 0x20u || c == 0x7Fu || c == '\\' || c == ':') return false;
        }
    }
    return true;
}

static bool valid_hex64(const char *s) {
    if (strlen(s) != BH_PKG_SHA256_HEX) return false;
    for (size_t i = 0; i < BH_PKG_SHA256_HEX; i++) {
        if (hex_val((unsigned char)s[i]) < 0) return false;
    }
    return true;
}

static void decode_hex32(const char *s, uint8_t out[BH_PKG_SHA256_BYTES]) {
    for (size_t i = 0; i < BH_PKG_SHA256_BYTES; i++) {
        int hi = hex_val((unsigned char)s[i * 2]);
        int lo = hex_val((unsigned char)s[i * 2 + 1]);
        out[i] = (uint8_t)((hi << 4) | lo);
    }
}

static bh_pkg_status_t parse_string_field(jp_t *j, char *out, size_t cap) {
    bh_pkg_status_t st = jp_string(j, out, cap);
    if (st != BH_PKG_OK) return st;
    for (size_t i = 0; out[i]; i++) {
        if ((uint8_t)out[i] == 0x7Fu) return BH_PKG_ERR_MANIFEST_ENCODING;
    }
    return BH_PKG_OK;
}

static bh_pkg_status_t parse_digest_field(jp_t *j, uint8_t out[BH_PKG_SHA256_BYTES]) {
    char hex[96];
    bh_pkg_status_t st = jp_string(j, hex, sizeof(hex));
    if (st != BH_PKG_OK) return st;
    if (!valid_hex64(hex)) return BH_PKG_ERR_DIGEST_FORMAT;
    decode_hex32(hex, out);
    return BH_PKG_OK;
}

/* ---------- schema objects ---------- */

static const char *const k_target_keys[] = { "arch", "personality" };
static const char *const k_asset_keys[] = { "path", "sha256", "size_bytes" };
static const char *const k_dep_keys[] = { "id", "version" };
static const char *const k_req_keys[] = { "memory_profile", "memory_bytes", "capabilities" };
static const char *const k_top_keys[] = {
    "schema_version", "id", "name", "version", "publisher", "entry_point",
    "entry_sha256", "target", "min_os_version", "min_abi_version", "assets",
    "dependencies", "permissions", "requirements"
};

static bh_pkg_status_t parse_target(jp_t *j, bh_pkg_manifest_t *m) {
    bh_pkg_status_t st = jp_obj_begin(j);
    if (st != BH_PKG_OK) return st;
    uint32_t seen = 0;
    int first = 1;
    int has = 0;
    for (;;) {
        st = jp_obj_next(j, &first, &has);
        if (st != BH_PKG_OK) return st;
        if (!has) break;
        char key[32];
        st = jp_member_key(j, key, sizeof(key), k_target_keys, 2u);
        if (st != BH_PKG_OK) return st;
        int idx = take_field(key, k_target_keys, 2u, &seen);
        if (idx < 0) return BH_PKG_ERR_MANIFEST_DUPLICATE_KEY;
        char value[32];
        st = parse_string_field(j, value, sizeof(value));
        if (st != BH_PKG_OK) return st;
        if (idx == 0) {
            int a = bh_pkg_arch_from_name(value, strlen(value));
            if (a <= 0) return BH_PKG_ERR_MANIFEST_FIELD;
            m->arch = (bh_pkg_arch_t)a;
        } else {
            int p = bh_pkg_personality_from_name(value, strlen(value));
            if (p < 0) return BH_PKG_ERR_MANIFEST_FIELD;
            m->personality = (bh_pkg_personality_t)p;
        }
    }
    j->depth--;
    if ((seen & 0x3u) != 0x3u) return BH_PKG_ERR_MANIFEST_FIELD;
    return BH_PKG_OK;
}

static bh_pkg_status_t parse_assets(jp_t *j, bh_pkg_manifest_t *m,
                                    const bh_pkg_limits_t *lim) {
    bh_pkg_status_t st = jp_arr_begin(j);
    if (st != BH_PKG_OK) return st;
    int first = 1;
    int has = 0;
    for (;;) {
        st = jp_arr_next(j, &first, &has);
        if (st != BH_PKG_OK) return st;
        if (!has) break;
        if (m->asset_count >= BH_PKG_MAX_ASSETS) return BH_PKG_ERR_LIMIT;
        bh_pkg_asset_t *a = &m->assets[m->asset_count];
        memset(a, 0, sizeof(*a));
        st = jp_obj_begin(j);
        if (st != BH_PKG_OK) return st;
        uint32_t seen = 0;
        int ofirst = 1;
        int ohas = 0;
        for (;;) {
            st = jp_obj_next(j, &ofirst, &ohas);
            if (st != BH_PKG_OK) return st;
            if (!ohas) break;
            char key[32];
            st = jp_member_key(j, key, sizeof(key), k_asset_keys, 3u);
            if (st != BH_PKG_OK) return st;
            int idx = take_field(key, k_asset_keys, 3u, &seen);
            if (idx < 0) return BH_PKG_ERR_MANIFEST_DUPLICATE_KEY;
            if (idx == 0) {
                st = parse_string_field(j, a->path, sizeof(a->path));
                if (st != BH_PKG_OK) return st;
                if (!valid_rel_path(a->path, lim->max_path_length, lim->max_path_depth)) {
                    return BH_PKG_ERR_MANIFEST_FIELD;
                }
            } else if (idx == 1) {
                st = parse_digest_field(j, a->sha256);
                if (st != BH_PKG_OK) return st;
            } else {
                uint64_t v = 0;
                st = jp_uint(j, &v);
                if (st != BH_PKG_OK) return st;
                a->size_bytes = v;
                a->has_size = 1;
            }
        }
        j->depth--;
        if ((seen & 0x3u) != 0x3u) return BH_PKG_ERR_MANIFEST_FIELD;
        for (uint32_t i = 0; i < m->asset_count; i++) {
            if (strcmp(m->assets[i].path, a->path) == 0) {
                return BH_PKG_ERR_PATH_CONFLICT;
            }
        }
        m->asset_count++;
    }
    j->depth--;
    return BH_PKG_OK;
}

static bh_pkg_status_t parse_dependencies(jp_t *j, bh_pkg_manifest_t *m) {
    bh_pkg_status_t st = jp_arr_begin(j);
    if (st != BH_PKG_OK) return st;
    int first = 1;
    int has = 0;
    for (;;) {
        st = jp_arr_next(j, &first, &has);
        if (st != BH_PKG_OK) return st;
        if (!has) break;
        if (m->dependency_count >= BH_PKG_MAX_DEPENDENCIES) return BH_PKG_ERR_LIMIT;
        bh_pkg_dependency_t *d = &m->dependencies[m->dependency_count];
        memset(d, 0, sizeof(*d));
        st = jp_obj_begin(j);
        if (st != BH_PKG_OK) return st;
        uint32_t seen = 0;
        int ofirst = 1;
        int ohas = 0;
        for (;;) {
            st = jp_obj_next(j, &ofirst, &ohas);
            if (st != BH_PKG_OK) return st;
            if (!ohas) break;
            char key[32];
            st = jp_member_key(j, key, sizeof(key), k_dep_keys, 2u);
            if (st != BH_PKG_OK) return st;
            int idx = take_field(key, k_dep_keys, 2u, &seen);
            if (idx < 0) return BH_PKG_ERR_MANIFEST_DUPLICATE_KEY;
            if (idx == 0) {
                st = parse_string_field(j, d->id, sizeof(d->id));
                if (st != BH_PKG_OK) return st;
                if (!valid_id(d->id)) return BH_PKG_ERR_MANIFEST_FIELD;
            } else {
                st = parse_string_field(j, d->version, sizeof(d->version));
                if (st != BH_PKG_OK) return st;
                if (!valid_version(d->version)) return BH_PKG_ERR_MANIFEST_FIELD;
                d->has_version = 1;
            }
        }
        j->depth--;
        if ((seen & 0x1u) == 0) return BH_PKG_ERR_MANIFEST_FIELD;
        for (uint32_t i = 0; i < m->dependency_count; i++) {
            if (strcmp(m->dependencies[i].id, d->id) == 0) {
                return BH_PKG_ERR_DUPLICATE_IDENTITY;
            }
        }
        m->dependency_count++;
    }
    j->depth--;
    return BH_PKG_OK;
}

static bh_pkg_status_t parse_permissions(jp_t *j, bh_pkg_manifest_t *m) {
    bh_pkg_status_t st = jp_arr_begin(j);
    if (st != BH_PKG_OK) return st;
    int first = 1;
    int has = 0;
    uint32_t count = 0;
    for (;;) {
        st = jp_arr_next(j, &first, &has);
        if (st != BH_PKG_OK) return st;
        if (!has) break;
        if (count >= BH_PKG_PERM_COUNT) return BH_PKG_ERR_LIMIT;
        char value[64];
        st = parse_string_field(j, value, sizeof(value));
        if (st != BH_PKG_OK) return st;
        int p = bh_pkg_permission_from_name(value, strlen(value));
        if (p < 0) return BH_PKG_ERR_PERMISSION;
        if (m->permission_mask & BH_PKG_PERM_BIT(p)) return BH_PKG_ERR_MANIFEST_FIELD;
        m->permission_mask |= BH_PKG_PERM_BIT(p);
        count++;
    }
    j->depth--;
    return BH_PKG_OK;
}

static bh_pkg_status_t parse_capabilities(jp_t *j, bh_pkg_manifest_t *m) {
    bh_pkg_status_t st = jp_arr_begin(j);
    if (st != BH_PKG_OK) return st;
    int first = 1;
    int has = 0;
    uint32_t count = 0;
    for (;;) {
        st = jp_arr_next(j, &first, &has);
        if (st != BH_PKG_OK) return st;
        if (!has) break;
        if (count >= BH_PKG_CAP_COUNT) return BH_PKG_ERR_LIMIT;
        char value[64];
        st = parse_string_field(j, value, sizeof(value));
        if (st != BH_PKG_OK) return st;
        int c = bh_pkg_capability_from_name(value, strlen(value));
        if (c < 0) return BH_PKG_ERR_MANIFEST_FIELD;
        if (m->capability_mask & BH_PKG_CAP_BIT(c)) return BH_PKG_ERR_MANIFEST_FIELD;
        m->capability_mask |= BH_PKG_CAP_BIT(c);
        count++;
    }
    j->depth--;
    return BH_PKG_OK;
}

static bh_pkg_status_t parse_requirements(jp_t *j, bh_pkg_manifest_t *m) {
    bh_pkg_status_t st = jp_obj_begin(j);
    if (st != BH_PKG_OK) return st;
    uint32_t seen = 0;
    int first = 1;
    int has = 0;
    for (;;) {
        st = jp_obj_next(j, &first, &has);
        if (st != BH_PKG_OK) return st;
        if (!has) break;
        char key[32];
        st = jp_member_key(j, key, sizeof(key), k_req_keys, 3u);
        if (st != BH_PKG_OK) return st;
        int idx = take_field(key, k_req_keys, 3u, &seen);
        if (idx < 0) return BH_PKG_ERR_MANIFEST_DUPLICATE_KEY;
        if (idx == 0) {
            char value[32];
            st = parse_string_field(j, value, sizeof(value));
            if (st != BH_PKG_OK) return st;
            int p = bh_pkg_memory_profile_from_name(value, strlen(value));
            if (p < 0) return BH_PKG_ERR_MANIFEST_FIELD;
            m->memory_profile = (bh_pkg_memory_profile_t)p;
        } else if (idx == 1) {
            uint64_t v = 0;
            st = jp_uint(j, &v);
            if (st != BH_PKG_OK) return st;
            m->memory_bytes = v;
        } else {
            st = parse_capabilities(j, m);
            if (st != BH_PKG_OK) return st;
        }
    }
    j->depth--;
    return BH_PKG_OK;
}

static bool path_is_prefix(const char *prefix, const char *path) {
    size_t plen = strlen(prefix);
    return strlen(path) > plen && strncmp(prefix, path, plen) == 0 && path[plen] == '/';
}

/* ---------- public entry point ---------- */

bh_pkg_status_t bh_pkg_manifest_parse(const uint8_t *data, size_t data_len,
                                      uint32_t max_nesting,
                                      bh_pkg_manifest_t *out) {
    if (data == NULL || out == NULL || max_nesting == 0) {
        return BH_PKG_ERR_INVALID_ARGUMENT;
    }
    if (data_len == 0) {
        return BH_PKG_ERR_MANIFEST_SYNTAX;
    }
    memset(out, 0, sizeof(*out));

    bh_pkg_limits_t lim;
    bh_pkg_limits_default(&lim);

    jp_t j;
    j.p = data;
    j.end = data + data_len;
    j.depth = 0;
    j.max_depth = max_nesting;

    bh_pkg_status_t st = jp_obj_begin(&j);
    if (st != BH_PKG_OK) return st;

    uint32_t seen = 0;
    int first = 1;
    int has = 0;
    uint64_t schema_version = 0;
    bool have_schema = false;

    for (;;) {
        st = jp_obj_next(&j, &first, &has);
        if (st != BH_PKG_OK) return st;
        if (!has) break;
        char key[32];
        st = jp_member_key(&j, key, sizeof(key), k_top_keys, 14u);
        if (st != BH_PKG_OK) return st;
        int idx = take_field(key, k_top_keys, 14u, &seen);
        if (idx < 0) return BH_PKG_ERR_MANIFEST_DUPLICATE_KEY;

        switch (idx) {
        case 0:
            st = jp_uint(&j, &schema_version);
            if (st != BH_PKG_OK) return st;
            have_schema = true;
            if (schema_version != BH_PKG_SCHEMA_VERSION) {
                return BH_PKG_ERR_MANIFEST_SCHEMA;
            }
            break;
        case 1:
            st = parse_string_field(&j, out->id, sizeof(out->id));
            if (st != BH_PKG_OK) return st;
            if (!valid_id(out->id)) return BH_PKG_ERR_MANIFEST_FIELD;
            break;
        case 2:
            st = parse_string_field(&j, out->name, sizeof(out->name));
            if (st != BH_PKG_OK) return st;
            if (strlen(out->name) == 0 || is_blank(out->name)) {
                return BH_PKG_ERR_MANIFEST_FIELD;
            }
            break;
        case 3:
            st = parse_string_field(&j, out->version, sizeof(out->version));
            if (st != BH_PKG_OK) return st;
            if (!valid_version(out->version)) return BH_PKG_ERR_MANIFEST_FIELD;
            break;
        case 4:
            st = parse_string_field(&j, out->publisher, sizeof(out->publisher));
            if (st != BH_PKG_OK) return st;
            if (strlen(out->publisher) == 0 || is_blank(out->publisher)) {
                return BH_PKG_ERR_MANIFEST_FIELD;
            }
            break;
        case 5:
            st = parse_string_field(&j, out->entry_point, sizeof(out->entry_point));
            if (st != BH_PKG_OK) return st;
            if (!valid_rel_path(out->entry_point, lim.max_path_length,
                                lim.max_path_depth)) {
                return BH_PKG_ERR_MANIFEST_FIELD;
            }
            break;
        case 6:
            st = parse_digest_field(&j, out->entry_sha256);
            if (st != BH_PKG_OK) return st;
            break;
        case 7:
            st = parse_target(&j, out);
            if (st != BH_PKG_OK) return st;
            break;
        case 8:
            st = parse_string_field(&j, out->min_os_version, sizeof(out->min_os_version));
            if (st != BH_PKG_OK) return st;
            if (!valid_version(out->min_os_version)) return BH_PKG_ERR_MANIFEST_FIELD;
            break;
        case 9: {
            uint64_t v = 0;
            st = jp_uint(&j, &v);
            if (st != BH_PKG_OK) return st;
            if (v > UINT32_MAX) return BH_PKG_ERR_MANIFEST_FIELD;
            out->min_abi_version = (uint32_t)v;
            out->has_min_abi_version = true;
            break;
        }
        case 10:
            st = parse_assets(&j, out, &lim);
            if (st != BH_PKG_OK) return st;
            break;
        case 11:
            st = parse_dependencies(&j, out);
            if (st != BH_PKG_OK) return st;
            break;
        case 12:
            st = parse_permissions(&j, out);
            if (st != BH_PKG_OK) return st;
            break;
        case 13:
            st = parse_requirements(&j, out);
            if (st != BH_PKG_OK) return st;
            break;
        default:
            return BH_PKG_ERR_MANIFEST_FIELD;
        }
    }
    j.depth--;

    jp_skip_ws(&j);
    if (j.p != j.end) return BH_PKG_ERR_MANIFEST_SYNTAX;

    /* Required top-level fields: schema_version, id, name, version, publisher,
       entry_point, entry_sha256, target, min_os_version. */
    const uint32_t required = 0x1FFu; /* bits 0..8 */
    if ((seen & required) != required || !have_schema) {
        return BH_PKG_ERR_MANIFEST_FIELD;
    }

    /* Cross-field checks. */
    if (strcmp(out->entry_point, BH_PKG_MANIFEST_NAME) == 0) {
        return BH_PKG_ERR_PATH_CONFLICT;
    }
    for (uint32_t i = 0; i < out->asset_count; i++) {
        const char *ap = out->assets[i].path;
        if (strcmp(ap, BH_PKG_MANIFEST_NAME) == 0 ||
            strcmp(ap, out->entry_point) == 0) {
            return BH_PKG_ERR_PATH_CONFLICT;
        }
        if (path_is_prefix(ap, out->entry_point) ||
            path_is_prefix(out->entry_point, ap)) {
            return BH_PKG_ERR_PATH_CONFLICT;
        }
        for (uint32_t k = i + 1; k < out->asset_count; k++) {
            const char *bp = out->assets[k].path;
            if (path_is_prefix(ap, bp) || path_is_prefix(bp, ap)) {
                return BH_PKG_ERR_PATH_CONFLICT;
            }
        }
    }
    for (uint32_t i = 0; i < out->dependency_count; i++) {
        if (strcmp(out->dependencies[i].id, out->id) == 0) {
            return BH_PKG_ERR_DUPLICATE_IDENTITY;
        }
    }
    return BH_PKG_OK;
}
