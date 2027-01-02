/* SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pkg.h"
#include "zip.h"
#include "deflate.h"
#include "../zip/test_common.h"

#define ZE_CAP 256u
#define NAME_CAP 32768u
#define MANIFEST_CAP (80u * 1024u)
#define ENTRY_CAP (128u * 1024u)

static bh_zip_entry_t g_entries[ZE_CAP];
static char g_names[NAME_CAP];
static uint8_t g_manifest[MANIFEST_CAP];
static uint8_t g_entry[ENTRY_CAP];
static bh_deflate_workspace_t g_dws;

static bh_pkg_workspace_t default_ws(void) {
    bh_pkg_workspace_t ws;
    ws.zip_entries = g_entries;
    ws.zip_entry_cap = ZE_CAP;
    ws.zip_name_buf = g_names;
    ws.zip_name_buf_cap = sizeof(g_names);
    ws.manifest_buf = g_manifest;
    ws.manifest_buf_cap = sizeof(g_manifest);
    ws.entry_buf = g_entry;
    ws.entry_buf_cap = sizeof(g_entry);
    ws.deflate_ws = &g_dws;
    return ws;
}

static bh_pkg_status_t status_from_name(const char *name) {
#define S(x) if (strcmp(name, #x) == 0) return x
    S(BH_PKG_OK);
    S(BH_PKG_ERR_INVALID_ARGUMENT);
    S(BH_PKG_ERR_LIMIT);
    S(BH_PKG_ERR_ZIP);
    S(BH_PKG_ERR_CONTENT);
    S(BH_PKG_ERR_MANIFEST_MISSING);
    S(BH_PKG_ERR_MANIFEST_ENCODING);
    S(BH_PKG_ERR_MANIFEST_SYNTAX);
    S(BH_PKG_ERR_MANIFEST_DUPLICATE_KEY);
    S(BH_PKG_ERR_MANIFEST_NESTING);
    S(BH_PKG_ERR_MANIFEST_SCHEMA);
    S(BH_PKG_ERR_MANIFEST_FIELD);
    S(BH_PKG_ERR_DUPLICATE_IDENTITY);
    S(BH_PKG_ERR_ENTRY_MISSING);
    S(BH_PKG_ERR_RESOURCE_MISSING);
    S(BH_PKG_ERR_PATH_CONFLICT);
    S(BH_PKG_ERR_UNDECLARED_CONTENT);
    S(BH_PKG_ERR_DIGEST_FORMAT);
    S(BH_PKG_ERR_DIGEST_MISMATCH);
    S(BH_PKG_ERR_SIZE_MISMATCH);
    S(BH_PKG_ERR_UNSUPPORTED_ENTRY);
    S(BH_PKG_ERR_PERMISSION);
    S(BH_PKG_ERR_COMPAT_ARCH);
    S(BH_PKG_ERR_COMPAT_PERSONALITY);
    S(BH_PKG_ERR_COMPAT_MEMORY_PROFILE);
    S(BH_PKG_ERR_COMPAT_MEMORY_SIZE);
    S(BH_PKG_ERR_COMPAT_CAPABILITY);
    S(BH_PKG_ERR_COMPAT_OS_VERSION);
    S(BH_PKG_ERR_COMPAT_ABI_VERSION);
#undef S
    fprintf(stderr, "unknown expected status name: %s\n", name);
    exit(1);
}

static bh_pkg_status_t run_validate(const unsigned char *buf, size_t size,
                                    const bh_pkg_limits_t *lim,
                                    bh_pkg_result_t *res) {
    bh_pkg_workspace_t ws = default_ws();
    return bh_pkg_validate(buf, size, lim, &ws, res);
}

static void check_valid_case(const char *root, const char *name) {
    char cdir[512], apath[512];
    tc_join(cdir, sizeof(cdir), root, "/valid/");
    tc_join(cdir, sizeof(cdir), cdir, name);
    tc_join(apath, sizeof(apath), cdir, "/package.zip");
    size_t size = 0;
    unsigned char *buf = tc_read_file(apath, &size);

    bh_pkg_result_t res;
    bh_pkg_status_t st = run_validate(buf, size, NULL, &res);
    if (st != BH_PKG_OK) {
        fprintf(stderr, "valid case %s failed: %s (%s)\n", name,
                bh_pkg_status_string(st), res.detail);
        exit(1);
    }
    tc_must(res.status == BH_PKG_OK, "result status ok");
    tc_must(res.integrity_status == BH_PKG_INTEGRITY_VERIFIED, "integrity verified");
    tc_must(res.signature_status == BH_PKG_SIGNATURE_ABSENT, "signature absent");
    tc_must(res.trust_status == BH_PKG_TRUST_UNTRUSTED, "untrusted");
    tc_must(res.verified_file_count == res.declared_file_count, "verified count");
    tc_must(res.zip_entry_count >= 2, "zip entry count");

    if (strcmp(name, "native_x86_64") == 0) {
        tc_must(strcmp(res.manifest.id, "org.bharat.demo") == 0, "id");
        tc_must(strcmp(res.manifest.name, "Bharat Demo") == 0, "name");
        tc_must(strcmp(res.manifest.version, "1.2.0") == 0, "version");
        tc_must(strcmp(res.manifest.publisher, "Bharat Project") == 0, "publisher");
        tc_must(strcmp(res.manifest.entry_point, "bin/demo") == 0, "entry point");
        tc_must(res.manifest.arch == BH_PKG_ARCH_X86_64, "arch");
        tc_must(res.manifest.personality == BH_PKG_PERSONALITY_NATIVE, "personality");
        tc_must(strcmp(res.manifest.min_os_version, "0.1.0") == 0, "min os");
        tc_must(res.manifest.has_min_abi_version && res.manifest.min_abi_version == 1, "abi");
        tc_must(res.manifest.asset_count == 2, "asset count");
        tc_must(res.manifest.dependency_count == 2, "dep count");
        tc_must(strcmp(res.manifest.dependencies[0].id, "org.bharat.runtime") == 0, "dep id");
        tc_must(res.manifest.dependencies[0].has_version, "dep version present");
        tc_must(!res.manifest.dependencies[1].has_version, "dep version absent");
        uint32_t want_perms = BH_PKG_PERM_BIT(BH_PKG_PERM_NETWORK) |
                              BH_PKG_PERM_BIT(BH_PKG_PERM_STORAGE) |
                              BH_PKG_PERM_BIT(BH_PKG_PERM_CRYPTO);
        tc_must(res.manifest.permission_mask == want_perms, "permission mask");
        tc_must(res.manifest.memory_profile == BH_PKG_MEM_MMU_LITE, "mem profile");
        tc_must(res.manifest.memory_bytes == 4ull * 1024ull * 1024ull, "mem bytes");
        tc_must((res.manifest.capability_mask & BH_PKG_CAP_BIT(BH_PKG_CAP_CRYPTO_SHA256)) != 0,
                "capability sha256");
    } else if (strncmp(name, "arch_", 5) == 0) {
        bh_pkg_arch_t want = BH_PKG_ARCH_UNKNOWN;
        if (strcmp(name, "arch_arm64") == 0) want = BH_PKG_ARCH_ARM64;
        if (strcmp(name, "arch_riscv64") == 0) want = BH_PKG_ARCH_RISCV64;
        if (strcmp(name, "arch_arm32") == 0) want = BH_PKG_ARCH_ARM32;
        if (strcmp(name, "arch_riscv32") == 0) want = BH_PKG_ARCH_RISCV32;
        tc_must(res.manifest.arch == want, "multi-arch fixture arch");
        tc_must(res.manifest.personality == BH_PKG_PERSONALITY_NATIVE, "arch personality");
        if (want == BH_PKG_ARCH_ARM32 || want == BH_PKG_ARCH_RISCV32) {
            tc_must(res.manifest.memory_profile == BH_PKG_MEM_MPU_ONLY, "32-bit mpu profile");
        }
    } else if (strcmp(name, "personality_linux") == 0) {
        tc_must(res.manifest.personality == BH_PKG_PERSONALITY_LINUX, "linux personality");
        tc_must(res.manifest.asset_count == 0, "linux assets");
    } else if (strcmp(name, "personality_android") == 0) {
        tc_must(res.manifest.personality == BH_PKG_PERSONALITY_ANDROID, "android personality");
    } else if (strcmp(name, "minimal") == 0) {
        tc_must(res.manifest.asset_count == 0 && res.manifest.dependency_count == 0, "minimal arrays");
        tc_must(res.manifest.permission_mask == 0, "minimal permissions");
        tc_must(!res.manifest.has_min_abi_version, "minimal abi optional");
        tc_must(res.manifest.memory_profile == BH_PKG_MEM_ANY, "minimal mem profile");
    } else if (strcmp(name, "utf8_metadata") == 0) {
        tc_must(strncmp(res.manifest.name, "Caf", 3) == 0, "utf8 name");
        tc_must(strstr(res.manifest.assets[0].path, "caf") != NULL, "utf8 asset path");
    }
    free(buf);
}

static void check_invalid_cases(const char *root) {
    char tpath[512];
    tc_join(tpath, sizeof(tpath), root, "/invalid_cases.tsv");
    size_t list_size = 0;
    unsigned char *list = tc_read_file(tpath, &list_size);
    char *s = (char *)list;
    size_t pos = 0;
    int checked = 0;
    while (pos < list_size) {
        size_t end = pos;
        while (end < list_size && s[end] != '\n') end++;
        if (end == pos) break;
        s[end] = '\0';
        char *tab = strchr(s + pos, '\t');
        tc_must(tab != NULL, "invalid tsv tab");
        *tab = '\0';
        const char *fname = s + pos;
        const char *expect_name = tab + 1;
        pos = end + 1;

        char fpath[512];
        tc_join(fpath, sizeof(fpath), root, "/invalid/");
        tc_join(fpath, sizeof(fpath), fpath, fname);
        size_t asize = 0;
        unsigned char *abuf = tc_read_file(fpath, &asize);
        bh_pkg_status_t expect = status_from_name(expect_name);

        bh_pkg_result_t res;
        bh_pkg_status_t st = run_validate(abuf, asize, NULL, &res);
        if (st != expect) {
            fprintf(stderr, "%s: got %s (%d), expected %s\n", fname,
                    bh_pkg_status_string(st), (int)st, expect_name);
            exit(1);
        }
        tc_must(res.status == st, "result status mirrors validation status");
        tc_must(res.signature_status == BH_PKG_SIGNATURE_ABSENT, "invalid sig absent");
        tc_must(res.trust_status == BH_PKG_TRUST_UNTRUSTED, "invalid untrusted");
        if (st == BH_PKG_ERR_DIGEST_MISMATCH || st == BH_PKG_ERR_SIZE_MISMATCH ||
            st == BH_PKG_ERR_CONTENT) {
            tc_must(res.integrity_status == BH_PKG_INTEGRITY_FAILED, "integrity failed");
        }
        free(abuf);
        checked++;
    }
    printf("invalid fixture cases: %d PASSED\n", checked);
    free(list);
}

static bh_pkg_result_t load_result(const char *root, const char *case_name) {
    char cdir[512], apath[512];
    tc_join(cdir, sizeof(cdir), root, "/valid/");
    tc_join(cdir, sizeof(cdir), cdir, case_name);
    tc_join(apath, sizeof(apath), cdir, "/package.zip");
    size_t size = 0;
    unsigned char *buf = tc_read_file(apath, &size);
    bh_pkg_result_t res;
    bh_pkg_status_t st = run_validate(buf, size, NULL, &res);
    tc_must(st == BH_PKG_OK, "compat fixture validates");
    free(buf);
    return res;
}

static void check_compatibility(const char *root) {
    bh_pkg_result_t res = load_result(root, "native_x86_64");
    bh_pkg_platform_t plat;
    uint32_t reasons = 0;

    bh_pkg_platform_default(&plat, BH_PKG_ARCH_X86_64);
    tc_must(bh_pkg_check_compat(&res.manifest, &plat, &reasons) == BH_PKG_OK, "compat default");
    tc_must(reasons == 0, "no compat reasons");

    plat.arch = BH_PKG_ARCH_ARM64;
    tc_must(bh_pkg_check_compat(&res.manifest, &plat, &reasons) == BH_PKG_ERR_COMPAT_ARCH,
            "arch mismatch");
    tc_must((reasons & BH_PKG_REASON_ARCH) != 0, "arch reason bit");

    bh_pkg_platform_default(&plat, BH_PKG_ARCH_X86_64);
    plat.os_version_major = 0; plat.os_version_minor = 0; plat.os_version_patch = 9;
    tc_must(bh_pkg_check_compat(&res.manifest, &plat, &reasons) == BH_PKG_ERR_COMPAT_OS_VERSION,
            "os too old");
    tc_must((reasons & BH_PKG_REASON_OS_VERSION) != 0, "os reason bit");

    bh_pkg_platform_default(&plat, BH_PKG_ARCH_X86_64);
    plat.abi_version = 0;
    tc_must(bh_pkg_check_compat(&res.manifest, &plat, &reasons) == BH_PKG_ERR_COMPAT_ABI_VERSION,
            "abi too old");
    tc_must((reasons & BH_PKG_REASON_ABI_VERSION) != 0, "abi reason bit");

    bh_pkg_platform_default(&plat, BH_PKG_ARCH_X86_64);
    plat.memory_profile = BH_PKG_MEM_MPU_ONLY;
    tc_must(bh_pkg_check_compat(&res.manifest, &plat, &reasons) == BH_PKG_ERR_COMPAT_MEMORY_PROFILE,
            "memory profile mismatch");

    bh_pkg_platform_default(&plat, BH_PKG_ARCH_X86_64);
    plat.memory_bytes = 1024;
    tc_must(bh_pkg_check_compat(&res.manifest, &plat, &reasons) == BH_PKG_ERR_COMPAT_MEMORY_SIZE,
            "memory size mismatch");

    bh_pkg_platform_default(&plat, BH_PKG_ARCH_X86_64);
    plat.capability_mask &= ~BH_PKG_CAP_BIT(BH_PKG_CAP_CRYPTO_SHA256);
    tc_must(bh_pkg_check_compat(&res.manifest, &plat, &reasons) == BH_PKG_ERR_COMPAT_CAPABILITY,
            "capability missing");
    tc_must((reasons & BH_PKG_REASON_CAPABILITY) != 0, "capability reason bit");

    bh_pkg_platform_default(&plat, BH_PKG_ARCH_X86_64);
    plat.allowed_permission_mask &= ~BH_PKG_PERM_BIT(BH_PKG_PERM_STORAGE);
    tc_must(bh_pkg_check_compat(&res.manifest, &plat, &reasons) == BH_PKG_ERR_PERMISSION,
            "permission denied");
    tc_must((reasons & BH_PKG_REASON_PERMISSION) != 0, "permission reason bit");

    /* Multiple reasons are reported together; the returned code is the first
       incompatibility in the documented priority order. */
    bh_pkg_platform_default(&plat, BH_PKG_ARCH_ARM64);
    plat.personality_mask = BH_PKG_PERSONALITY_BIT(BH_PKG_PERSONALITY_NATIVE);
    plat.memory_bytes = 1;
    plat.capability_mask = 0;
    plat.allowed_permission_mask = 0;
    plat.os_version_major = 0; plat.os_version_minor = 0; plat.os_version_patch = 0;
    plat.abi_version = 0;
    bh_pkg_status_t st = bh_pkg_check_compat(&res.manifest, &plat, &reasons);
    tc_must(st == BH_PKG_ERR_COMPAT_ARCH, "multi reason priority");
    uint32_t all = BH_PKG_REASON_ARCH | BH_PKG_REASON_MEMORY_BYTES |
                   BH_PKG_REASON_CAPABILITY | BH_PKG_REASON_PERMISSION |
                   BH_PKG_REASON_OS_VERSION | BH_PKG_REASON_ABI_VERSION;
    tc_must((reasons & all) == all, "all reason bits");

    /* Personality declarations. */
    bh_pkg_result_t linux_pkg = load_result(root, "personality_linux");
    bh_pkg_platform_default(&plat, BH_PKG_ARCH_X86_64);
    plat.personality_mask = BH_PKG_PERSONALITY_BIT(BH_PKG_PERSONALITY_NATIVE);
    tc_must(bh_pkg_check_compat(&linux_pkg.manifest, &plat, &reasons) ==
            BH_PKG_ERR_COMPAT_PERSONALITY, "linux personality rejected");
    tc_must((reasons & BH_PKG_REASON_PERSONALITY) != 0, "personality reason bit");
    plat.personality_mask |= BH_PKG_PERSONALITY_BIT(BH_PKG_PERSONALITY_LINUX);
    tc_must(bh_pkg_check_compat(&linux_pkg.manifest, &plat, &reasons) == BH_PKG_OK,
            "linux personality accepted");

    bh_pkg_result_t and_pkg = load_result(root, "personality_android");
    bh_pkg_platform_default(&plat, BH_PKG_ARCH_X86_64);
    plat.personality_mask = BH_PKG_PERSONALITY_BIT(BH_PKG_PERSONALITY_NATIVE) |
                            BH_PKG_PERSONALITY_BIT(BH_PKG_PERSONALITY_ANDROID);
    tc_must(bh_pkg_check_compat(&and_pkg.manifest, &plat, &reasons) == BH_PKG_OK,
            "android personality accepted");

    /* Each architecture fixture is accepted on its own target and rejected on
       every other architecture. */
    static const char *const arch_cases[5][2] = {
        {"arch_x86_64", "native_x86_64"},
        {"arch_arm64", "arch_arm64"},
        {"arch_riscv64", "arch_riscv64"},
        {"arch_arm32", "arch_arm32"},
        {"arch_riscv32", "arch_riscv32"},
    };
    static const bh_pkg_arch_t arch_ids[5] = {
        BH_PKG_ARCH_X86_64, BH_PKG_ARCH_ARM64, BH_PKG_ARCH_RISCV64,
        BH_PKG_ARCH_ARM32, BH_PKG_ARCH_RISCV32,
    };
    for (int i = 0; i < 5; i++) {
        bh_pkg_result_t ar = load_result(root, arch_cases[i][1]);
        for (int k = 0; k < 5; k++) {
            bh_pkg_platform_default(&plat, arch_ids[k]);
            bh_pkg_status_t cs = bh_pkg_check_compat(&ar.manifest, &plat, &reasons);
            if (i == k) {
                tc_must(cs == BH_PKG_OK, "own arch compatible");
            } else {
                tc_must(cs == BH_PKG_ERR_COMPAT_ARCH, "other arch rejected");
                tc_must((reasons & BH_PKG_REASON_ARCH) != 0, "arch mismatch reason");
            }
        }
    }
    (void)arch_cases;

    /* Invalid platform arguments. */
    tc_must(bh_pkg_check_compat(NULL, &plat, &reasons) == BH_PKG_ERR_INVALID_ARGUMENT,
            "null manifest compat");
    tc_must(bh_pkg_check_compat(&res.manifest, NULL, &reasons) == BH_PKG_ERR_INVALID_ARGUMENT,
            "null platform compat");
    printf("compatibility matrix: PASSED\n");
}

