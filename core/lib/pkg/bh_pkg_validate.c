/* SPDX-License-Identifier: MIT */
/*
 * Package content validation and platform compatibility engine.
 *
 * All content stays in caller-owned memory: the package is never extracted
 * into a directory, never installed, and no entry is ever executed.
 */
#include "pkg.h"

#include <string.h>

void bh_pkg_limits_default(bh_pkg_limits_t *out) {
    if (out == NULL) return;
    out->max_archive_size = BH_ZIP_DEFAULT_MAX_ARCHIVE_SIZE;
    out->max_entries = BH_ZIP_DEFAULT_MAX_ENTRIES;
    out->max_entry_size = BH_ZIP_DEFAULT_MAX_ENTRY_SIZE;
    out->max_total_uncompressed = BH_ZIP_DEFAULT_MAX_TOTAL_UNCOMPRESSED;
    out->max_work = BH_ZIP_DEFAULT_MAX_WORK;
    out->max_manifest_size = BH_PKG_DEFAULT_MAX_MANIFEST_SIZE;
    out->max_nesting = BH_PKG_DEFAULT_MAX_NESTING;
    out->max_path_length = BH_PKG_DEFAULT_MAX_PATH_LENGTH;
    out->max_path_depth = BH_PKG_DEFAULT_MAX_PATH_DEPTH;
}

void bh_pkg_platform_default(bh_pkg_platform_t *out, bh_pkg_arch_t arch) {
    if (out == NULL) return;
    memset(out, 0, sizeof(*out));
    out->arch = (uint8_t)((unsigned)arch < BH_PKG_ARCH_COUNT ? (unsigned)arch : 0u);
    out->personality_mask = BH_PKG_ALL_PERSONALITIES;
    if (arch == BH_PKG_ARCH_ARM32 || arch == BH_PKG_ARCH_RISCV32) {
        out->memory_profile = BH_PKG_MEM_MMU_LITE;
    } else {
        out->memory_profile = BH_PKG_MEM_MMU_FULL;
    }
    out->memory_bytes = 512ull * 1024ull * 1024ull;
    out->capability_mask = BH_PKG_ALL_CAPABILITIES;
    out->allowed_permission_mask = BH_PKG_ALL_PERMISSIONS;
    out->os_version_major = 0;
    out->os_version_minor = 1;
    out->os_version_patch = 0;
    out->abi_version = 1;
}

const char *bh_pkg_status_string(bh_pkg_status_t status) {
    switch (status) {
    case BH_PKG_OK: return "ok";
    case BH_PKG_ERR_INVALID_ARGUMENT: return "invalid argument";
    case BH_PKG_ERR_LIMIT: return "limit exceeded";
    case BH_PKG_ERR_ZIP: return "invalid archive";
    case BH_PKG_ERR_CONTENT: return "corrupt content";
    case BH_PKG_ERR_MANIFEST_MISSING: return "manifest missing";
    case BH_PKG_ERR_MANIFEST_ENCODING: return "manifest encoding error";
    case BH_PKG_ERR_MANIFEST_SYNTAX: return "manifest syntax error";
    case BH_PKG_ERR_MANIFEST_DUPLICATE_KEY: return "duplicate manifest key";
    case BH_PKG_ERR_MANIFEST_NESTING: return "manifest nesting too deep";
    case BH_PKG_ERR_MANIFEST_SCHEMA: return "unsupported schema version";
    case BH_PKG_ERR_MANIFEST_FIELD: return "invalid manifest field";
    case BH_PKG_ERR_DUPLICATE_IDENTITY: return "duplicate identity";
    case BH_PKG_ERR_ENTRY_MISSING: return "entry point missing";
    case BH_PKG_ERR_RESOURCE_MISSING: return "declared resource missing";
    case BH_PKG_ERR_PATH_CONFLICT: return "conflicting path";
    case BH_PKG_ERR_UNDECLARED_CONTENT: return "undeclared content";
    case BH_PKG_ERR_DIGEST_FORMAT: return "invalid digest format";
    case BH_PKG_ERR_DIGEST_MISMATCH: return "digest mismatch";
    case BH_PKG_ERR_SIZE_MISMATCH: return "declared size mismatch";
    case BH_PKG_ERR_UNSUPPORTED_ENTRY: return "unsupported archive entry type";
    case BH_PKG_ERR_PERMISSION: return "unsupported permission request";
    case BH_PKG_ERR_COMPAT_ARCH: return "incompatible architecture";
    case BH_PKG_ERR_COMPAT_PERSONALITY: return "incompatible personality";
    case BH_PKG_ERR_COMPAT_MEMORY_PROFILE: return "incompatible memory profile";
    case BH_PKG_ERR_COMPAT_MEMORY_SIZE: return "insufficient memory";
    case BH_PKG_ERR_COMPAT_CAPABILITY: return "missing required capability";
    case BH_PKG_ERR_COMPAT_OS_VERSION: return "OS version too old";
    case BH_PKG_ERR_COMPAT_ABI_VERSION: return "ABI version too old";
    default: return "unknown";
    }
}

