#ifndef BHARAT_MM_PROT_DOMAIN_H
#define BHARAT_MM_PROT_DOMAIN_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include "kernel/status.h"

struct mem_account; /* mm/mem_account.h */

typedef enum {
    PROT_MODE_NONE,
    PROT_MODE_MMU_FULL,
    PROT_MODE_MMU_LITE,
    PROT_MODE_MPU_ONLY,
    PROT_MODE_MIXED
} prot_mode_t;

struct prot_domain;
typedef struct prot_domain prot_domain_t;

typedef struct prot_domain_ops {
    int (*create)(prot_domain_t** out_domain);
    void (*destroy)(prot_domain_t* domain);
    int (*activate)(prot_domain_t* domain);
    int (*deactivate)(prot_domain_t* domain); /* NULL if the CPU cannot keep a domain loaded */
    int (*map_region)(prot_domain_t* domain, uintptr_t vaddr, uintptr_t paddr, size_t size, uint32_t flags);
    int (*unmap_region)(prot_domain_t* domain, uintptr_t vaddr, size_t size);
    int (*protect_region)(prot_domain_t* domain, uintptr_t vaddr, size_t size, uint32_t flags);
    int (*query_region)(prot_domain_t* domain, uintptr_t vaddr, uintptr_t* paddr, uint32_t* flags);
} prot_domain_ops_t;

struct prot_domain {
    prot_mode_t mode;
    const prot_domain_ops_t* ops;
    void* backend_state;
    struct mem_account* account; /* pays for the page tables; NULL for the kernel */
    uint32_t table_pages;   /* page tables that belong to the domain */
};

// Global Initialization
void prot_domain_init(void);

// Core API
int prot_domain_create(prot_domain_t** out_domain);
/* From now on the account pays for the page tables, also for those that exist already.
 * Whoever owns the domain keeps the account until the domain is destroyed. */
kstatus_t prot_domain_set_account(prot_domain_t* domain, struct mem_account* account);
void prot_domain_destroy(prot_domain_t* domain);
int prot_domain_activate(prot_domain_t* domain);
/* This CPU stops using the domain, which another CPU may then change or destroy. */
int prot_domain_deactivate(prot_domain_t* domain);
int prot_domain_map_region(prot_domain_t* domain, uintptr_t vaddr, uintptr_t paddr, size_t size, uint32_t flags);
int prot_domain_unmap_region(prot_domain_t* domain, uintptr_t vaddr, size_t size);
/* With region protection, unmap and protect return K_OK only when no CPU can use the old
 * rights any more. With page tables, the caller flushes the TLB of the other CPUs. */
int prot_domain_protect_region(prot_domain_t* domain, uintptr_t vaddr, size_t size, uint32_t flags);
int prot_domain_query_region(prot_domain_t* domain, uintptr_t vaddr, uintptr_t* paddr, uint32_t* flags);

/* Whether the protection regions of this hardware must have the length of a power of two and
 * begin at a multiple of it. One of any other range then needs several of the few regions. */
bool prot_domain_needs_powers_of_two(void);

/* Called on a CPU that another one asked to load the regions of its domain again. */
void prot_domain_serve_reload(void);

// Return the actively selected prototype domain backend (used for boot verification)
prot_domain_ops_t* prot_domain_get_active_backend(void);

#endif // BHARAT_MM_PROT_DOMAIN_H
