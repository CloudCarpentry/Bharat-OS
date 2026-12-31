#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/**
 * @file packet.h
 * @brief Common packet abstractions for Bharat-OS.
 *
 * Defines the buffer descriptor structure, ownership, headroom, tailroom,
 * and future flags for checksum offloads.
 *
 * Ownership contract (BH-NET-P0-002A):
 *   - packet_alloc() returns a descriptor with refcount == 1.
 *   - packet_ref() acquires an additional reference.
 *   - packet_unref() releases one reference; final destruction happens when
 *     the reference count reaches zero.
 *   - packet_free() releases the caller's reference and performs final
 *     destruction only when the reference count reaches zero. It does NOT
 *     force-free a shared (refcount > 1) buffer.
 *
 * Lifecycle: FREE -> ALLOCATED -> REFERENCED -> RELEASED -> FREE
 *
 * Limitation: raw pointers cannot detect stale ownership after a descriptor
 * has been reallocated. A pointer captured before release and used after the
 * slot is reused is indistinguishable from a valid pointer. Callers must not
 * retain and reuse released pointers; a compatible generation/cookie
 * mechanism would be required for that and is proposed separately.
 */

// Packet flags
#define PACKET_FLAG_RX_CSUM_VALID   (1 << 0)
#define PACKET_FLAG_TX_CSUM_REQ     (1 << 1)
#define PACKET_FLAG_BCAST           (1 << 2)
#define PACKET_FLAG_MCAST           (1 << 3)
#define PACKET_FLAG_VLAN            (1 << 4)
#define PACKET_FLAG_DMA_MAPPED     (1 << 5)

#define PACKET_POOL_SIZE 256
#define PACKET_BUFFER_SIZE 2048
#define DEFAULT_HEADROOM 256

typedef enum {
    PACKET_STATE_FREE = 0,
    PACKET_STATE_ALLOCATED = 1,
    PACKET_STATE_REFERENCED = 2,
    PACKET_STATE_RELEASED = 3
} packet_state_t;

/**
 * @brief A packet buffer descriptor.
 */
typedef struct packet_buf_s {
    uint8_t *data;
    uint16_t head_len;
    uint16_t tail_len;
    uint32_t total_len;
    uint32_t data_len;
    uint32_t flags;

    volatile uint32_t refcount;
    struct packet_buf_s *next;

    void *owner_ctx;

    // Lifecycle / safety state (BH-NET-P0-002A)
    volatile packet_state_t state;
    volatile uint32_t magic;
} packet_buf_t;

// Aliases
typedef packet_state_t bh_packet_state_t;

// Basic initialization contract
void libpacket_init(void);

// Allocate a packet buffer from the pool (NULL when exhausted)
packet_buf_t *packet_alloc(void);

// Release one reference; final destruction when refcount reaches zero
void packet_free(packet_buf_t *pkt);

// Increment refcount (overflow-protected)
void packet_ref(packet_buf_t *pkt);

// Decrement refcount; free when zero
void packet_unref(packet_buf_t *pkt);

// --- Diagnostics (lightweight, optional counters) ---
uint32_t packet_pool_capacity(void);
uint32_t packet_pool_allocated_count(void);
uint32_t packet_pool_peak_count(void);
uint32_t packet_pool_exhaustion_count(void);
uint32_t packet_invalid_release_count(void);
uint32_t packet_refcount_error_count(void);

// Reset diagnostic counters (does not free buffers)
void packet_diagnostics_reset(void);

// --- Aliases for common naming variants ---
#define packet_allocated_count packet_pool_allocated_count
#define packet_pool_used packet_pool_allocated_count
#define packet_pool_in_use packet_pool_allocated_count
#define packet_pool_used_count packet_pool_allocated_count
#define packet_pool_free_count() (PACKET_POOL_SIZE - packet_pool_allocated_count())
#define packet_peak_allocated packet_pool_peak_count
#define packet_peak_count packet_pool_peak_count
#define packet_pool_peak packet_pool_peak_count
#define packet_exhaustion_count packet_pool_exhaustion_count
#define packet_pool_exhaustions packet_pool_exhaustion_count
#define packet_pool_exhausted_count packet_pool_exhaustion_count
#define packet_invalid_free_count packet_invalid_release_count
#define packet_bad_free_count packet_invalid_release_count
#define packet_refcount_errors packet_refcount_error_count
#define packet_refcount_error_count_alias packet_refcount_error_count
#define packet_state_of(pkt) ((pkt) ? (pkt)->state : PACKET_STATE_FREE)
