/*
 * DMA buffers and I/O virtual addresses against a model of an IOMMU, with the real dma.c,
 * iova.c and accel_iova.c.
 *
 * The model keeps its translations in a table and stands for what a device can reach. It shows
 * what the kernel does with the answers of a backend. It is not evidence for any hardware.
 */
#undef NDEBUG
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "capability.h"
#include "capability/cap_access.h"
#include "hal/hal_dma.h"
#include "hal/iommu.h"
#include "kernel/status.h"
#include "mm.h"
#include "mm/accel_mem.h"
#include "mm/dma.h"
#include "sched/sched.h"

#define BASE 0x100000U
#define PAGES(n) ((uint64_t)(n) * PAGE_SIZE)
#define MODEL_PAGES 4096U

/* ---- The model: the physical page behind each page of [0, MODEL_PAGES) ---- */
static uint64_t g_table[MODEL_PAGES];
static uint32_t g_maps, g_unmaps, g_syncs_while_mapped, g_hal_unmaps, g_pages_freed;
static int g_map_error;           /* fail after the first page has been mapped */
static int g_unmap_error;         /* refuse: the translation stays */
static int g_invalidate_error;    /* the translation is gone, but the device may still use it */
static uint32_t g_unmap_ok_first; /* that many unmaps succeed before an error is injected */
static int g_hal_map_error;
static _Atomic uint32_t g_map_gate; /* 1: a map waits inside the IOMMU. 2: one is waiting */

static bool device_reaches(uint64_t iova) { return g_table[iova / PAGE_SIZE] != 0U; }

static uint32_t device_pages(void) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < MODEL_PAGES; i++) n += g_table[i] != 0U;
    return n;
}

static int model_map(uint64_t iova, uint64_t phys, size_t size) {
    assert(iova != 0 && iova % PAGE_SIZE == 0 && size % PAGE_SIZE == 0);
    __atomic_add_fetch(&g_maps, 1U, __ATOMIC_RELAXED);
    if (g_map_gate == 1U) {
        g_map_gate = 2U;
        while (g_map_gate == 2U) sched_yield();
    }
    for (size_t off = 0; off < size; off += PAGE_SIZE) {
        assert(g_table[(iova + off) / PAGE_SIZE] == 0U); /* never on top of a live mapping */
        g_table[(iova + off) / PAGE_SIZE] = phys + off;
        if (g_map_error) return g_map_error;
    }
    return 0;
}

static int model_unmap(uint64_t iova, size_t size) {
    assert(iova % PAGE_SIZE == 0 && size % PAGE_SIZE == 0);
    __atomic_add_fetch(&g_unmaps, 1U, __ATOMIC_RELAXED);
    if (g_unmap_ok_first != 0U) {
        g_unmap_ok_first--;
    } else if (g_unmap_error) {
        return g_unmap_error;
    }
    for (size_t off = 0; off < size; off += PAGE_SIZE) g_table[(iova + off) / PAGE_SIZE] = 0U;
    return g_invalidate_error;
}

int hal_iommu_map(hal_iommu_domain_t *domain, uint64_t iova, uint64_t phys, size_t size,
                  uint64_t prot) {
    (void)domain; (void)prot;
    return model_map(iova, phys, size);
}
int hal_iommu_unmap(hal_iommu_domain_t *domain, uint64_t iova, size_t size) {
    (void)domain;
    return model_unmap(iova, size);
}
kstatus_t iommu_map(bh_iommu_domain_t *domain, uintptr_t iova, uintptr_t pa, size_t size,
                    uint32_t flags) {
    (void)flags;
    assert(domain);
    return model_map(iova, pa, size);
}
kstatus_t iommu_unmap(bh_iommu_domain_t *domain, uintptr_t iova, size_t size) {
    assert(domain);
    return model_unmap(iova, size);
}

/* ---- What dma.c needs from the rest of the kernel ---- */
static int g_kmalloc_left = -1;
void *kmalloc(size_t size) {
    if (g_kmalloc_left == 0) return NULL;
    if (g_kmalloc_left > 0) g_kmalloc_left--;
    void *p = malloc(size);
    memset(p, 0xA5, size); /* the kernel does not clear it either */
    return p;
}
void kfree(void *ptr) { free(ptr); }
int pmm_alloc_pages_ex(uint32_t order, pmm_zone_t zone, alloc_class_t cls, uint32_t flags,
                       pmm_block_t *out) {
    (void)zone; (void)cls; (void)flags;
    out->phys_addr = (phys_addr_t)(uintptr_t)aligned_alloc(PAGE_SIZE, PAGE_SIZE << order);
    out->order = (uint8_t)order;
    return 0;
}
int pmm_free_pages(const pmm_block_t *block) {
    for (uint32_t i = 0; i < MODEL_PAGES; i++) { /* nobody may free what a device reaches */
        assert(g_table[i] < block->phys_addr ||
               g_table[i] >= block->phys_addr + (PAGE_SIZE << block->order));
    }
    __atomic_add_fetch(&g_pages_freed, 1U, __ATOMIC_RELAXED);
    free((void *)(uintptr_t)block->phys_addr);
    return 0;
}
void *physmap_phys_to_virt(phys_addr_t phys) { return (void *)(uintptr_t)phys; }
void arch_cpu_relax(void) {}

