#include "process/executable_image.h"

#include "lib/base/string.h"
#include "mm/memory_object.h"
#include "process/user_image_loader.h"
#include "slab.h"

kstatus_t executable_image_create(mem_account_t *account, bh_personality_kind_t personality,
                                  const address_space_t *aspace, const void *bytes, size_t size,
                                  uint64_t memory, const char *name, executable_image_t **out) {
    kstatus_t status = bh_user_image_check(personality, aspace, bytes, size);
    if (status != K_OK) return status == K_ERR_UNSUPPORTED ? K_ERR_INVALID_ARG : status;
    status = mem_account_charge(account, sizeof(executable_image_t));
    if (status != K_OK) return status;
    executable_image_t *image = kmalloc(sizeof(*image));
    if (!image) {
        mem_account_uncharge(account, sizeof(*image));
        return K_ERR_NO_MEMORY;
    }
    *image = (executable_image_t){.references = 1U, .personality = personality, .bytes = bytes,
                                  .size = size, .memory = memory,
                                  .account = mem_account_get(account)};
    strncpy(image->name, name, sizeof(image->name) - 1U);
    *out = image;
    return K_OK;
}

void executable_image_acquire(uint64_t image) {
    executable_image_t *self = (executable_image_t *)(uintptr_t)image;
    (void)__atomic_fetch_add(&self->references, 1U, __ATOMIC_RELAXED);
}

void executable_image_release(uint64_t image) {
    executable_image_t *self = (executable_image_t *)(uintptr_t)image;
    if (__atomic_sub_fetch(&self->references, 1U, __ATOMIC_ACQ_REL) != 0U) return;
    mem_account_t *account = self->account;
    if (self->memory != 0U) bh_memory_object_release(self->memory);
    kfree(self);
    mem_account_uncharge(account, sizeof(*self));
    mem_account_put(account);
}
