/* SPDX-License-Identifier: MIT */
/*
 * Bharat-OS native application package inspection and validation library.
 *
 * Draft manifest format v1 ("bharat.pkg/v1"): one ZIP archive with a root
 * manifest.json. This library only inspects and validates packages. It never
 * executes code, never extracts files into a directory, never installs an
 * application, and never grants permissions.
 *
 * Manifest permission entries are requests only. There is no signature
 * verification or trusted publisher policy in this milestone, so every
 * package is reported as unsigned (signature ABSENT) and UNTRUSTED.
 */
#ifndef BHARAT_PKG_H
#define BHARAT_PKG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "zip.h"
#include "deflate.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef BH_PKG_ENABLE
#define BH_PKG_ENABLE 1
#endif

/* Manifest format and parser limits. */
#ifndef BH_PKG_SCHEMA_VERSION
#define BH_PKG_SCHEMA_VERSION 1u
#endif
#ifndef BH_PKG_DEFAULT_MAX_MANIFEST_SIZE
#define BH_PKG_DEFAULT_MAX_MANIFEST_SIZE (64u * 1024u)
#endif
#ifndef BH_PKG_DEFAULT_MAX_NESTING
#define BH_PKG_DEFAULT_MAX_NESTING 16u
#endif
#ifndef BH_PKG_DEFAULT_MAX_PATH_LENGTH
#define BH_PKG_DEFAULT_MAX_PATH_LENGTH 255u
#endif
#ifndef BH_PKG_DEFAULT_MAX_PATH_DEPTH
#define BH_PKG_DEFAULT_MAX_PATH_DEPTH 16u
#endif

/* Fixed manifest capacity bounds (bounded, no heap allocation inside). */
#define BH_PKG_ID_MAX 128u
#define BH_PKG_NAME_MAX 128u
#define BH_PKG_VERSION_MAX 48u
#define BH_PKG_PUBLISHER_MAX 128u
#define BH_PKG_PATH_MAX 256u
#define BH_PKG_MAX_ASSETS 64u
#define BH_PKG_MAX_DEPENDENCIES 32u
#define BH_PKG_SHA256_BYTES 32u
#define BH_PKG_SHA256_HEX 64u
#define BH_PKG_MANIFEST_NAME "manifest.json"
#define BH_PKG_MANIFEST_NAME_LEN 13u

typedef enum {
    BH_PKG_OK = 0,
    BH_PKG_ERR_INVALID_ARGUMENT = -1,
    BH_PKG_ERR_LIMIT = -2,
    BH_PKG_ERR_ZIP = -3,
    BH_PKG_ERR_CONTENT = -4,
    BH_PKG_ERR_MANIFEST_MISSING = -5,
    BH_PKG_ERR_MANIFEST_ENCODING = -6,
    BH_PKG_ERR_MANIFEST_SYNTAX = -7,
    BH_PKG_ERR_MANIFEST_DUPLICATE_KEY = -8,
    BH_PKG_ERR_MANIFEST_NESTING = -9,
    BH_PKG_ERR_MANIFEST_SCHEMA = -10,
    BH_PKG_ERR_MANIFEST_FIELD = -11,
    BH_PKG_ERR_DUPLICATE_IDENTITY = -12,
    BH_PKG_ERR_ENTRY_MISSING = -13,
    BH_PKG_ERR_RESOURCE_MISSING = -14,
    BH_PKG_ERR_PATH_CONFLICT = -15,
    BH_PKG_ERR_UNDECLARED_CONTENT = -16,
    BH_PKG_ERR_DIGEST_FORMAT = -17,
    BH_PKG_ERR_DIGEST_MISMATCH = -18,
    BH_PKG_ERR_SIZE_MISMATCH = -19,
    BH_PKG_ERR_UNSUPPORTED_ENTRY = -20,
    BH_PKG_ERR_PERMISSION = -21,
    BH_PKG_ERR_COMPAT_ARCH = -22,
    BH_PKG_ERR_COMPAT_PERSONALITY = -23,
    BH_PKG_ERR_COMPAT_MEMORY_PROFILE = -24,
    BH_PKG_ERR_COMPAT_MEMORY_SIZE = -25,
    BH_PKG_ERR_COMPAT_CAPABILITY = -26,
    BH_PKG_ERR_COMPAT_OS_VERSION = -27,
    BH_PKG_ERR_COMPAT_ABI_VERSION = -28
} bh_pkg_status_t;

typedef enum {
    BH_PKG_ARCH_UNKNOWN = 0,
    BH_PKG_ARCH_X86_64 = 1,
    BH_PKG_ARCH_ARM64 = 2,
    BH_PKG_ARCH_RISCV64 = 3,
    BH_PKG_ARCH_ARM32 = 4,
    BH_PKG_ARCH_RISCV32 = 5,
    BH_PKG_ARCH_COUNT = 6
} bh_pkg_arch_t;

