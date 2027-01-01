#ifndef BHARAT_FS_DIAG_H
#define BHARAT_FS_DIAG_H

#include <stdint.h>

/*
 * Internal filesystem service diagnostics.
 *
 * Counters are kept per translation unit so that individual filesystem
 * components can be compiled and tested without a mandatory diagnostics
 * object file. The trusted service can query its own counters.
 */
typedef struct fs_diag_counters {
    uint32_t ownership_violations;
    uint32_t resource_exhaustion;
    uint32_t invalid_paths;
    uint32_t stale_references;
    uint32_t allocation_failures;
    uint32_t io_validation_failures;
} fs_diag_counters_t;

static inline fs_diag_counters_t *fs_diag_state(void) {
    static fs_diag_counters_t s_counters;
    return &s_counters;
}

static inline void fs_diag_ownership_violation(void) {
    fs_diag_state()->ownership_violations++;
}

static inline void fs_diag_resource_exhaustion(void) {
    fs_diag_state()->resource_exhaustion++;
}

static inline void fs_diag_invalid_path(void) {
    fs_diag_state()->invalid_paths++;
}

static inline void fs_diag_stale_reference(void) {
    fs_diag_state()->stale_references++;
}

static inline void fs_diag_allocation_failure(void) {
    fs_diag_state()->allocation_failures++;
}

static inline void fs_diag_io_validation_failure(void) {
    fs_diag_state()->io_validation_failures++;
}

static inline const fs_diag_counters_t *fs_diag_get(void) {
    return fs_diag_state();
}

static inline void fs_diag_reset(void) {
    fs_diag_counters_t *c = fs_diag_state();
    c->ownership_violations = 0u;
    c->resource_exhaustion = 0u;
    c->invalid_paths = 0u;
    c->stale_references = 0u;
    c->allocation_failures = 0u;
    c->io_validation_failures = 0u;
}

#endif /* BHARAT_FS_DIAG_H */