/* The kernel driver path. Capabilities: quality/tests/security/cap_revocation_mapping_audit.c */
capability_table_t *sched_current_cap_table(void) { return NULL; }
bh_process_t *sched_current_process(void) { return NULL; }
kstatus_t cap_validate_and_pin(capability_table_t *t, const cap_validation_request_t *r,
                               capability_entry_t *e, uint32_t *s) {
    (void)t; (void)r; (void)e; (void)s; abort();
}
void cap_unpin(capability_table_t *t, uint32_t s) { (void)t; (void)s; abort(); }
int cap_table_lookup(const capability_table_t *t, uint32_t id, cap_type_t type,
                     cap_rights_mask_t rights, capability_entry_t *e) {
    (void)t; (void)id; (void)type; (void)rights; (void)e; abort();
}
kstatus_t cap_access_begin(capability_table_t *t, uint32_t s, const cap_access_t *a) {
    (void)t; (void)s; (void)a; abort();
}
void cap_access_cancel(const void *o, uint64_t a, uint64_t l) { (void)o; (void)a; (void)l; abort(); }
kstatus_t cap_access_end(const void *o, uint64_t a, uint64_t l) { (void)o; (void)a; (void)l; abort(); }

/* Like the backends of x86_64, ARM64 and RISC-V 64: the address is always the physical one. */
static uint64_t g_sync_iova;
static int hal_map(hal_dma_buffer_t *buf) {
    if (g_hal_map_error) return g_hal_map_error;
    buf->dma_addr = buf->phys_addr;
    return 0;
}
static void hal_unmap(hal_dma_buffer_t *buf) {
    (void)buf;
    __atomic_add_fetch(&g_hal_unmaps, 1U, __ATOMIC_RELAXED);
}
static void hal_sync_for_device(hal_dma_buffer_t *buf) { (void)buf; }
static void hal_sync_for_cpu(hal_dma_buffer_t *buf) {
    if (buf->dma_addr == g_sync_iova && device_reaches(g_sync_iova)) g_syncs_while_mapped++;
}
static int hal_needs_sync(void) { return 1; }
static const hal_dma_ops_t g_hal_ops = {
    .map = hal_map, .unmap = hal_unmap, .sync_for_device = hal_sync_for_device,
    .sync_for_cpu = hal_sync_for_cpu, .needs_sync = hal_needs_sync,
};

static iova_domain_t *new_domain(uint32_t pages) {
    iova_domain_t *domain = NULL;
    assert(iova_domain_create(BASE, BASE + PAGES(pages), &domain) == K_OK);
    domain->iommu_hw_state = (void *)1;
    return domain;
}