typedef enum {
    BH_PKG_PERSONALITY_NATIVE = 0,
    BH_PKG_PERSONALITY_LINUX = 1,
    BH_PKG_PERSONALITY_ANDROID = 2,
    BH_PKG_PERSONALITY_COUNT = 3
} bh_pkg_personality_t;

typedef enum {
    BH_PKG_MEM_ANY = 0,
    BH_PKG_MEM_MPU_ONLY = 1,
    BH_PKG_MEM_MMU_LITE = 2,
    BH_PKG_MEM_MMU_FULL = 3
} bh_pkg_memory_profile_t;

/* Permission requests. These names map to existing Bharat-OS capability
   concepts, but a manifest entry is only a request and grants nothing. */
typedef enum {
    BH_PKG_PERM_NETWORK = 0,
    BH_PKG_PERM_STORAGE = 1,
    BH_PKG_PERM_DISPLAY = 2,
    BH_PKG_PERM_SENSORS = 3,
    BH_PKG_PERM_MMU = 4,
    BH_PKG_PERM_CAN = 5,
    BH_PKG_PERM_ACTUATOR = 6,
    BH_PKG_PERM_POWER = 7,
    BH_PKG_PERM_ACCELERATOR = 8,
    BH_PKG_PERM_CRYPTO = 9,
    BH_PKG_PERM_IPC = 10,
    BH_PKG_PERM_HMEM = 11,
    BH_PKG_PERM_PROCESS_MANAGE = 12,
    BH_PKG_PERM_FAULT_DOMAIN_MANAGE = 13,
    BH_PKG_PERM_COUNT = 14
} bh_pkg_permission_t;

/* Required OS/API capabilities (draft v1 closed set). */
typedef enum {
    BH_PKG_CAP_CONSOLE_WRITE = 0,
    BH_PKG_CAP_IPC_CALL = 1,
    BH_PKG_CAP_TIME_MONOTONIC = 2,
    BH_PKG_CAP_VM_MAP = 3,
    BH_PKG_CAP_CRYPTO_SHA256 = 4,
    BH_PKG_CAP_STORAGE_READ = 5,
    BH_PKG_CAP_DISPLAY_PRESENT = 6,
    BH_PKG_CAP_HMEM_ALLOC = 7,
    BH_PKG_CAP_COUNT = 8
} bh_pkg_capability_t;

#define BH_PKG_PERM_BIT(p) (1u << (unsigned)(p))
#define BH_PKG_CAP_BIT(c) (1u << (unsigned)(c))
#define BH_PKG_PERSONALITY_BIT(p) (1u << (unsigned)(p))
#define BH_PKG_ALL_PERMISSIONS ((1u << BH_PKG_PERM_COUNT) - 1u)
#define BH_PKG_ALL_CAPABILITIES ((1u << BH_PKG_CAP_COUNT) - 1u)
#define BH_PKG_ALL_PERSONALITIES ((1u << BH_PKG_PERSONALITY_COUNT) - 1u)

/* Explicit incompatibility reason bits reported by bh_pkg_check_compat(). */
#define BH_PKG_REASON_ARCH (1u << 0)
#define BH_PKG_REASON_PERSONALITY (1u << 1)
#define BH_PKG_REASON_MEMORY_PROFILE (1u << 2)
#define BH_PKG_REASON_MEMORY_BYTES (1u << 3)
#define BH_PKG_REASON_CAPABILITY (1u << 4)
#define BH_PKG_REASON_PERMISSION (1u << 5)
#define BH_PKG_REASON_OS_VERSION (1u << 6)
#define BH_PKG_REASON_ABI_VERSION (1u << 7)

typedef enum {
    BH_PKG_SIGNATURE_ABSENT = 0,
    BH_PKG_SIGNATURE_UNVERIFIED = 1
} bh_pkg_signature_status_t;

typedef enum {
    BH_PKG_TRUST_UNTRUSTED = 0
} bh_pkg_trust_status_t;

typedef enum {
    BH_PKG_INTEGRITY_NONE = 0,
    BH_PKG_INTEGRITY_VERIFIED = 1,
    BH_PKG_INTEGRITY_FAILED = 2
} bh_pkg_integrity_status_t;

typedef struct {
    char path[BH_PKG_PATH_MAX];
    uint8_t sha256[BH_PKG_SHA256_BYTES];
    uint64_t size_bytes;
    uint8_t has_size;
    uint8_t reserved[7];
} bh_pkg_asset_t;

typedef struct {
    char id[BH_PKG_ID_MAX];
    char version[BH_PKG_VERSION_MAX];
    uint8_t has_version;
    uint8_t reserved[3];
} bh_pkg_dependency_t;

