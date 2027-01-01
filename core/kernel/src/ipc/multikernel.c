#include "core/multikernel.h"
#include "../../include/atomic.h"
#include "../../include/hal/hal.h"
#include "../../include/kernel_safety.h"
#include "../../include/multicore.h"
#include "../../include/ipc/mk_dispatch.h"
#include "ipc/mk_proto.h"

// @cite The Multikernel: A New OS Architecture for Scalable Multicore Systems
// (Baumann et al., 2009) Barrelfish-inspired URPC messaging and state
// replication
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>


#define MK_MAX_PAYLOAD_WORDS 8U
#define MK_MSG_TYPE_AI_SUGGESTION 1U
#define MK_MAX_CORES (MAX_CPUS < 8U ? MAX_CPUS : 8U)
#ifdef BHARAT_CONFIG_MK_AUX_CHANNELS
#define MK_AUX_CHANNELS ((uint32_t)BHARAT_CONFIG_MK_AUX_CHANNELS)
#else
#define MK_AUX_CHANNELS 8U
#endif

#ifdef BHARAT_CONFIG_MK_RING_CAPACITY
#define MK_DEFAULT_RING_CAPACITY ((uint32_t)BHARAT_CONFIG_MK_RING_CAPACITY)
#else
#define MK_DEFAULT_RING_CAPACITY 32U
#endif

/* One for each ordered pair of CPUs, plus profile-configured auxiliary channels */
#define MK_MAX_CHANNELS (MK_MAX_CORES * (MK_MAX_CORES - 1U) + MK_AUX_CHANNELS)

typedef struct {
  urpc_msg_t backing_buffer[MK_DEFAULT_RING_CAPACITY];
  urpc_ring_t ring;
  mk_channel_t channel;
  uint8_t in_use;
} mk_channel_slot_t;

static mk_channel_slot_t g_channels[MK_MAX_CHANNELS];
static mk_channel_t g_core_channel_matrix[MK_MAX_CORES][MK_MAX_CORES];
static uint8_t g_core_channel_valid[MK_MAX_CORES][MK_MAX_CORES];

static int urpc_ring_config_valid(const urpc_ring_t *ring) {
  return (ring != NULL && ring->buffer != NULL && ring->capacity >= 2U);
}

int urpc_init_ring(urpc_ring_t *ring, urpc_msg_t *buffer_ptr,
                   uint32_t ring_size) {
  if (!ring || !buffer_ptr || ring_size < 2U) {
    return URPC_ERR_INVAL;
  }

  ring->buffer = buffer_ptr;
  ring->capacity = ring_size;
  atomic_store_explicit(&ring->head, 0U, memory_order_relaxed);
  atomic_store_explicit(&ring->tail, 0U, memory_order_relaxed);
  return URPC_SUCCESS;
}

int urpc_send(urpc_ring_t *ring, const urpc_msg_t *msg) {
  if (!urpc_ring_config_valid(ring) || !msg) {
    return URPC_ERR_INVAL;
  }

  if (msg->payload_size > sizeof(msg->payload_data)) {
    return URPC_ERR_INVAL;
  }

  uint32_t head = atomic_load_explicit(&ring->head, memory_order_relaxed);
  uint32_t next_head = (head + 1U) % ring->capacity;

  uint32_t tail = atomic_load_explicit(&ring->tail, memory_order_acquire);
  if (next_head == tail) {
    return URPC_ERR_FULL;
  }

  ring->buffer[head] = *msg;

  atomic_store_explicit(&ring->head, next_head, memory_order_release);

  if (head == tail) {
    return URPC_SUCCESS_WOKE;
  }

  return URPC_SUCCESS;
}

int urpc_receive(urpc_ring_t *ring, urpc_msg_t *out_msg) {
  if (!urpc_ring_config_valid(ring) || !out_msg) {
    return URPC_ERR_INVAL;
  }

  uint32_t tail = atomic_load_explicit(&ring->tail, memory_order_relaxed);

  uint32_t head = atomic_load_explicit(&ring->head, memory_order_acquire);

  if (tail == head) {
    return URPC_ERR_EMPTY;
  }

  *out_msg = ring->buffer[tail];
  uint32_t next_tail = (tail + 1U) % ring->capacity;

  atomic_store_explicit(&ring->tail, next_tail, memory_order_release);

  return URPC_SUCCESS;
}

int mk_boot_secondary_cores(uint32_t core_count) {
  if (core_count > MK_MAX_CORES) {
    return URPC_ERR_INVALID;
  }

  return multicore_boot_secondary_cores(core_count);
}

int mk_init_per_core_channels(uint32_t core_count, uint32_t ring_size) {
  if (core_count == 0U || core_count > MK_MAX_CORES || ring_size < 2U ||
      ring_size > MK_DEFAULT_RING_CAPACITY) {
    return URPC_ERR_INVALID;
  }

  for (uint32_t s = 0; s < core_count; ++s) {
    for (uint32_t r = 0; r < core_count; ++r) {
      if (s == r) {
        g_core_channel_valid[s][r] = 0U;
        continue;
      }

      mk_channel_t *c = &g_core_channel_matrix[s][r];
      mk_channel_slot_t *slot = NULL;
      for (uint32_t i = 0; i < MK_MAX_CHANNELS; ++i) {
        if (g_channels[i].in_use == 0U) {
          slot = &g_channels[i];
          slot->in_use = 1U;
          break;
        }
      }
      if (!slot) {
        return URPC_ERR_FULL;
      }

      if (urpc_init_ring(&slot->ring, slot->backing_buffer, ring_size) !=
          URPC_SUCCESS) {
        return URPC_ERR_INVALID;
      }

      slot->channel.src_core = s;
      slot->channel.dst_core = r;
      slot->channel.urpc_ring = &slot->ring;
      slot->channel.ring_size = ring_size;

      *c = slot->channel;
      g_core_channel_valid[s][r] = 1U;
    }
  }

  return URPC_SUCCESS;
}