/* ---- The address allocator ---- */
static void test_domain_bounds(void) {
    iova_domain_t *d = NULL;
    uint64_t a = 0, b = 0;
    assert(iova_domain_create(0, 0, &d) == K_ERR_INVALID_ARG);
    assert(iova_domain_create(2, 1, &d) == K_ERR_INVALID_ARG);
    assert(iova_domain_create(BASE, BASE + PAGE_SIZE, NULL) == K_ERR_INVALID_ARG);
    assert(iova_domain_create(BASE + 1, BASE + PAGE_SIZE + 5, &d) == K_ERR_INVALID_ARG);
    assert(iova_domain_create(UINT64_MAX - 5, UINT64_MAX, &d) == K_ERR_INVALID_ARG);
    assert(iova_domain_create(BASE, BASE + PAGES(IOVA_DOMAIN_MAX_PAGES + 1U), &d) ==
           K_ERR_UNSUPPORTED);
    assert(iova_domain_create(PAGE_SIZE, UINT64_MAX, &d) == K_ERR_UNSUPPORTED);
    assert(d == NULL);

    /* No memory: nothing is left behind (LeakSanitizer looks at that) */
    for (g_kmalloc_left = 0; g_kmalloc_left < 3;) {
        const int tried = g_kmalloc_left;
        assert(iova_domain_create(BASE, BASE + PAGES(4), &d) == K_ERR_NO_MEMORY);
        g_kmalloc_left = tried + 1;
    }
    g_kmalloc_left = -1;

    /* The largest one, to its last page */
    assert(iova_domain_create(BASE, BASE + PAGES(IOVA_DOMAIN_MAX_PAGES), &d) == K_OK);
    assert(iova_alloc(d, (size_t)PAGES(IOVA_DOMAIN_MAX_PAGES), &a) == K_OK && a == BASE);
    assert(iova_alloc(d, 1, &b) == K_ERR_NO_RESOURCES);
    assert(iova_free(d, a, (size_t)PAGES(IOVA_DOMAIN_MAX_PAGES)) == K_OK);
    assert(iova_domain_destroy(d) == K_OK);

    /* Unaligned ends lose the partial pages */
    assert(iova_domain_create(BASE + 1, BASE + PAGES(3) + 100, &d) == K_OK);
    assert(iova_alloc(d, 1, &a) == K_OK && a == BASE + PAGE_SIZE);
    assert(iova_alloc(d, 1, &b) == K_OK && b == BASE + PAGES(2));
    assert(iova_alloc(d, 1, &b) == K_ERR_NO_RESOURCES);
    assert(iova_free(d, BASE + PAGE_SIZE, 1) == K_OK && iova_free(d, BASE + PAGES(2), 1) == K_OK);
    assert(iova_domain_destroy(d) == K_OK);

    /* Address 0 is never handed out */
    assert(iova_domain_create(0, PAGES(2), &d) == K_OK);
    assert(iova_alloc(d, 1, &a) == K_OK && a == PAGE_SIZE);
    assert(iova_alloc(d, 1, &b) == K_ERR_NO_RESOURCES);
    assert(iova_free(d, 0, 1) == K_ERR_INVALID_ARG && iova_free(d, a, 1) == K_OK);
    assert(iova_domain_destroy(d) == K_OK);

    /* The top of the address space */
    const uint64_t top = ~(uint64_t)(PAGE_SIZE - 1);
    assert(iova_domain_create(top - PAGES(4), UINT64_MAX, &d) == K_OK);
    assert(iova_alloc(d, 4 * PAGE_SIZE, &a) == K_OK && a == top - PAGES(4));
    assert(iova_free(d, a, 4 * PAGE_SIZE) == K_OK);
    assert(iova_domain_destroy(d) == K_OK && iova_domain_destroy(NULL) == K_ERR_INVALID_ARG);
}

static void test_reuse_and_exhaustion(void) {
    iova_domain_t *d = new_domain(64);
    uint64_t a = 0, all[64];
    for (int i = 0; i < 10000; i++) { /* the old allocator stopped after 64 pages */
        const size_t size = (size_t)(1 + i % 7) * PAGE_SIZE - (size_t)(i % 100);
        assert(iova_alloc(d, size, &a) == K_OK);
        assert(a >= BASE && a % PAGE_SIZE == 0 && a + size <= BASE + PAGES(64));
        assert(iova_free(d, a, size) == K_OK);
    }

    assert(iova_alloc(d, 0, &a) == K_ERR_INVALID_ARG && iova_alloc(d, 1, NULL) == K_ERR_INVALID_ARG);
    assert(iova_alloc(d, (size_t)-1, &a) == K_ERR_NO_RESOURCES);
    assert(iova_alloc(d, 65 * PAGE_SIZE, &a) == K_ERR_NO_RESOURCES);

    for (int i = 0; i < 64; i++) assert(iova_alloc(d, 1, &all[i]) == K_OK);
    assert(iova_alloc(d, 1, &a) == K_ERR_NO_RESOURCES);
    assert(iova_free(d, all[17], 1) == K_OK);
    assert(iova_alloc(d, 1, &a) == K_OK && a == all[17]);

    /* Every second page free: many pages, but no two together */
    for (int i = 0; i < 64; i++) {
        if (((all[i] - BASE) / PAGE_SIZE) % 2 == 0) assert(iova_free(d, all[i], 1) == K_OK);
    }
    assert(iova_alloc(d, 2 * PAGE_SIZE, &a) == K_ERR_NO_RESOURCES);
    assert(iova_free(d, BASE + PAGES(31), 1) == K_OK);
    assert(iova_alloc(d, 3 * PAGE_SIZE, &a) == K_OK && a == BASE + PAGES(30));
    assert(iova_free(d, a, 3 * PAGE_SIZE) == K_OK);
    for (int i = 1; i < 64; i += 2) {
        if (i != 31) assert(iova_free(d, BASE + PAGES(i), 1) == K_OK);
    }
    assert(iova_alloc(d, 64 * PAGE_SIZE, &a) == K_OK && a == BASE);
    assert(iova_free(d, a, 64 * PAGE_SIZE) == K_OK);

    /* A freed address is not the next one handed out */
    uint64_t b = 0;
    assert(iova_alloc(d, 1, &a) == K_OK && iova_free(d, a, 1) == K_OK);
    assert(iova_alloc(d, 1, &b) == K_OK && b != a && iova_free(d, b, 1) == K_OK);
    assert(iova_domain_destroy(d) == K_OK);
}

