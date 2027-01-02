/* SPDX-License-Identifier: MIT */
/*
 * Host application-package inspection tool.
 *
 * Read-only inspection only: no installation, no extraction into live
 * directories, no executable launch, no permission grant.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pkg.h"

static void usage(const char *prog) {
    fprintf(stderr,
            "usage: %s [options] <package.zip>\n"
            "options:\n"
            "  --arch <x86_64|arm64|riscv64|arm32|riscv32>  platform arch (default x86_64)\n"
            "  --personality <native|linux|android>         only this personality accepted (default all)\n"
            "  --memory-profile <mpu_only|mmu_lite|mmu_full> platform memory model\n"
            "  --memory-bytes <N>                           platform memory bytes (default 512MiB)\n"
            "  --deny-permission <name>                     remove permission from platform policy\n"
            "  --drop-capability <name>                     remove capability from platform\n"
            "  --os-version <X.Y.Z>                         platform OS version (default 0.1.0)\n"
            "  --abi <N>                                    platform ABI version (default 1)\n"
            "  --max-manifest-size <N>                      manifest size limit (default 65536)\n",
            prog);
}

static int parse_u64(const char *s, uint64_t *out) {
    if (s == NULL || *s == '\0' || *s == '-') return -1;
    errno = 0;
    char *end = NULL;
    unsigned long long v = strtoull(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0') return -1;
    *out = (uint64_t)v;
    return 0;
}

static int parse_os_version(const char *s, uint32_t out[3]) {
    unsigned v[3] = {0, 0, 0};
    int n = sscanf(s, "%u.%u.%u", &v[0], &v[1], &v[2]);
    if (n < 1 || n > 3) return -1;
    for (int i = 0; i < 3; i++) out[i] = v[i];
    return 0;
}

static void print_reasons(uint32_t reasons) {
    static const struct { uint32_t bit; const char *name; } names[] = {
        {BH_PKG_REASON_ARCH, "architecture"},
        {BH_PKG_REASON_PERSONALITY, "personality"},
        {BH_PKG_REASON_MEMORY_PROFILE, "memory_profile"},
        {BH_PKG_REASON_MEMORY_BYTES, "memory_size"},
        {BH_PKG_REASON_CAPABILITY, "capability"},
        {BH_PKG_REASON_PERMISSION, "permission"},
        {BH_PKG_REASON_OS_VERSION, "os_version"},
        {BH_PKG_REASON_ABI_VERSION, "abi_version"},
    };
    int first = 1;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (reasons & names[i].bit) {
            printf("%s%s", first ? "" : ", ", names[i].name);
            first = 0;
        }
    }
}

static void print_hex32(const uint8_t *b) {
    for (unsigned i = 0; i < BH_PKG_SHA256_BYTES; i++) {
        printf("%02x", b[i]);
    }
}

int main(int argc, char **argv) {
    bh_pkg_arch_t arch = BH_PKG_ARCH_X86_64;
    bool restrict_personality = false;
    bh_pkg_personality_t personality = BH_PKG_PERSONALITY_NATIVE;
    bool have_mem_profile = false;
    bh_pkg_memory_profile_t mem_profile = BH_PKG_MEM_MMU_FULL;
    uint64_t memory_bytes = 512ull * 1024ull * 1024ull;
    uint32_t deny_permissions = 0;
    uint32_t drop_capabilities = 0;
    uint32_t osv[3] = {0, 1, 0};
    uint32_t abi = 1;
    bh_pkg_limits_t limits;
    bh_pkg_limits_default(&limits);
    const char *path = NULL;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            usage(argv[0]);
            return 0;
        } else if (strcmp(a, "--arch") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            int idx = bh_pkg_arch_from_name(v, strlen(v));
            if (idx <= 0) {
                fprintf(stderr, "unsupported architecture: %s\n", v);
                return 2;
            }
            arch = (bh_pkg_arch_t)idx;
        } else if (strcmp(a, "--personality") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            int idx = bh_pkg_personality_from_name(v, strlen(v));
            if (idx < 0) {
                fprintf(stderr, "unsupported personality: %s\n", v);
                return 2;
            }
            personality = (bh_pkg_personality_t)idx;
            restrict_personality = true;
        } else if (strcmp(a, "--memory-profile") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            int idx = bh_pkg_memory_profile_from_name(v, strlen(v));
            if (idx <= 0) {
                fprintf(stderr, "unsupported memory profile: %s\n", v);
                return 2;
            }
            mem_profile = (bh_pkg_memory_profile_t)idx;
            have_mem_profile = true;
        } else if (strcmp(a, "--memory-bytes") == 0 && i + 1 < argc) {
            if (parse_u64(argv[++i], &memory_bytes) != 0) {
                fprintf(stderr, "invalid memory size: %s\n", argv[i]);
                return 2;
            }
        } else if (strcmp(a, "--deny-permission") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            int idx = bh_pkg_permission_from_name(v, strlen(v));
            if (idx < 0) {
                fprintf(stderr, "unsupported permission: %s\n", v);
                return 2;
            }
            deny_permissions |= BH_PKG_PERM_BIT(idx);
        } else if (strcmp(a, "--drop-capability") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            int idx = bh_pkg_capability_from_name(v, strlen(v));
            if (idx < 0) {
                fprintf(stderr, "unsupported capability: %s\n", v);
                return 2;
            }
            drop_capabilities |= BH_PKG_CAP_BIT(idx);
        } else if (strcmp(a, "--os-version") == 0 && i + 1 < argc) {
            if (parse_os_version(argv[++i], osv) != 0) {
                fprintf(stderr, "invalid OS version: %s\n", argv[i]);
                return 2;
            }
        } else if (strcmp(a, "--abi") == 0 && i + 1 < argc) {
            uint64_t v = 0;
            if (parse_u64(argv[++i], &v) != 0 || v > UINT32_MAX) {
                fprintf(stderr, "invalid ABI version: %s\n", argv[i]);
                return 2;
            }
            abi = (uint32_t)v;
        } else if (strcmp(a, "--max-manifest-size") == 0 && i + 1 < argc) {
            uint64_t v = 0;
            if (parse_u64(argv[++i], &v) != 0 || v == 0 || v > UINT32_MAX) {
                fprintf(stderr, "invalid manifest size: %s\n", argv[i]);
                return 2;
            }
            limits.max_manifest_size = (uint32_t)v;
        } else if (a[0] == '-') {
            fprintf(stderr, "unknown option: %s\n", a);
            usage(argv[0]);
            return 2;
        } else if (path == NULL) {
            path = a;
        } else {
            fprintf(stderr, "only one package path is allowed\n");
            return 2;
        }
    }
    if (path == NULL) {
        usage(argv[0]);
        return 2;
    }

    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "cannot open %s: %s\n", path, strerror(errno));
        return 2;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        fprintf(stderr, "cannot seek %s\n", path);
        return 2;
    }
    long sz = ftell(f);
    if (sz < 0 || (uint64_t)sz > limits.max_archive_size) {
        fclose(f);
        fprintf(stderr, "package too large or unreadable: %s\n", path);
        return 2;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return 2;
    }
    size_t size = (size_t)sz;
    unsigned char *buf = (unsigned char *)malloc(size ? size : 1u);
    if (buf == NULL) {
        fclose(f);
        fprintf(stderr, "out of memory\n");
        return 2;
    }
    if (size > 0 && fread(buf, 1, size, f) != size) {
        fclose(f);
        free(buf);
        fprintf(stderr, "cannot read %s\n", path);
        return 2;
    }
    fclose(f);

    size_t name_cap = (size_t)limits.max_entries * ((size_t)limits.max_path_length + 1u);
    bh_zip_entry_t *entries = (bh_zip_entry_t *)malloc(
        (size_t)limits.max_entries * sizeof(bh_zip_entry_t));
    char *names = (char *)malloc(name_cap);
    uint8_t *manifest_buf = (uint8_t *)malloc(limits.max_manifest_size);
    uint8_t *entry_buf = (uint8_t *)malloc((size_t)limits.max_entry_size);
    bh_deflate_workspace_t *dws = (bh_deflate_workspace_t *)malloc(sizeof(*dws));
    if (!entries || !names || !manifest_buf || !entry_buf || !dws) {
        fprintf(stderr, "out of memory\n");
        free(entries); free(names); free(manifest_buf); free(entry_buf); free(dws);
        free(buf);
        return 2;
    }
    bh_pkg_workspace_t ws;
    ws.zip_entries = entries;
    ws.zip_entry_cap = limits.max_entries;
    ws.zip_name_buf = names;
    ws.zip_name_buf_cap = name_cap;
    ws.manifest_buf = manifest_buf;
    ws.manifest_buf_cap = limits.max_manifest_size;
    ws.entry_buf = entry_buf;
    ws.entry_buf_cap = (size_t)limits.max_entry_size;
    ws.deflate_ws = dws;

    bh_pkg_result_t res;
    bh_pkg_status_t st = bh_pkg_validate(buf, size, &limits, &ws, &res);

    printf("package: %s\n", path);
    printf("validation: %s (%s)\n", st == BH_PKG_OK ? "PASS" : "FAIL",
           bh_pkg_status_string(st));
    if (st != BH_PKG_OK && res.detail[0] != '\0') {
        printf("validation_detail: %s\n", res.detail);
    }
    printf("signature: %s\n", res.signature_status == BH_PKG_SIGNATURE_ABSENT
           ? "ABSENT (unverified; no trust decision)" : "UNVERIFIED");
    printf("trust: UNTRUSTED (no signature verification or trusted publisher policy)\n");

    if (st == BH_PKG_OK) {
        const bh_pkg_manifest_t *m = &res.manifest;
        printf("manifest:\n");
        printf("  schema_version: %u\n", BH_PKG_SCHEMA_VERSION);
        printf("  id: %s\n", m->id);
        printf("  name: %s\n", m->name);
        printf("  version: %s\n", m->version);
        printf("  publisher: %s\n", m->publisher);
        printf("  entry_point: %s\n", m->entry_point);
        printf("  entry_sha256: ");
        print_hex32(m->entry_sha256);
        printf("\n");
        printf("  target_arch: %s\n", bh_pkg_arch_name(m->arch));
        printf("  personality: %s\n", bh_pkg_personality_name(m->personality));
        printf("  min_os_version: %s\n", m->min_os_version);
        if (m->has_min_abi_version) {
            printf("  min_abi_version: %u\n", m->min_abi_version);
        } else {
            printf("  min_abi_version: (not declared)\n");
        }
        printf("  assets: %u\n", m->asset_count);
        for (uint32_t i = 0; i < m->asset_count; i++) {
            printf("    %s sha256=", m->assets[i].path);
            print_hex32(m->assets[i].sha256);
            if (m->assets[i].has_size) {
                printf(" size=%llu", (unsigned long long)m->assets[i].size_bytes);
            }
            printf("\n");
        }
        printf("  dependencies: %u\n", m->dependency_count);
        for (uint32_t i = 0; i < m->dependency_count; i++) {
            printf("    %s", m->dependencies[i].id);
            if (m->dependencies[i].has_version) {
                printf(" version>=%s", m->dependencies[i].version);
            }
            printf("\n");
        }
        printf("  requested_permissions (requests only, no authority granted): ");
        int any = 0;
        for (unsigned i = 0; i < BH_PKG_PERM_COUNT; i++) {
            if (m->permission_mask & BH_PKG_PERM_BIT(i)) {
                printf("%s%s", any ? ", " : "", bh_pkg_permission_name(i));
                any = 1;
            }
        }
        printf("%s\n", any ? "" : "(none)");
        printf("  requirements: memory_profile=%s memory_bytes=%llu capabilities=",
               bh_pkg_memory_profile_name(m->memory_profile),
               (unsigned long long)m->memory_bytes);
        any = 0;
        for (unsigned i = 0; i < BH_PKG_CAP_COUNT; i++) {
            if (m->capability_mask & BH_PKG_CAP_BIT(i)) {
                printf("%s%s", any ? ", " : "", bh_pkg_capability_name(i));
                any = 1;
            }
        }
        printf("%s\n", any ? "" : "(none)");
        printf("integrity: %s (%u of %u declared files verified, SHA-256 independent of ZIP CRC32)\n",
               res.integrity_status == BH_PKG_INTEGRITY_VERIFIED ? "VERIFIED" :
               (res.integrity_status == BH_PKG_INTEGRITY_FAILED ? "FAILED" : "NOT_CHECKED"),
               res.verified_file_count, res.declared_file_count);

        bh_pkg_platform_t plat;
        bh_pkg_platform_default(&plat, arch);
        if (have_mem_profile) plat.memory_profile = (uint8_t)mem_profile;
        plat.memory_bytes = memory_bytes;
        plat.allowed_permission_mask &= ~deny_permissions;
        plat.capability_mask &= ~drop_capabilities;
        plat.os_version_major = osv[0];
        plat.os_version_minor = osv[1];
        plat.os_version_patch = osv[2];
        plat.abi_version = abi;
        if (restrict_personality) {
            plat.personality_mask = BH_PKG_PERSONALITY_BIT(personality);
        }
        printf("platform_target: arch=%s memory_profile=%s memory_bytes=%llu os=%u.%u.%u abi=%u\n",
               bh_pkg_arch_name((bh_pkg_arch_t)plat.arch),
               bh_pkg_memory_profile_name((bh_pkg_memory_profile_t)plat.memory_profile),
               (unsigned long long)plat.memory_bytes,
               plat.os_version_major, plat.os_version_minor, plat.os_version_patch,
               plat.abi_version);
        uint32_t reasons = 0;
        bh_pkg_status_t cs = bh_pkg_check_compat(m, &plat, &reasons);
        if (cs == BH_PKG_OK) {
            printf("compatibility: COMPATIBLE\n");
        } else {
            printf("compatibility: INCOMPATIBLE (%s; reasons: ", bh_pkg_status_string(cs));
            print_reasons(reasons);
            printf(")\n");
        }
        free(entries); free(names); free(manifest_buf); free(entry_buf); free(dws);
        free(buf);
        return cs == BH_PKG_OK ? 0 : 1;
    }

    printf("integrity: %s\n",
           res.integrity_status == BH_PKG_INTEGRITY_FAILED ? "FAILED" : "NOT_VERIFIED");
    printf("compatibility: NOT_EVALUATED (validation failed)\n");
    free(entries); free(names); free(manifest_buf); free(entry_buf); free(dws);
    free(buf);
    return 1;
}