/* ---------- platform compatibility ---------- */

static void parse_semver3(const char *s, uint32_t v[3]) {
    v[0] = v[1] = v[2] = 0;
    unsigned idx = 0;
    uint64_t cur = 0;
    bool have = false;
    for (const char *p = s; ; p++) {
        char c = *p;
        if (c >= '0' && c <= '9') {
            if (cur < 1000000u) cur = cur * 10u + (uint64_t)(c - '0');
            have = true;
        } else if (c == '.' || c == '\0') {
            if (have && idx < 3u) {
                v[idx++] = (uint32_t)cur;
            }
            cur = 0;
            have = false;
            if (c == '\0' || idx >= 3u) break;
        } else {
            break;
        }
    }
}

bh_pkg_status_t bh_pkg_check_compat(const bh_pkg_manifest_t *manifest,
                                    const bh_pkg_platform_t *platform,
                                    uint32_t *out_reason_bits) {
    if (manifest == NULL || platform == NULL) {
        return BH_PKG_ERR_INVALID_ARGUMENT;
    }
    uint32_t reasons = 0;

    if (manifest->arch != (bh_pkg_arch_t)platform->arch) {
        reasons |= BH_PKG_REASON_ARCH;
    }
    if ((manifest->personality >= BH_PKG_PERSONALITY_COUNT) ||
        !(platform->personality_mask &
          BH_PKG_PERSONALITY_BIT(manifest->personality))) {
        reasons |= BH_PKG_REASON_PERSONALITY;
    }
    if ((unsigned)manifest->memory_profile >
        (unsigned)platform->memory_profile) {
        reasons |= BH_PKG_REASON_MEMORY_PROFILE;
    }
    if (manifest->memory_bytes > platform->memory_bytes) {
        reasons |= BH_PKG_REASON_MEMORY_BYTES;
    }
    if (manifest->capability_mask & ~platform->capability_mask) {
        reasons |= BH_PKG_REASON_CAPABILITY;
    }
    if (manifest->permission_mask & ~platform->allowed_permission_mask) {
        reasons |= BH_PKG_REASON_PERMISSION;
    }
    uint32_t want[3], have[3];
    parse_semver3(manifest->min_os_version, want);
    have[0] = platform->os_version_major;
    have[1] = platform->os_version_minor;
    have[2] = platform->os_version_patch;
    for (int i = 0; i < 3; i++) {
        if (want[i] > have[i]) {
            reasons |= BH_PKG_REASON_OS_VERSION;
            break;
        }
        if (want[i] < have[i]) break;
    }
    if (manifest->has_min_abi_version &&
        manifest->min_abi_version > platform->abi_version) {
        reasons |= BH_PKG_REASON_ABI_VERSION;
    }
    if (out_reason_bits != NULL) {
        *out_reason_bits = reasons;
    }
    if (reasons == 0) return BH_PKG_OK;
    if (reasons & BH_PKG_REASON_ARCH) return BH_PKG_ERR_COMPAT_ARCH;
    if (reasons & BH_PKG_REASON_PERSONALITY) return BH_PKG_ERR_COMPAT_PERSONALITY;
    if (reasons & BH_PKG_REASON_MEMORY_PROFILE) return BH_PKG_ERR_COMPAT_MEMORY_PROFILE;
    if (reasons & BH_PKG_REASON_MEMORY_BYTES) return BH_PKG_ERR_COMPAT_MEMORY_SIZE;
    if (reasons & BH_PKG_REASON_CAPABILITY) return BH_PKG_ERR_COMPAT_CAPABILITY;
    if (reasons & BH_PKG_REASON_PERMISSION) return BH_PKG_ERR_PERMISSION;
    if (reasons & BH_PKG_REASON_OS_VERSION) return BH_PKG_ERR_COMPAT_OS_VERSION;
    return BH_PKG_ERR_COMPAT_ABI_VERSION;
}