typedef struct {
    char id[BH_PKG_ID_MAX];
    char name[BH_PKG_NAME_MAX];
    char version[BH_PKG_VERSION_MAX];
    char publisher[BH_PKG_PUBLISHER_MAX];
    char entry_point[BH_PKG_PATH_MAX];
    uint8_t entry_sha256[BH_PKG_SHA256_BYTES];
    bh_pkg_arch_t arch;
    bh_pkg_personality_t personality;
    char min_os_version[BH_PKG_VERSION_MAX];
    uint32_t min_abi_version;
    bool has_min_abi_version;
    uint8_t reserved0[3];
    bh_pkg_asset_t assets[BH_PKG_MAX_ASSETS];
    uint32_t asset_count;
    bh_pkg_dependency_t dependencies[BH_PKG_MAX_DEPENDENCIES];
    uint32_t dependency_count;
    uint32_t permission_mask;
    bh_pkg_memory_profile_t memory_profile;
    uint64_t memory_bytes;
    uint32_t capability_mask;
} bh_pkg_manifest_t;

typedef struct {
    uint64_t max_archive_size;
    uint32_t max_entries;
    uint64_t max_entry_size;
    uint64_t max_total_uncompressed;
    uint64_t max_work;
    uint32_t max_manifest_size;
    uint32_t max_nesting;
    uint32_t max_path_length;
    uint32_t max_path_depth;
} bh_pkg_limits_t;

/* Caller-owned working memory. The library performs no heap allocation. */
typedef struct {
    bh_zip_entry_t *zip_entries;
    uint32_t zip_entry_cap;
    char *zip_name_buf;
    size_t zip_name_buf_cap;
    uint8_t *manifest_buf;
    size_t manifest_buf_cap;
    uint8_t *entry_buf;
    size_t entry_buf_cap;
    bh_deflate_workspace_t *deflate_ws;
} bh_pkg_workspace_t;

typedef struct {
    uint8_t arch;
    uint32_t personality_mask;
    uint8_t memory_profile;
    uint8_t reserved0[3];
    uint64_t memory_bytes;
    uint32_t capability_mask;
    uint32_t allowed_permission_mask;
    uint32_t os_version_major;
    uint32_t os_version_minor;
    uint32_t os_version_patch;
    uint32_t abi_version;
} bh_pkg_platform_t;

typedef struct {
    bh_pkg_status_t status;
    bh_pkg_integrity_status_t integrity_status;
    bh_pkg_signature_status_t signature_status;
    bh_pkg_trust_status_t trust_status;
    uint32_t zip_entry_count;
    uint32_t declared_file_count;
    uint32_t verified_file_count;
    bh_pkg_manifest_t manifest;
    char detail[96];
} bh_pkg_result_t;

/* Fill a limits structure with deterministic defaults. */
void bh_pkg_limits_default(bh_pkg_limits_t *out);

/* Fill a platform description with permissive defaults for one target. */
void bh_pkg_platform_default(bh_pkg_platform_t *out, bh_pkg_arch_t arch);

/* Parse and validate only a manifest document. */
bh_pkg_status_t bh_pkg_manifest_parse(const uint8_t *data, size_t data_len,
                                      uint32_t max_nesting,
                                      bh_pkg_manifest_t *out);

/* Validate one complete package held in memory. Never extracts or executes. */
bh_pkg_status_t bh_pkg_validate(const void *data, size_t data_size,
                                const bh_pkg_limits_t *limits,
                                const bh_pkg_workspace_t *ws,
                                bh_pkg_result_t *out);

/* Evaluate platform compatibility of a parsed manifest. */
bh_pkg_status_t bh_pkg_check_compat(const bh_pkg_manifest_t *manifest,
                                    const bh_pkg_platform_t *platform,
                                    uint32_t *out_reason_bits);

/* Small SHA-256 helper (reuses the vendored audited TF-PSA-Crypto code). */
int bh_pkg_sha256(const void *data, size_t len, uint8_t out[BH_PKG_SHA256_BYTES]);

const char *bh_pkg_status_string(bh_pkg_status_t status);
const char *bh_pkg_arch_name(bh_pkg_arch_t arch);
const char *bh_pkg_personality_name(bh_pkg_personality_t personality);
const char *bh_pkg_memory_profile_name(bh_pkg_memory_profile_t profile);
const char *bh_pkg_permission_name(unsigned index);
int bh_pkg_permission_from_name(const char *name, size_t len);
const char *bh_pkg_capability_name(unsigned index);
int bh_pkg_capability_from_name(const char *name, size_t len);
int bh_pkg_arch_from_name(const char *name, size_t len);
int bh_pkg_personality_from_name(const char *name, size_t len);
int bh_pkg_memory_profile_from_name(const char *name, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_PKG_H */