static void test_alignment_and_reserved(void) {
    iova_domain_t *d = NULL;
    uint64_t a = 0;
    /* The base is not a multiple of the alignment, so the offset has to count */
    assert(iova_domain_create(BASE + PAGES(3), BASE + PAGES(67), &d) == K_OK);
    for (uint64_t align = 1; align <= PAGES(32); align *= 2) {
        assert(iova_alloc_aligned(d, 5000, align, &a) == K_OK);
        assert(a % align == 0 && a % PAGE_SIZE == 0);
        assert(iova_free(d, a, 5000) == K_OK);
    }
    assert(iova_alloc_aligned(d, 1, 3 * PAGE_SIZE, &a) == K_ERR_INVALID_ARG);
    assert(iova_alloc_aligned(d, 1, (uint64_t)1 << 40, &a) == K_ERR_NO_RESOURCES);
    assert(iova_alloc_aligned(d, 1, (uint64_t)1 << 63, &a) == K_ERR_NO_RESOURCES);
    assert(iova_domain_destroy(d) == K_OK);

    d = new_domain(16);
    assert(iova_domain_reserve(d, 0, 0) == K_ERR_INVALID_ARG);
    assert(iova_domain_reserve(d, UINT64_MAX, 2) == K_ERR_INVALID_ARG);
    assert(iova_domain_reserve(d, 0, BASE) == K_OK); /* outside: takes no entry */
    assert(iova_domain_reserve(d, BASE + PAGES(16), UINT64_MAX - BASE - PAGES(16)) == K_OK);
    assert(iova_domain_reserve(d, BASE - 1, 2) == K_OK);                       /* page 0 */
    assert(iova_domain_reserve(d, BASE + PAGES(8) + 7, PAGE_SIZE) == K_OK);    /* 8 and 9 */
    assert(iova_domain_reserve(d, BASE + PAGES(9), 1) == K_ERR_BUSY);
    assert(iova_domain_reserve(d, BASE + PAGES(15), UINT64_MAX - BASE - PAGES(15)) == K_OK);
    assert(iova_alloc(d, 8 * PAGE_SIZE, &a) == K_ERR_NO_RESOURCES);
    assert(iova_alloc(d, 7 * PAGE_SIZE, &a) == K_OK && a == BASE + PAGES(1));
    assert(iova_domain_reserve(d, a, 1) == K_ERR_BUSY);
    assert(iova_free(d, a, 7 * PAGE_SIZE) == K_OK); /* right in front of a reserved page */
    assert(iova_free(d, BASE + PAGES(8), 2 * PAGE_SIZE) == K_ERR_NOT_FOUND);
    assert(iova_free(d, BASE + PAGES(9), 1) == K_ERR_NOT_FOUND);
    assert(iova_alloc(d, 5 * PAGE_SIZE, &a) == K_OK && a == BASE + PAGES(10));
    assert(iova_free(d, a, 5 * PAGE_SIZE) == K_OK);
    assert(iova_domain_reserve(d, BASE + PAGES(1), 1) == K_OK);
    assert(iova_domain_reserve(d, BASE + PAGES(2), 1) == K_ERR_NO_RESOURCES);
    assert(iova_domain_destroy(d) == K_OK); /* reserved pages do not keep it */
}

