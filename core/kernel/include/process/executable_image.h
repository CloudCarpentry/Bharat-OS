#ifndef BHARAT_PROCESS_EXECUTABLE_IMAGE_H
#define BHARAT_PROCESS_EXECUTABLE_IMAGE_H

#include <stddef.h>
#include <stdint.h>

#include "kernel/status.h"
#include "mm/mem_account.h"
#include "sched/sched.h"

#define EXECUTABLE_NAME_BYTES 32U

/*
 * A checked program that nobody can change. Capabilities of the type CAP_TYPE_EXECUTABLE stand
 * for it, and it exists as long as one of them, or whoever took a reference. Any CPU may read it.
 */
typedef struct executable_image {
    uint32_t references;
    bh_personality_kind_t personality; /* whose system calls it makes */
    const uint8_t *bytes;
    size_t size;
    uint64_t memory;        /* its own, or 0 for a module of the boot image */
    mem_account_t *account; /* pays for all of it */
    char name[EXECUTABLE_NAME_BYTES];
} executable_image_t;

/* With one reference. memory: from bh_memory_object_alloc(), whose reference the image takes over
 * unless this fails; or 0 if bytes stay forever. aspace: of a program like those that the image
 * will make. */
kstatus_t executable_image_create(mem_account_t *account, bh_personality_kind_t personality,
                                  const address_space_t *aspace, const void *bytes, size_t size,
                                  uint64_t memory, const char *name, executable_image_t **out);
/* One reference more and one less. image is the object_ref of a capability. */
void executable_image_acquire(uint64_t image);
void executable_image_release(uint64_t image);

#endif