static void check_parser_and_limits(const char *root) {
    /* SHA-256 adapter against the NIST vector for "abc". */
    uint8_t digest[32];
    static const uint8_t expected[32] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
        0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
        0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad,
    };
    tc_must(bh_pkg_sha256("abc", 3, digest) == 0, "sha256 rc");
    tc_must(memcmp(digest, expected, 32) == 0, "sha256 abc vector");
    static const uint8_t expected_empty[32] = {
        0xe3, 0xb0, 0xc4, 0x42, 0x98, 0xfc, 0x1c, 0x14,
        0x9a, 0xfb, 0xf4, 0xc8, 0x99, 0x6f, 0xb9, 0x24,
        0x27, 0xae, 0x41, 0xe4, 0x64, 0x9b, 0x93, 0x4c,
        0xa4, 0x95, 0x99, 0x1b, 0x78, 0x52, 0xb8, 0x55,
    };
    tc_must(bh_pkg_sha256(NULL, 0, digest) == 0, "sha256 empty rc");
    tc_must(memcmp(digest, expected_empty, 32) == 0, "sha256 empty vector");

    char mpath[512];
    tc_join(mpath, sizeof(mpath), root, "/valid/native_x86_64/manifest.json");
    size_t msize = 0;
    unsigned char *mbuf = tc_read_file(mpath, &msize);
    bh_pkg_manifest_t parsed;
    /* Root object, target object, assets array, asset object = depth 3. */
    tc_must(bh_pkg_manifest_parse(mbuf, msize, 3, &parsed) == BH_PKG_OK,
            "manifest parse within nesting");
    tc_must(bh_pkg_manifest_parse(mbuf, msize, 2, &parsed) ==
            BH_PKG_ERR_MANIFEST_NESTING, "manifest nesting limit");
    tc_must(bh_pkg_manifest_parse(mbuf, msize, 1, &parsed) ==
            BH_PKG_ERR_MANIFEST_NESTING, "manifest nesting limit 1");
    tc_must(bh_pkg_manifest_parse(NULL, msize, 3, &parsed) ==
            BH_PKG_ERR_INVALID_ARGUMENT, "manifest null data");
    tc_must(bh_pkg_manifest_parse(mbuf, 0, 3, &parsed) ==
            BH_PKG_ERR_MANIFEST_SYNTAX, "manifest zero len");
    tc_must(bh_pkg_manifest_parse(mbuf, msize, 0, &parsed) ==
            BH_PKG_ERR_INVALID_ARGUMENT, "manifest zero nesting");
    free(mbuf);

    /* Configurable limit tests on the valid native package. */
    char ppath[512];
    tc_join(ppath, sizeof(ppath), root, "/valid/native_x86_64/package.zip");
    size_t psize = 0;
    unsigned char *pbuf = tc_read_file(ppath, &psize);
    bh_pkg_limits_t lim;
    bh_pkg_result_t res;

    bh_pkg_limits_default(&lim);
    lim.max_manifest_size = 32;
    tc_must(run_validate(pbuf, psize, &lim, &res) == BH_PKG_ERR_LIMIT,
            "max manifest size limit");

    bh_pkg_limits_default(&lim);
    lim.max_nesting = 2;
    tc_must(run_validate(pbuf, psize, &lim, &res) == BH_PKG_ERR_MANIFEST_NESTING,
            "manifest nesting option");

    bh_pkg_limits_default(&lim);
    lim.max_entry_size = 8;
    tc_must(run_validate(pbuf, psize, &lim, &res) == BH_PKG_ERR_LIMIT,
            "max entry size limit");

    bh_pkg_limits_default(&lim);
    lim.max_entries = 1;
    tc_must(run_validate(pbuf, psize, &lim, &res) == BH_PKG_ERR_LIMIT,
            "max entries limit");

    bh_pkg_limits_default(&lim);
    lim.max_archive_size = 16;
    tc_must(run_validate(pbuf, psize, &lim, &res) == BH_PKG_ERR_LIMIT,
            "max archive size limit");

    bh_pkg_limits_default(&lim);
    lim.max_path_length = 2;
    tc_must(run_validate(pbuf, psize, &lim, &res) == BH_PKG_ERR_LIMIT,
            "max path length limit");

    bh_pkg_limits_default(&lim);
    lim.max_path_depth = 0;
    tc_must(run_validate(pbuf, psize, &lim, &res) == BH_PKG_ERR_INVALID_ARGUMENT,
            "invalid path depth limit");

    /* Small caller workspace buffers are bounded limits. */
    bh_pkg_workspace_t ws = default_ws();
    ws.manifest_buf_cap = 16;
    tc_must(bh_pkg_validate(pbuf, psize, NULL, &ws, &res) == BH_PKG_ERR_LIMIT,
            "small manifest workspace");
    ws = default_ws();
    ws.entry_buf_cap = 4;
    tc_must(bh_pkg_validate(pbuf, psize, NULL, &ws, &res) == BH_PKG_ERR_LIMIT,
            "small entry workspace");

    /* Argument validation. */
    ws = default_ws();
    tc_must(bh_pkg_validate(NULL, psize, NULL, &ws, &res) == BH_PKG_ERR_INVALID_ARGUMENT,
            "null package");
    tc_must(bh_pkg_validate(pbuf, 0, NULL, &ws, &res) == BH_PKG_ERR_INVALID_ARGUMENT,
            "zero package size");
    tc_must(bh_pkg_validate(pbuf, psize, NULL, NULL, &res) == BH_PKG_ERR_INVALID_ARGUMENT,
            "null workspace");
    tc_must(bh_pkg_validate(pbuf, psize, NULL, &ws, NULL) == BH_PKG_ERR_INVALID_ARGUMENT,
            "null result");
    ws.deflate_ws = NULL;
    tc_must(bh_pkg_validate(pbuf, psize, NULL, &ws, &res) == BH_PKG_ERR_INVALID_ARGUMENT,
            "null deflate workspace");
    ws = default_ws();
    ws.zip_entry_cap = 1;
    tc_must(bh_pkg_validate(pbuf, psize, NULL, &ws, &res) == BH_PKG_ERR_LIMIT,
            "small zip entry array");
    free(pbuf);
    printf("parser, SHA-256 and limit checks: PASSED\n");
}

