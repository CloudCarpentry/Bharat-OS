#include <bharat/packet/packet.h>
#include <stdbool.h>
#include <string.h>
#include <stdint.h>

static const uint32_t PACKET_MAGIC = 0x504B5442u; // 'PKTB'

static packet_buf_t pkt_pool[PACKET_POOL_SIZE];
static uint8_t pkt_data_pool[PACKET_POOL_SIZE][PACKET_BUFFER_SIZE];

/* Pool slot allocated flag (atomic). */
static unsigned char pkt_allocated[PACKET_POOL_SIZE];

/* Diagnostic counters (atomic). */
static volatile uint32_t diag_allocated_count;
static volatile uint32_t diag_peak_count;
static volatile uint32_t diag_exhaustion_count;
static volatile uint32_t diag_invalid_release_count;
static volatile uint32_t diag_refcount_error_count;

static inline uint32_t atomic_load_u32(const volatile uint32_t *p) {
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}
static inline void atomic_store_u32(volatile uint32_t *p, uint32_t v) {
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
}
static inline uint32_t atomic_inc_u32(volatile uint32_t *p) {
    return __atomic_add_fetch(p, 1u, __ATOMIC_ACQ_REL);
}
static inline uint32_t atomic_dec_u32(volatile uint32_t *p) {
    return __atomic_sub_fetch(p, 1u, __ATOMIC_ACQ_REL);
}

static bool pool_member(const packet_buf_t *pkt) {
    if (pkt == NULL) return false;
    /* Slot alignment is relative to pool base, not absolute. */
    /* Range check. */
    uintptr_t base = (uintptr_t)pkt_pool;
    uintptr_t end = base + (sizeof(pkt_pool));
    uintptr_t addr = (uintptr_t)pkt;
    if (addr < base || addr >= end) return false;
    size_t idx = (addr - base) / sizeof(packet_buf_t);
    if (idx >= PACKET_POOL_SIZE) return false;
    /* Ensure exact slot alignment within pool. */
    if ((addr - base) % sizeof(packet_buf_t) != 0u) return false;
    return true;
}

static size_t pool_index(const packet_buf_t *pkt) {
    uintptr_t base = (uintptr_t)pkt_pool;
    return ((uintptr_t)pkt - base) / sizeof(packet_buf_t);
}

void libpacket_init(void) {
    for (int i = 0; i < PACKET_POOL_SIZE; i++) {
        __atomic_store_n(&pkt_allocated[i], 0u, __ATOMIC_RELEASE);
        pkt_pool[i].total_len = PACKET_BUFFER_SIZE;
        pkt_pool[i].state = PACKET_STATE_FREE;
        pkt_pool[i].magic = 0u;
        pkt_pool[i].refcount = 0u;
        pkt_pool[i].data = NULL;
        pkt_pool[i].head_len = 0u;
        pkt_pool[i].tail_len = 0u;
        pkt_pool[i].data_len = 0u;
        pkt_pool[i].flags = 0u;
        pkt_pool[i].next = NULL;
        pkt_pool[i].owner_ctx = NULL;
    }
    diag_allocated_count = 0u;
    diag_peak_count = 0u;
    diag_exhaustion_count = 0u;
    diag_invalid_release_count = 0u;
    diag_refcount_error_count = 0u;
}

