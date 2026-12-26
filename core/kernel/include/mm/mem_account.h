#ifndef BHARAT_MM_MEM_ACCOUNT_H
#define BHARAT_MM_MEM_ACCOUNT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kernel/status.h"
#include "slab.h"

/*
 * The memory that one program uses, and the most that it may use. Whoever allocates memory
 * on behalf of a program charges it first, and gives the charge back after freeing it.
 *
 * Everything that holds a charge also holds a reference, because shared memory can outlive
 * the program that created it. Like the reference count of a page, the numbers are changed
 * by any CPU: the last capability to shared memory can go away anywhere.
 *
 * No account (NULL) means the kernel's own memory, which has no limit.
 */
typedef struct mem_account {
    size_t limit;
    size_t used;
    uint32_t refs;
} mem_account_t;

/* For a program whose creator sets no limit: a part of the memory that programs can use. */
size_t mem_account_default_limit(void);

/* With one reference, or NULL if there is no memory */
static inline mem_account_t *mem_account_create(size_t limit) {
    mem_account_t *account = (mem_account_t *)kmalloc(sizeof(*account));
    if (account) {
        account->limit = limit;
        account->used = 0U;
        account->refs = 1U;
    }
    return account;
}

static inline void mem_account_put(mem_account_t *account) {
    if (account && __atomic_fetch_sub(&account->refs, 1U, __ATOMIC_ACQ_REL) == 1U) {
        kfree(account);
    }
}

static inline mem_account_t *mem_account_get(mem_account_t *account) {
    if (account) (void)__atomic_fetch_add(&account->refs, 1U, __ATOMIC_RELAXED);
    return account;
}

/* Takes all of it or, above the limit, nothing. */
static inline kstatus_t mem_account_charge(mem_account_t *account, size_t bytes) {
    if (!account) return K_OK;
    size_t used = __atomic_load_n(&account->used, __ATOMIC_RELAXED);
    do {
        const size_t limit = __atomic_load_n(&account->limit, __ATOMIC_RELAXED);
        if (used > limit || bytes > limit - used) return K_ERR_QUOTA_EXCEEDED;
    } while (!__atomic_compare_exchange_n(&account->used, &used, used + bytes, true,
                                          __ATOMIC_RELAXED, __ATOMIC_RELAXED));
    return K_OK;
}

static inline void mem_account_uncharge(mem_account_t *account, size_t bytes) {
    if (account) (void)__atomic_fetch_sub(&account->used, bytes, __ATOMIC_RELAXED);
}

#endif