/* ---------- package validation ---------- */

static void set_detail(bh_pkg_result_t *out, const char *msg) {
    size_t n = strlen(msg);
    if (n >= sizeof(out->detail)) n = sizeof(out->detail) - 1;
    memcpy(out->detail, msg, n);
    out->detail[n] = '\0';
}

static bh_pkg_status_t fail(bh_pkg_result_t *out, bh_pkg_status_t st,
                            const char *detail) {
    out->status = st;
    if (detail != NULL) set_detail(out, detail);
    return st;
}

static bh_pkg_status_t map_zip_status(bh_zip_status_t st) {
    if (st == BH_ZIP_OK) return BH_PKG_OK;
    if (st == BH_ZIP_ERR_LIMIT || st == BH_ZIP_ERR_BUDGET) {
        return BH_PKG_ERR_LIMIT;
    }
    if (st == BH_ZIP_ERR_UNSUPPORTED) {
        return BH_PKG_ERR_UNSUPPORTED_ENTRY;
    }
    return BH_PKG_ERR_ZIP;
}

static bh_pkg_status_t map_read_status(bh_zip_status_t st) {
    if (st == BH_ZIP_OK) return BH_PKG_OK;
    if (st == BH_ZIP_ERR_LIMIT || st == BH_ZIP_ERR_BUDGET ||
        st == BH_ZIP_ERR_BUFFER_TOO_SMALL) {
        return BH_PKG_ERR_LIMIT;
    }
    if (st == BH_ZIP_ERR_INVALID_ARGUMENT) return BH_PKG_ERR_INVALID_ARGUMENT;
    return BH_PKG_ERR_CONTENT;
}

static bool names_equal(const char *a, size_t alen, const char *b) {
    size_t blen = strlen(b);
    return alen == blen && memcmp(a, b, alen) == 0;
}

static bool entry_is_file(const bh_zip_t *zip, const bh_zip_entry_t *e) {
    return e != NULL && bh_zip_entry_type(e) == BH_ZIP_ENTRY_FILE &&
           bh_zip_entry_name(zip, e, NULL) != NULL;
}