int mk_get_channel(uint32_t sender_core, uint32_t receiver_core,
                   mk_channel_t *out_channel) {
  if (!out_channel || sender_core >= MK_MAX_CORES ||
      receiver_core >= MK_MAX_CORES) {
    return URPC_ERR_INVALID;
  }

  if (g_core_channel_valid[sender_core][receiver_core] == 0U) {
    return URPC_ERR_NO_CHANNEL;
  }

  *out_channel = g_core_channel_matrix[sender_core][receiver_core];
  return URPC_SUCCESS;
}

int mk_establish_channel(uint32_t target_core, mk_channel_t *out_channel) {
  if (!out_channel) {
    return URPC_ERR_INVALID;
  }

  if (target_core < MK_MAX_CORES &&
      g_core_channel_valid[0U][target_core] != 0U) {
    *out_channel = g_core_channel_matrix[0U][target_core];
    return URPC_SUCCESS;
  }

  for (uint32_t i = 0; i < MK_MAX_CHANNELS; ++i) {
    if (g_channels[i].in_use == 0U) {
      if (urpc_init_ring(&g_channels[i].ring, g_channels[i].backing_buffer,
                         (uint32_t)BHARAT_ARRAY_SIZE(
                             g_channels[i].backing_buffer)) != URPC_SUCCESS) {
        return URPC_ERR_INVALID;
      }

      g_channels[i].in_use = 1U;
      g_channels[i].channel.src_core = 0U;
      g_channels[i].channel.dst_core = target_core;
      g_channels[i].channel.urpc_ring = &g_channels[i].ring;
      g_channels[i].channel.ring_size = g_channels[i].ring.capacity;

      *out_channel = g_channels[i].channel;
      return URPC_SUCCESS;
    }
  }

  return URPC_ERR_FULL;
}

int mk_send_message(mk_channel_t *channel, uint32_t msg_type, void *payload,
                    uint32_t size) {
  if (!channel) {
    return URPC_ERR_INVALID;
  }

  bh_mk_lane_t lane = BH_MK_LANE_NORMAL;
  if (msg_type == MK_MSG_TYPE_ACK || msg_type == MK_MSG_TYPE_NACK ||
      msg_type == MK_MSG_THREAD_HANDOFF_ACK || msg_type == MK_MSG_THREAD_HANDOFF_NACK ||
      msg_type == MK_MSG_THREAD_LOOKUP_RESP) {
    lane = BH_MK_LANE_CONTROL;
  }

  bh_mk_endpoint_handle_t dest = ((uint64_t)channel->dst_core << 24) | BH_MK_ENDPOINT_LEGACY;

  kstatus_t status = bh_mk_send(BH_MK_ENDPOINT_LEGACY, dest, 0, msg_type, lane, payload, size, NULL);
  if (status == K_OK) {
    return URPC_SUCCESS;
  } else if (status == K_ERR_WOULD_BLOCK) {
    return URPC_ERR_FULL;
  } else {
    return URPC_ERR_INVALID;
  }
}

int mk_poll_messages(mk_channel_t *channel) {
  (void)channel;
  bh_mk_drain_local(64);
  return 0;
}

int mk_msg_pool_init(mk_msg_pool_t *pool, mk_message_slot_t *slots,
                     uint32_t capacity) {
  if (!pool || !slots || capacity == 0U) {
    return URPC_ERR_INVALID;
  }

  pool->slots = slots;
  pool->capacity = capacity;

  for (uint32_t i = 0; i < capacity; ++i) {
    pool->slots[i].in_use = 0U;
    pool->slots[i].msg.type = 0U;
    pool->slots[i].msg.payload_size = 0U;
  }

  return URPC_SUCCESS;
}

urpc_msg_t *mk_msg_alloc(mk_msg_pool_t *pool) {
  if (!pool || !pool->slots || pool->capacity == 0U) {
    return NULL;
  }

  for (uint32_t i = 0; i < pool->capacity; ++i) {
    if (pool->slots[i].in_use == 0U) {
      pool->slots[i].in_use = 1U;
      return &pool->slots[i].msg;
    }
  }

  return NULL;
}

void mk_msg_free(mk_msg_pool_t *pool, urpc_msg_t *msg) {
  if (!pool || !pool->slots || !msg) {
    return;
  }

  for (uint32_t i = 0; i < pool->capacity; ++i) {
    if (&pool->slots[i].msg == msg) {
      pool->slots[i].in_use = 0U;
      pool->slots[i].msg.type = 0U;
      pool->slots[i].msg.payload_size = 0U;
      return;
    }
  }
}