static unsigned long rng_state = 0x5EED1234ul;
static unsigned long rng_next(void) {
    rng_state = rng_state * 1664525ul + 1013904223ul;
    return (rng_state >> 8) & 0xFFFFFFFFul;
}

static void check_fuzz_100k(const char *root) {
    char ppath[512], mpath[512];
    tc_join(ppath, sizeof(ppath), root, "/valid/native_x86_64/package.zip");
    tc_join(mpath, sizeof(mpath), root, "/valid/native_x86_64/manifest.json");
    size_t seed_size = 0;
    unsigned char *seed = tc_read_file(ppath, &seed_size);
    size_t m_seed_size = 0;
    unsigned char *mseed = tc_read_file(mpath, &m_seed_size);

    static unsigned char work[8192];
    static unsigned char mwork[1024];
    bh_pkg_workspace_t ws = default_ws();
    bh_pkg_result_t res;
    bh_pkg_manifest_t parsed;

    const unsigned long pkg_iters = 50000;
    const unsigned long man_iters = 50000;

    size_t pseed = seed_size;
    if (pseed > sizeof(work)) pseed = sizeof(work);
    memcpy(work, seed, pseed);

    for (unsigned long it = 0; it < pkg_iters; it++) {
        size_t len = pseed;
        unsigned mutations = 1u + (unsigned)(rng_next() % 8u);
        for (unsigned m = 0; m < mutations; m++) {
            unsigned mode = (unsigned)(rng_next() % 4u);
            if (mode == 0 && len > 0) {
                work[rng_next() % len] ^= (unsigned char)(rng_next() & 0xFFu);
            } else if (mode == 1 && len > 1) {
                len = 1u + (size_t)(rng_next() % (unsigned long)(len - 1u));
            } else if (mode == 2 && len > 0) {
                work[rng_next() % len] = (unsigned char)(rng_next() & 0xFFu);
            } else if (mode == 3 && len < sizeof(work)) {
                work[len++] = (unsigned char)(rng_next() & 0xFFu);
            }
        }
        (void)bh_pkg_validate(work, len, NULL, &ws, &res);
        if ((it & 0x1FFFu) == 0x1FFFu) {
            memcpy(work, seed, pseed);
        }
    }

    size_t mseed_cap = m_seed_size;
    if (mseed_cap + 64 > sizeof(mwork)) mseed_cap = sizeof(mwork) - 64;
    for (unsigned long it = 0; it < man_iters; it++) {
        size_t len;
        if ((it & 3u) == 0) {
            /* Random bytes. */
            len = 1u + (size_t)(rng_next() % (sizeof(mwork) - 1u));
            for (size_t k = 0; k < len; k++) {
                mwork[k] = (unsigned char)(rng_next() & 0xFFu);
            }
        } else {
            /* Mutated valid manifest. */
            memcpy(mwork, mseed, mseed_cap);
            len = mseed_cap;
            unsigned mutations = 1u + (unsigned)(rng_next() % 6u);
            for (unsigned m = 0; m < mutations; m++) {
                unsigned mode = (unsigned)(rng_next() % 4u);
                if (mode == 0 && len > 0) {
                    mwork[rng_next() % len] ^= (unsigned char)(1u << (rng_next() % 8u));
                } else if (mode == 1 && len > 1) {
                    len = 1u + (size_t)(rng_next() % (unsigned long)(len - 1u));
                } else if (mode == 2 && len > 0) {
                    mwork[rng_next() % len] = (unsigned char)(rng_next() & 0x7Fu);
                } else if (mode == 3 && len < mseed_cap + 48 && len < sizeof(mwork)) {
                    static const char alphabet[] = "{}[],:\"\\0123456789 ";
                    mwork[len++] = (unsigned char)alphabet[rng_next() % (sizeof(alphabet) - 1u)];
                }
            }
        }
        uint32_t depth = 1u + (uint32_t)(rng_next() % 16u);
        (void)bh_pkg_manifest_parse(mwork, len, depth, &parsed);
    }

    printf("malformed fuzz iterations: %lu package + %lu manifest = %lu PASSED\n",
           pkg_iters, man_iters, pkg_iters + man_iters);
    free(seed);
    free(mseed);
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <fixture-dir>\n", argv[0]);
        return 2;
    }
    char vpath[512];
    tc_join(vpath, sizeof(vpath), argv[1], "/valid_cases.txt");
    size_t vsize = 0;
    unsigned char *vlist = tc_read_file(vpath, &vsize);
    char *s = (char *)vlist;
    size_t pos = 0;
    int valid_cases = 0;
    while (pos < vsize) {
        size_t end = pos;
        while (end < vsize && s[end] != '\n') end++;
        if (end == pos) break;
        s[end] = '\0';
        check_valid_case(argv[1], s + pos);
        valid_cases++;
        pos = end + 1;
    }
    printf("valid package fixture cases: %d PASSED\n", valid_cases);
    free(vlist);

    check_invalid_cases(argv[1]);
    check_compatibility(argv[1]);
    check_parser_and_limits(argv[1]);
    check_fuzz_100k(argv[1]);
    return 0;
}
