#ifndef BHARAT_USER_IMAGE_LOADER_H
#define BHARAT_USER_IMAGE_LOADER_H

#include <stdint.h>
#include <stddef.h>
#include "kernel/status.h"
#include "sched/sched.h"
#include "mm/aspace.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const void *bytes;
    size_t size;
    uint64_t image_id;
    uint64_t flags;
    const char *name;
} bh_user_image_t;

#define BH_USER_IMAGE_BOOTSTRAP_AUTHORITY (1ULL << 0)
/* Together with the above: the program may also use the watchdog */
#define BH_USER_IMAGE_WATCHDOG_AUTHORITY (1ULL << 1)
/* Writes each step to the console. For the first program only: the serial port is slow. */
#define BH_USER_IMAGE_REPORT_STAGES (1ULL << 2)

typedef struct {
    uintptr_t entry_point;
    uintptr_t user_stack_top;
    uintptr_t startup_va;
    address_space_t *aspace;
    uint32_t self_process_cap;
} bh_user_image_result_t;

/**
 * Loads an executable image into the provided process.
 *
 * @param process The process to load the image into. Must have a valid address space.
 * @param aspace The address space to use. Usually process->addr_space.
 * @param image The image (e.g. ELF) to load.
 * @param out Pointer to store the result, including entry point and stack top.
 * @return K_OK on success, or a relevant error code.
 */
kstatus_t bh_user_image_load(
    bh_process_t *process,
    address_space_t *aspace,
    const bh_user_image_t *image,
    bh_user_image_result_t *out);

#ifdef __cplusplus
}
#endif

#endif // BHARAT_USER_IMAGE_LOADER_H