static void test_wrong_frees(void) {
    iova_domain_t *d = new_domain(16);
    uint64_t a = 0, b = 0, c = 0;
    assert(iova_alloc(d, 4 * PAGE_SIZE, &a) == K_OK);
    assert(iova_alloc(d, 4 * PAGE_SIZE, &b) == K_OK && b == a + PAGES(4));

    assert(iova_free(NULL, a, 1) == K_ERR_INVALID_ARG && iova_free(d, a, 0) == K_ERR_INVALID_ARG);
    assert(iova_free(d, a + 1, 4 * PAGE_SIZE) == K_ERR_INVALID_ARG);
    assert(iova_free(d, BASE - PAGE_SIZE, 1) == K_ERR_INVALID_ARG);
    assert(iova_free(d, BASE + PAGES(16), 1) == K_ERR_INVALID_ARG);
    assert(iova_free(d, a, (size_t)-1) == K_ERR_NOT_FOUND);
    assert(iova_free(d, a, 3 * PAGE_SIZE) == K_ERR_NOT_FOUND);             /* the front */
    assert(iova_free(d, a + PAGE_SIZE, 3 * PAGE_SIZE) == K_ERR_NOT_FOUND); /* the back */
    assert(iova_free(d, a, 5 * PAGE_SIZE) == K_ERR_NOT_FOUND);             /* and a neighbour */
    assert(iova_free(d, a, 8 * PAGE_SIZE) == K_ERR_NOT_FOUND);             /* two at once */
    assert(iova_free(d, b, 5 * PAGE_SIZE) == K_ERR_NOT_FOUND);             /* and a free page */
    assert(iova_free(d, BASE + PAGES(12), 1) == K_ERR_NOT_FOUND);          /* never allocated */
    assert(iova_domain_destroy(d) == K_ERR_BUSY);

    assert(iova_free(d, a, 4 * PAGE_SIZE) == K_OK);
    assert(iova_free(d, a, 4 * PAGE_SIZE) == K_ERR_NOT_FOUND);
    assert(iova_domain_destroy(d) == K_ERR_BUSY);
    assert(iova_alloc(d, 8 * PAGE_SIZE, &c) == K_OK && c == BASE + PAGES(8)); /* b is untouched */
    assert(iova_free(d, b, 4 * PAGE_SIZE) == K_OK && iova_free(d, c, 8 * PAGE_SIZE) == K_OK);
    assert(iova_domain_destroy(d) == K_OK);
}

/* Random calls against a plain table, with wrong frees among them */
static void test_random_against_reference(void) {
    enum { N = 200 };
    iova_domain_t *d = new_domain(N);
    uint16_t owner[N] = {0}; /* the number of the allocation that has the page */
    uint16_t next = 1;
    uint32_t rng = 1234567u;
    for (int step = 0; step < 200000; step++) {
        rng = rng * 1664525u + 1013904223u;
        const uint32_t pages = 1 + (rng >> 9) % 12, page = (rng >> 16) % N;
        if ((rng >> 6) & 1) {
            const uint32_t align = 1u << ((rng >> 28) & 3);
            uint64_t a = 0;
            const int ret = iova_alloc_aligned(d, pages * PAGE_SIZE, PAGES(align), &a);
            bool fits = false;
            for (uint32_t p = 0; p + pages <= N && !fits; p++) {
                uint32_t k = 0;
                while (k < pages && owner[p + k] == 0) k++;
                fits = k == pages && (BASE / PAGE_SIZE + p) % align == 0;
            }
            assert((ret == K_OK) == fits);
            if (ret == K_OK) {
                assert(a % PAGES(align) == 0);
                for (uint32_t k = 0; k < pages; k++) {
                    assert(owner[(a - BASE) / PAGE_SIZE + k] == 0);
                    owner[(a - BASE) / PAGE_SIZE + k] = next;
                }
                if (++next == 0) next = 1;
            }
        } else {
            bool whole = page + pages <= N && owner[page] != 0 &&
                         (page == 0 || owner[page - 1] != owner[page]) &&
                         (page + pages == N || owner[page + pages] != owner[page]);
            for (uint32_t k = 0; whole && k < pages; k++) whole = owner[page + k] == owner[page];
            const int ret = iova_free(d, BASE + PAGES(page), pages * PAGE_SIZE);
            assert((ret == K_OK) == whole);
            if (whole) memset(&owner[page], 0, pages * sizeof(owner[0]));
        }
    }
    for (uint32_t p = 0; p < N;) {
        uint32_t n = 1;
        if (owner[p] != 0) {
            while (p + n < N && owner[p + n] == owner[p]) n++;
            assert(iova_free(d, BASE + PAGES(p), n * PAGE_SIZE) == K_OK);
        }
        p += n;
    }
    assert(iova_domain_destroy(d) == K_OK);
}

#define THREADS 4
static uint32_t g_page_owner[64];
static void *alloc_and_free(void *arg) {
    iova_domain_t *d = ((void **)arg)[0];
    const uint32_t self = (uint32_t)(uintptr_t)((void **)arg)[1];
    uint32_t rng = self * 7919u;
    for (int i = 0; i < 20000; i++) {
        rng = rng * 1664525u + 1013904223u;
        const uint32_t pages = 1 + (rng >> 12) % 8;
        uint64_t a = 0;
        if (iova_alloc(d, pages * PAGE_SIZE, &a) != K_OK) continue;
        for (uint32_t k = 0; k < pages; k++) {
            assert(__atomic_exchange_n(&g_page_owner[(a - BASE) / PAGE_SIZE + k], self,
                                       __ATOMIC_RELAXED) == 0U);
        }
        for (uint32_t k = 0; k < pages; k++) {
            assert(__atomic_exchange_n(&g_page_owner[(a - BASE) / PAGE_SIZE + k], 0U,
                                       __ATOMIC_RELAXED) == self);
        }
        assert(iova_free(d, a, pages * PAGE_SIZE) == K_OK);
    }
    return NULL;
}

