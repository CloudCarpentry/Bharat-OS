#ifndef BHARAT_USER_IMAGE_LOADER_H
#define BHARAT_USER_IMAGE_LOADER_H

#include <stdint.h>
#include <stddef.h>
#include "kernel/status.h"
#include "sched/sched.h"
#include "mm/aspace.h"
#include "personality_ops.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BH_IMAGE_BACKING_RAM_COPIED = 0,
    BH_IMAGE_BACKING_FLASH_XIP  = 1,
} bh_image_backing_t;

typedef struct {
    const void *bytes;
    size_t size;
    uint64_t image_id;
    uint64_t flags;
    const char *name;
    const personality_arguments_t *arguments; /* or NULL: only its name */
    bh_image_backing_t backing;
    uintptr_t flash_base;
    size_t flash_size;
} bh_user_image_t;

#define BH_USER_IMAGE_BOOTSTRAP_AUTHORITY (1ULL << 0)
/* Together with the above: the program may also use the watchdog */
#define BH_USER_IMAGE_WATCHDOG_AUTHORITY (1ULL << 1)
/* Writes each step to the console. For the first program only: the serial port is slow. */
#define BH_USER_IMAGE_REPORT_STAGES (1ULL << 2)
/* For a program that runs and gets other memory. It has its capabilities already, so it gets no
 * startup information, and a failure is told to the program and not to the console. */
#define BH_USER_IMAGE_REPLACES (1ULL << 3)
/* Trusted immutable Flash/XIP backing verified by kernel/board authority. */
#define BH_USER_IMAGE_XIP_TRUSTED (1ULL << 4)

typedef struct {
    uintptr_t entry_point;
    uintptr_t user_stack_top;
    uintptr_t startup_va;
    address_space_t *aspace;
    uint32_t self_process_cap;
    uintptr_t brk_start; /* behind the image; 0 for native programs */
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

/* Whether this is a program for this CPU and this personality that fits into aspace. It does
 * not need to be loaded for that, and can still need more memory than there is. */
kstatus_t bh_user_image_check(bh_personality_kind_t personality, const address_space_t *aspace,
                              const void *bytes, size_t size);

#ifdef __cplusplus
}
#endif

#endif // BHARAT_USER_IMAGE_LOADER_H