packet_buf_t *packet_alloc(void) {
    for (int i = 0; i < PACKET_POOL_SIZE; i++) {
        unsigned char expected = 0u;
        if (__atomic_compare_exchange_n(&pkt_allocated[i], &expected, 1u,
                                        false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            packet_buf_t *pkt = &pkt_pool[i];
            /* Descriptor reset before reuse. */
            memset(pkt, 0, sizeof(*pkt));
            pkt->data = pkt_data_pool[i] + DEFAULT_HEADROOM;
            pkt->head_len = DEFAULT_HEADROOM;
            pkt->tail_len = PACKET_BUFFER_SIZE - DEFAULT_HEADROOM;
            pkt->total_len = PACKET_BUFFER_SIZE;
            pkt->data_len = 0u;
            pkt->flags = 0u;
            pkt->refcount = 1u;
            pkt->next = NULL;
            pkt->owner_ctx = NULL;
            pkt->state = PACKET_STATE_ALLOCATED;
            pkt->magic = PACKET_MAGIC;

            uint32_t now = atomic_inc_u32(&diag_allocated_count);
            if (now > atomic_load_u32(&diag_peak_count)) {
                atomic_store_u32(&diag_peak_count, now);
            }
            return pkt;
        }
    }
    /* Pool exhausted. */
    atomic_inc_u32(&diag_exhaustion_count);
    return NULL;
}

void packet_free(packet_buf_t *pkt) {
    if (pkt == NULL) return;

    /* Pool membership check. */
    if (!pool_member(pkt)) {
            atomic_inc_u32(&diag_invalid_release_count);
        return;
    }

    size_t idx = pool_index(pkt);

    /* State / double-release checks. */
    if (pkt->magic != PACKET_MAGIC) {
        /* Possibly already freed/reset. */
    }

    if (pkt->state == PACKET_STATE_RELEASED || pkt->state == PACKET_STATE_FREE) {
        /* Double release before reallocation (or already free). */
        atomic_inc_u32(&diag_invalid_release_count);
        return;
    }

    if (!__atomic_load_n(&pkt_allocated[idx], __ATOMIC_ACQUIRE)) {
        /* Slot not marked allocated: foreign/stale. */
        atomic_inc_u32(&diag_invalid_release_count);
        return;
    }

    /* Refcount handling: release one reference; free only when zero. */
    if (pkt->refcount > 1u) {
        /* Shared buffer: decrement reference, do not destroy. */
        atomic_dec_u32(&pkt->refcount);
        if (pkt->refcount > 1u) {
            pkt->state = PACKET_STATE_REFERENCED;
        } else {
            pkt->state = PACKET_STATE_ALLOCATED;
        }
        return;
    }

    if (pkt->refcount == 0u) {
        /* Underflow protection. */
        atomic_inc_u32(&diag_refcount_error_count);
        /* Treat as invalid release. */
        atomic_inc_u32(&diag_invalid_release_count);
        return;
    }

    /* refcount == 1: final destruction. */
    pkt->refcount = 0u;
    pkt->state = PACKET_STATE_RELEASED;
    pkt->magic = 0u;

    /* Mark slot free. */
    __atomic_store_n(&pkt_allocated[idx], 0u, __ATOMIC_RELEASE);

    /* Decrement allocated counter (saturating). */
    uint32_t cur = atomic_load_u32(&diag_allocated_count);
    if (cur > 0u) {
        atomic_dec_u32(&diag_allocated_count);
    }

    /* Descriptor reset is deferred to next alloc (reset before reuse). */
}

void packet_ref(packet_buf_t *pkt) {
    if (pkt == NULL) return;
    if (!pool_member(pkt)) {
        atomic_inc_u32(&diag_invalid_release_count);
        return;
    }
    size_t idx = pool_index(pkt);
    if (!__atomic_load_n(&pkt_allocated[idx], __ATOMIC_ACQUIRE)) {
        atomic_inc_u32(&diag_invalid_release_count);
        return;
    }
    if (pkt->state == PACKET_STATE_RELEASED || pkt->state == PACKET_STATE_FREE) {
        atomic_inc_u32(&diag_invalid_release_count);
        return;
    }
    if (pkt->refcount == ~0u) {
        /* Overflow protection. */
        atomic_inc_u32(&diag_refcount_error_count);
        return;
    }
    atomic_inc_u32(&pkt->refcount);
    if (pkt->refcount > 1u) {
        pkt->state = PACKET_STATE_REFERENCED;
    }
}

void packet_unref(packet_buf_t *pkt) {
    if (pkt == NULL) return;

    if (!pool_member(pkt)) {
        atomic_inc_u32(&diag_invalid_release_count);
        return;
    }
    size_t idx = pool_index(pkt);
    if (!__atomic_load_n(&pkt_allocated[idx], __ATOMIC_ACQUIRE)) {
        atomic_inc_u32(&diag_invalid_release_count);
        return;
    }
    if (pkt->state == PACKET_STATE_RELEASED || pkt->state == PACKET_STATE_FREE) {
        atomic_inc_u32(&diag_invalid_release_count);
        return;
    }

    if (pkt->refcount == 0u) {
        /* Underflow. */
        atomic_inc_u32(&diag_refcount_error_count);
        atomic_inc_u32(&diag_invalid_release_count);
        return;
    }

    if (pkt->refcount == 1u) {
        /* Final release. */
        pkt->refcount = 0u;
        pkt->state = PACKET_STATE_RELEASED;
        pkt->magic = 0u;
        __atomic_store_n(&pkt_allocated[idx], 0u, __ATOMIC_RELEASE);
        uint32_t cur = atomic_load_u32(&diag_allocated_count);
        if (cur > 0u) {
            atomic_dec_u32(&diag_allocated_count);
        }
        return;
    }

    /* Decrement. */
    atomic_dec_u32(&pkt->refcount);
    if (pkt->refcount > 1u) {
        pkt->state = PACKET_STATE_REFERENCED;
    } else {
        pkt->state = PACKET_STATE_ALLOCATED;
    }
}

/* --- Diagnostics --- */
uint32_t packet_pool_capacity(void) { return PACKET_POOL_SIZE; }

uint32_t packet_pool_allocated_count(void) {
    return atomic_load_u32(&diag_allocated_count);
}

uint32_t packet_pool_peak_count(void) {
    return atomic_load_u32(&diag_peak_count);
}

uint32_t packet_pool_exhaustion_count(void) {
    return atomic_load_u32(&diag_exhaustion_count);
}

uint32_t packet_invalid_release_count(void) {
    return atomic_load_u32(&diag_invalid_release_count);
}

uint32_t packet_refcount_error_count(void) {
    return atomic_load_u32(&diag_refcount_error_count);
}

void packet_diagnostics_reset(void) {
    /* Reset only error/exhaustion counters and peak; keep allocated count accurate. */
    diag_exhaustion_count = 0u;
    diag_invalid_release_count = 0u;
    diag_refcount_error_count = 0u;
    diag_peak_count = diag_allocated_count;
}