static void test_concurrent_alloc_and_free(void) {
    iova_domain_t *d = new_domain(24); /* small enough to run out at times */
    pthread_t thread[THREADS];
    void *arg[THREADS][2];
    for (uintptr_t i = 0; i < THREADS; i++) {
        arg[i][0] = d;
        arg[i][1] = (void *)(i + 1);
        assert(pthread_create(&thread[i], NULL, alloc_and_free, arg[i]) == 0);
    }
    for (int i = 0; i < THREADS; i++) assert(pthread_join(thread[i], NULL) == 0);
    assert(iova_domain_destroy(d) == K_OK);
}

/* ---- DMA buffers ---- */
static dma_buffer_t *new_buffer(size_t size, iova_domain_t *domain) {
    dma_buffer_t *buf = NULL;
    assert(dma_buffer_alloc(size, DMA_ALLOC_ZERO, &buf) == 0);
    assert(dma_buffer_pin(buf, 42) == 0);
    if (domain) assert(dma_buffer_bind_domain(buf, domain) == 0);
    return buf;
}

static void release(dma_buffer_t *buf) {
    const uint32_t freed = g_pages_freed;
    assert(dma_buffer_unpin(buf) == 0 && dma_buffer_free(buf) == 0);
    assert(g_pages_freed == freed + 1U);
}

static void test_buffer_without_iommu(void) {
    const uint32_t maps = g_maps;
    dma_buffer_t *buf = new_buffer(1024, NULL);
    assert(dma_buffer_map_device(1, buf, DMA_MAP_BIDIRECTIONAL) == 0);
    assert(buf->mapped_to_device && buf->owned_by_device && buf->iova == buf->phys_addr);
    assert(dma_buffer_map_device(1, buf, DMA_MAP_BIDIRECTIONAL) == -4);
    assert(dma_buffer_unmap_device(1, buf, DMA_MAP_TO_DEVICE) == -3);
    assert(dma_buffer_unpin(buf) == K_ERR_BAD_STATE && dma_buffer_free(buf) == -2);
    assert(dma_buffer_unmap_device(1, buf, DMA_MAP_BIDIRECTIONAL) == 0);
    assert(dma_buffer_unmap_device(1, buf, DMA_MAP_BIDIRECTIONAL) == -2);
    assert(g_maps == maps);

    /* The physical address of the last mapping does not count as an I/O address */
    iova_domain_t *d = new_domain(4);
    assert(dma_buffer_bind_domain(buf, d) == 0 && buf->iova >= BASE && buf->iova < d->limit);
    release(buf);
    assert(iova_domain_destroy(d) == K_OK);
}

static void test_buffer_with_iommu(void) {
    iova_domain_t *d = new_domain(8);
    dma_buffer_t *buf = new_buffer(PAGE_SIZE + 1, d);
    const uint64_t iova = buf->iova;
    assert(iova >= BASE && dma_buffer_bind_domain(buf, d) == -2);
    /* Binding gives the device nothing. That takes the authorized call. */
    assert(device_pages() == 0);

    assert(dma_buffer_map_device(1, buf, DMA_MAP_FROM_DEVICE) == 0);
    assert(buf->iova == iova); /* and not the physical address, which the HAL answers with */
    assert(g_table[iova / PAGE_SIZE] == buf->phys_addr);
    assert(g_table[iova / PAGE_SIZE + 1] == buf->phys_addr + PAGE_SIZE && device_pages() == 2);
    assert(dma_buffer_map_device(1, buf, DMA_MAP_FROM_DEVICE) == -4 && device_pages() == 2);
    assert(iova_domain_destroy(d) == K_ERR_BUSY);

    g_sync_iova = iova;
    g_syncs_while_mapped = 0;
    assert(dma_buffer_unmap_device(1, buf, DMA_MAP_FROM_DEVICE) == 0);
    assert(device_pages() == 0 && g_syncs_while_mapped == 0);
    assert(buf->iova == iova); /* still bound: the next map uses the same address */
    assert(iova_domain_destroy(d) == K_ERR_BUSY);
    release(buf);

    /* More than the domain holds, one after the other */
    for (int i = 0; i < 100; i++) {
        buf = new_buffer(3 * PAGE_SIZE, d);
        assert(dma_buffer_map_device(1, buf, DMA_MAP_TO_DEVICE) == 0 && device_pages() == 3);
        assert(dma_buffer_unmap_device(1, buf, DMA_MAP_TO_DEVICE) == 0);
        release(buf);
    }
    assert(iova_domain_destroy(d) == K_OK);
}

