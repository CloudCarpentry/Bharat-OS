#ifndef BHARAT_MM_MEM_ACCOUNT_H
#define BHARAT_MM_MEM_ACCOUNT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kernel/status.h"
#include "slab.h"

/* Kernel objects that come from a table of a fixed size, which all programs share */
typedef enum {
    MEM_ACCOUNT_ENDPOINTS, /* that the program created */
    MEM_ACCOUNT_PROCESSES, /* that the program started, until they are reaped */
    MEM_ACCOUNT_THREADS,   /* of the program itself */
    MEM_ACCOUNT_OBJECT_KINDS
} mem_account_object_t;

#define MEM_ACCOUNT_NO_LIMIT UINT32_MAX

/*
 * The memory that one program uses, and the most that it may use. Whoever allocates memory
 * on behalf of a program charges it first, and gives the charge back after freeing it.
 * Kernel objects from the shared tables are counted in the same way.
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
    size_t most; /* that it ever used */
    uint32_t refs;
    uint32_t object_limit[MEM_ACCOUNT_OBJECT_KINDS];
    uint32_t objects[MEM_ACCOUNT_OBJECT_KINDS];
} mem_account_t;

/* For a program whose creator sets no limit: a part of the memory that programs can use. */
size_t mem_account_default_limit(void);

/* With one reference and no limit on objects, or NULL if there is no memory */
static inline mem_account_t *mem_account_create(size_t limit) {
    mem_account_t *account = (mem_account_t *)kmalloc(sizeof(*account));
    if (account) {
        account->limit = limit;
        account->used = 0U;
        account->most = 0U;
        account->refs = 1U;
        for (uint32_t kind = 0U; kind < MEM_ACCOUNT_OBJECT_KINDS; ++kind) {
            account->object_limit[kind] = MEM_ACCOUNT_NO_LIMIT;
            account->objects[kind] = 0U;
        }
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
    size_t most = __atomic_load_n(&account->most, __ATOMIC_RELAXED);
    while (used + bytes > most &&
           !__atomic_compare_exchange_n(&account->most, &most, used + bytes, true,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
    return K_OK;
}

static inline void mem_account_uncharge(mem_account_t *account, size_t bytes) {
    if (account) (void)__atomic_fetch_sub(&account->used, bytes, __ATOMIC_RELAXED);
}

/* Counts one more object of this kind, unless the program has as many as it may have. */
static inline kstatus_t mem_account_take_object(mem_account_t *account,
                                                mem_account_object_t kind) {
    if (!account) return K_OK;
    uint32_t count = __atomic_load_n(&account->objects[kind], __ATOMIC_RELAXED);
    do {
        if (count >= __atomic_load_n(&account->object_limit[kind], __ATOMIC_RELAXED))
            return K_ERR_QUOTA_EXCEEDED;
    } while (!__atomic_compare_exchange_n(&account->objects[kind], &count, count + 1U, true,
                                          __ATOMIC_RELAXED, __ATOMIC_RELAXED));
    return K_OK;
}

static inline void mem_account_give_object(mem_account_t *account, mem_account_object_t kind) {
    if (account) (void)__atomic_fetch_sub(&account->objects[kind], 1U, __ATOMIC_RELAXED);
}

#endif