bh_pkg_status_t bh_pkg_validate(const void *data, size_t data_size,
                                const bh_pkg_limits_t *limits,
                                const bh_pkg_workspace_t *ws,
                                bh_pkg_result_t *out) {
    if (data == NULL || ws == NULL || out == NULL || data_size == 0) {
        return BH_PKG_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    out->signature_status = BH_PKG_SIGNATURE_ABSENT;
    out->trust_status = BH_PKG_TRUST_UNTRUSTED;
    out->integrity_status = BH_PKG_INTEGRITY_NONE;

    bh_pkg_limits_t def;
    bh_pkg_limits_default(&def);
    const bh_pkg_limits_t *lim = limits != NULL ? limits : &def;

    if (lim->max_manifest_size == 0 || lim->max_nesting == 0 ||
        lim->max_path_length == 0 || lim->max_path_depth == 0 ||
        lim->max_entries == 0 || lim->max_entry_size == 0 ||
        lim->max_archive_size == 0) {
        return fail(out, BH_PKG_ERR_INVALID_ARGUMENT, "invalid limits");
    }
    if (ws->zip_entries == NULL || ws->zip_entry_cap == 0 ||
        ws->zip_name_buf == NULL || ws->zip_name_buf_cap == 0 ||
        ws->manifest_buf == NULL || ws->manifest_buf_cap == 0 ||
        ws->entry_buf == NULL || ws->entry_buf_cap == 0 ||
        ws->deflate_ws == NULL) {
        return fail(out, BH_PKG_ERR_INVALID_ARGUMENT, "workspace buffers required");
    }
    if (data_size > lim->max_archive_size) {
        return fail(out, BH_PKG_ERR_LIMIT, "package archive too large");
    }

    bh_zip_limits_t zlim;
    bh_zip_limits_default(&zlim);
    zlim.max_archive_size = lim->max_archive_size;
    zlim.max_entries = lim->max_entries;
    zlim.max_entry_size = lim->max_entry_size;
    zlim.max_total_uncompressed = lim->max_total_uncompressed;
    zlim.max_work = lim->max_work;
    zlim.max_filename_length = lim->max_path_length;
    zlim.max_path_depth = lim->max_path_depth;

    bh_zip_mem_ctx_t mctx;
    bh_zip_io_t io;
    bh_zip_io_memory_init(&io, &mctx, data, data_size);

    bh_zip_t zip;
    bh_zip_status_t zst = bh_zip_init(&zip, io, &zlim, ws->zip_entries,
                                      ws->zip_entry_cap, ws->zip_name_buf,
                                      ws->zip_name_buf_cap);
    if (zst != BH_ZIP_OK) {
        bh_pkg_status_t st = map_zip_status(zst);
        return fail(out, st, bh_zip_status_string(zst));
    }
    zst = bh_zip_validate(&zip);
    if (zst != BH_ZIP_OK) {
        bh_pkg_status_t st = map_zip_status(zst);
        return fail(out, st, bh_zip_status_string(zst));
    }
    out->zip_entry_count = bh_zip_entry_count(&zip);

    /* Locate and parse manifest.json at the archive root. */
    const bh_zip_entry_t *ment = bh_zip_find(&zip, BH_PKG_MANIFEST_NAME,
                                             BH_PKG_MANIFEST_NAME_LEN);
    if (ment == NULL || !entry_is_file(&zip, ment)) {
        return fail(out, BH_PKG_ERR_MANIFEST_MISSING, "manifest.json not found");
    }
    if (ment->uncompressed_size > lim->max_manifest_size) {
        return fail(out, BH_PKG_ERR_LIMIT, "manifest too large");
    }
    if (ment->uncompressed_size > ws->manifest_buf_cap) {
        return fail(out, BH_PKG_ERR_LIMIT, "manifest buffer too small");
    }
    size_t msize = 0;
    zst = bh_zip_read_entry(&zip, ment, ws->manifest_buf, ws->manifest_buf_cap,
                            ws->deflate_ws, &msize);
    if (zst != BH_ZIP_OK) {
        bh_pkg_status_t st = map_read_status(zst);
        if (st == BH_PKG_ERR_CONTENT) out->integrity_status = BH_PKG_INTEGRITY_FAILED;
        return fail(out, st, bh_zip_status_string(zst));
    }

    bh_pkg_status_t st = bh_pkg_manifest_parse(ws->manifest_buf, msize,
                                               lim->max_nesting, &out->manifest);
    if (st != BH_PKG_OK) {
        return fail(out, st, bh_pkg_status_string(st));
    }
    const bh_pkg_manifest_t *m = &out->manifest;
    out->declared_file_count = 1u + m->asset_count;

    /* Required entry point must exist as a file. */
    const bh_zip_entry_t *ep = bh_zip_find(&zip, m->entry_point,
                                           strlen(m->entry_point));
    if (ep == NULL || !entry_is_file(&zip, ep)) {
        return fail(out, BH_PKG_ERR_ENTRY_MISSING, "entry point missing");
    }

    /* Every declared asset must exist as a file. */
    for (uint32_t i = 0; i < m->asset_count; i++) {
        const bh_zip_entry_t *ae = bh_zip_find(&zip, m->assets[i].path,
                                               strlen(m->assets[i].path));
        if (ae == NULL || !entry_is_file(&zip, ae)) {
            return fail(out, BH_PKG_ERR_RESOURCE_MISSING, "declared asset missing");
        }
    }

    /* Reject undeclared file content and conflicting file paths. */
    for (uint32_t i = 0; i < bh_zip_entry_count(&zip); i++) {
        const bh_zip_entry_t *e = bh_zip_entry_at(&zip, i);
        if (!entry_is_file(&zip, e)) continue;
        size_t nlen = 0;
        const char *name = bh_zip_entry_name(&zip, e, &nlen);
        if (name == NULL) {
            return fail(out, BH_PKG_ERR_ZIP, "entry name unavailable");
        }
        bool declared = false;
        if (names_equal(name, nlen, BH_PKG_MANIFEST_NAME)) declared = true;
        if (names_equal(name, nlen, m->entry_point)) declared = true;
        for (uint32_t k = 0; k < m->asset_count && !declared; k++) {
            if (names_equal(name, nlen, m->assets[k].path)) declared = true;
        }
        if (!declared) {
            return fail(out, BH_PKG_ERR_UNDECLARED_CONTENT, "undeclared file in package");
        }
        for (uint32_t k = i + 1; k < bh_zip_entry_count(&zip); k++) {
            const bh_zip_entry_t *o = bh_zip_entry_at(&zip, k);
            if (!entry_is_file(&zip, o)) continue;
            size_t olen = 0;
            const char *oname = bh_zip_entry_name(&zip, o, &olen);
            if (oname == NULL) {
                return fail(out, BH_PKG_ERR_ZIP, "entry name unavailable");
            }
            if ((olen > nlen && strncmp(name, oname, nlen) == 0 && oname[nlen] == '/') ||
                (nlen > olen && strncmp(oname, name, olen) == 0 && name[olen] == '/')) {
                return fail(out, BH_PKG_ERR_PATH_CONFLICT, "file conflicts with directory path");
            }
        }
    }
    /* Integrity: entry point digest independent of ZIP CRC32. */
    if (ep->uncompressed_size > ws->entry_buf_cap ||
        ep->uncompressed_size > lim->max_entry_size) {
        return fail(out, BH_PKG_ERR_LIMIT, "entry point exceeds buffer limit");
    }
    size_t got = 0;
    zst = bh_zip_read_entry(&zip, ep, ws->entry_buf, ws->entry_buf_cap,
                            ws->deflate_ws, &got);
    if (zst != BH_ZIP_OK) {
        bh_pkg_status_t rs = map_read_status(zst);
        if (rs == BH_PKG_ERR_CONTENT) out->integrity_status = BH_PKG_INTEGRITY_FAILED;
        return fail(out, rs, bh_zip_status_string(zst));
    }
    uint8_t digest[BH_PKG_SHA256_BYTES];
    if (bh_pkg_sha256(ws->entry_buf, got, digest) != 0) {
        return fail(out, BH_PKG_ERR_CONTENT, "hash calculation failed");
    }
    if (memcmp(digest, m->entry_sha256, BH_PKG_SHA256_BYTES) != 0) {
        out->integrity_status = BH_PKG_INTEGRITY_FAILED;
        return fail(out, BH_PKG_ERR_DIGEST_MISMATCH, "entry point digest mismatch");
    }
    out->verified_file_count = 1u;

    /* Integrity: each declared asset digest and optional size. */
    for (uint32_t i = 0; i < m->asset_count; i++) {
        const bh_pkg_asset_t *a = &m->assets[i];
        const bh_zip_entry_t *ae = bh_zip_find(&zip, a->path, strlen(a->path));
        if (ae == NULL || !entry_is_file(&zip, ae)) {
            return fail(out, BH_PKG_ERR_RESOURCE_MISSING, "declared asset missing");
        }
        if (ae->uncompressed_size > ws->entry_buf_cap ||
            ae->uncompressed_size > lim->max_entry_size) {
            return fail(out, BH_PKG_ERR_LIMIT, "asset exceeds buffer limit");
        }
        got = 0;
        zst = bh_zip_read_entry(&zip, ae, ws->entry_buf, ws->entry_buf_cap,
                                ws->deflate_ws, &got);
        if (zst != BH_ZIP_OK) {
            bh_pkg_status_t rs = map_read_status(zst);
            if (rs == BH_PKG_ERR_CONTENT) out->integrity_status = BH_PKG_INTEGRITY_FAILED;
            return fail(out, rs, bh_zip_status_string(zst));
        }
        if (a->has_size && a->size_bytes != (uint64_t)got) {
            out->integrity_status = BH_PKG_INTEGRITY_FAILED;
            return fail(out, BH_PKG_ERR_SIZE_MISMATCH, "asset size mismatch");
        }
        if (bh_pkg_sha256(ws->entry_buf, got, digest) != 0) {
            return fail(out, BH_PKG_ERR_CONTENT, "hash calculation failed");
        }
        if (memcmp(digest, a->sha256, BH_PKG_SHA256_BYTES) != 0) {
            out->integrity_status = BH_PKG_INTEGRITY_FAILED;
            return fail(out, BH_PKG_ERR_DIGEST_MISMATCH, "asset digest mismatch");
        }
        out->verified_file_count++;
    }

    out->integrity_status = BH_PKG_INTEGRITY_VERIFIED;
    out->status = BH_PKG_OK;
    set_detail(out, "valid");
    return BH_PKG_OK;
}