static void test_failed_map(bool in_hal) {
    iova_domain_t *d = new_domain(4);
    dma_buffer_t *buf = new_buffer(2 * PAGE_SIZE, d);
    dma_buffer_t *other = NULL;
    int *error = in_hal ? &g_hal_map_error : &g_map_error;

    /* It can be undone, also the page that was already mapped */
    *error = -77;
    assert(dma_buffer_map_device(1, buf, DMA_MAP_TO_DEVICE) == -77);
    assert(!buf->mapped_to_device && !buf->owned_by_device && device_pages() == 0);
    *error = 0;
    assert(dma_buffer_map_device(1, buf, DMA_MAP_TO_DEVICE) == 0);
    assert(dma_buffer_unmap_device(1, buf, DMA_MAP_TO_DEVICE) == 0);

    /* It cannot: address and memory stay with the buffer until an unmap succeeds */
    *error = -77;
    g_unmap_error = K_ERR_TIMEOUT;
    assert(dma_buffer_map_device(1, buf, DMA_MAP_TO_DEVICE) == -77);
    assert(buf->mapped_to_device && device_reaches(buf->iova));
    assert(dma_buffer_unpin(buf) == K_ERR_BAD_STATE && dma_buffer_free(buf) == -2);
    assert(iova_domain_destroy(d) == K_ERR_BUSY);
    assert(dma_buffer_alloc(3 * PAGE_SIZE, 0, &other) == 0);
    assert(dma_buffer_bind_domain(other, d) == K_ERR_NO_RESOURCES);
    *error = 0;
    assert(dma_buffer_map_device(1, buf, DMA_MAP_TO_DEVICE) == -4);
    assert(dma_buffer_unmap_device(1, buf, DMA_MAP_TO_DEVICE) == K_ERR_TIMEOUT);
    g_unmap_error = 0;
    assert(dma_buffer_unmap_device(1, buf, DMA_MAP_TO_DEVICE) == 0 && device_pages() == 0);
    release(buf);
    assert(dma_buffer_bind_domain(other, d) == 0 && dma_buffer_free(other) == 0);
    assert(iova_domain_destroy(d) == K_OK);
}

static void test_failed_unmap(int *error) {
    iova_domain_t *d = new_domain(4);
    dma_buffer_t *buf = new_buffer(3 * PAGE_SIZE, d);
    uint64_t a = 0;
    assert(dma_buffer_map_device(1, buf, DMA_MAP_FROM_DEVICE) == 0);
    const uint64_t iova = buf->iova;
    const uint32_t hal_unmaps = g_hal_unmaps, freed = g_pages_freed;

    *error = K_ERR_TIMEOUT;
    for (int i = 0; i < 3; i++) {
        assert(dma_buffer_unmap_device(1, buf, DMA_MAP_FROM_DEVICE) == K_ERR_TIMEOUT);
        assert(buf->mapped_to_device && buf->owned_by_device && buf->iova == iova);
        assert(dma_buffer_unpin(buf) == K_ERR_BAD_STATE && dma_buffer_free(buf) == -2);
        assert(iova_alloc(d, 2 * PAGE_SIZE, &a) == K_ERR_NO_RESOURCES);
        assert(iova_domain_destroy(d) == K_ERR_BUSY);
    }
    assert(g_hal_unmaps == hal_unmaps && g_pages_freed == freed);

    *error = 0;
    assert(dma_buffer_unmap_device(1, buf, DMA_MAP_FROM_DEVICE) == 0 && device_pages() == 0);
    release(buf);
    assert(iova_alloc(d, 4 * PAGE_SIZE, &a) == K_OK && iova_free(d, a, 4 * PAGE_SIZE) == K_OK);
    assert(iova_domain_destroy(d) == K_OK);
}

static void *map_in_thread(void *arg) {
    return (void *)(intptr_t)dma_buffer_map_device(1, arg, DMA_MAP_TO_DEVICE);
}

/* While one map waits for the IOMMU, every other call on the buffer is refused */
static void test_calls_at_the_same_time(void) {
    iova_domain_t *d = new_domain(4);
    dma_buffer_t *buf = new_buffer(PAGE_SIZE, d);
    pthread_t thread;
    void *ret = NULL;
    const uint32_t maps = g_maps;
    g_map_gate = 1U;
    assert(pthread_create(&thread, NULL, map_in_thread, buf) == 0);
    while (g_map_gate != 2U) sched_yield();
    assert(dma_buffer_map_device(1, buf, DMA_MAP_TO_DEVICE) == K_ERR_BUSY);
    assert(dma_buffer_unmap_device(1, buf, DMA_MAP_TO_DEVICE) == K_ERR_BUSY);
    assert(dma_buffer_bind_domain(buf, d) == K_ERR_BUSY);
    assert(dma_buffer_pin(buf, 42) == K_ERR_BUSY && dma_buffer_unpin(buf) == K_ERR_BUSY);
    assert(dma_buffer_free(buf) == K_ERR_BUSY);
    g_map_gate = 0U;
    assert(pthread_join(thread, &ret) == 0 && ret == NULL && g_maps == maps + 1U);
    assert(dma_buffer_unmap_device(1, buf, DMA_MAP_TO_DEVICE) == 0);
    release(buf);
    assert(iova_domain_destroy(d) == K_OK);
}

/* ---- Accelerator buffers, which are mapped piece by piece ---- */
static void test_accel_binding(void) {
    iommu_domain_t iommu = {0};
    iova_domain_t *d = new_domain(8);
    accel_sg_entry_t piece[3] = {
        {.phys_addr = 0x10000, .length = 2 * PAGE_SIZE, .next = &piece[1]},
        {.phys_addr = 0x40000, .length = PAGE_SIZE, .next = &piece[2]},
        {.phys_addr = 0x80000, .length = 2 * PAGE_SIZE}};
    accel_sg_table_t table = {.head = piece, .num_entries = 3, .total_length = 5 * PAGE_SIZE};
    accel_buffer_t buf = {.size = 5 * PAGE_SIZE - 7, .state = ACCEL_BUF_STATE_SG_BUILT,
                          .sg_table = &table};

    assert(accel_iova_bind(&buf, d) == K_ERR_INVALID_ARG); /* no IOMMU domain behind it */
    assert(accel_iova_unbind(&buf) == K_ERR_BAD_STATE);
    d->generic_domain = &iommu;

    for (int i = 0; i < 10; i++) {
        assert(accel_iova_bind(&buf, d) == K_OK && device_pages() == 5);
        assert(g_table[buf.iova / PAGE_SIZE + 2] == 0x40000);
        assert(accel_iova_bind(&buf, d) == K_ERR_ALREADY_EXISTS);
        assert(accel_iova_unbind(&buf) == K_OK && device_pages() == 0);
        assert(buf.state == ACCEL_BUF_STATE_SG_BUILT && buf.iova_domain == NULL);
    }

    g_map_error = -77;
    assert(accel_iova_bind(&buf, d) == -77);
    assert(buf.state == ACCEL_BUF_STATE_SG_BUILT && device_pages() == 0);

    g_unmap_error = K_ERR_TIMEOUT;
    assert(accel_iova_bind(&buf, d) == -77);
    assert(buf.state == ACCEL_BUF_STATE_IOVA_BOUND && device_pages() == 1);
    assert(iova_domain_destroy(d) == K_ERR_BUSY);
    g_map_error = 0;
    g_unmap_error = 0;
    assert(accel_iova_unbind(&buf) == K_OK && device_pages() == 0);

    /* The second piece cannot be unmapped: all of the address stays taken */
    assert(accel_iova_bind(&buf, d) == K_OK);
    g_unmap_error = K_ERR_TIMEOUT;
    g_unmap_ok_first = 1;
    assert(accel_iova_unbind(&buf) == K_ERR_TIMEOUT && device_pages() == 3);
    uint64_t a = 0;
    assert(iova_alloc(d, 4 * PAGE_SIZE, &a) == K_ERR_NO_RESOURCES);
    g_unmap_error = 0;
    assert(accel_iova_unbind(&buf) == K_OK && device_pages() == 0);
    assert(iova_domain_destroy(d) == K_OK);
}

int main(void) {
    hal_dma_register_ops(&g_hal_ops);
    test_domain_bounds();
    test_reuse_and_exhaustion();
    test_alignment_and_reserved();
    test_wrong_frees();
    test_random_against_reference();
    test_concurrent_alloc_and_free();
    test_buffer_without_iommu();
    test_buffer_with_iommu();
    test_failed_map(false);
    test_failed_map(true);
    test_failed_unmap(&g_unmap_error);
    test_failed_unmap(&g_invalidate_error);
    test_calls_at_the_same_time();
    test_accel_binding();
    printf("All test_dma_lifecycle_host tests passed.\n");
    return 0;
}
