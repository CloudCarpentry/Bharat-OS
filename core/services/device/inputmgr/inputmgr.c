#include "inputmgr/inputmgr.h"

#include <bharat/uapi/input/input_service.h>

#define BHARAT_MAX_INPUT_DEVS 8

static bharat_input_device_t *g_input_devs[BHARAT_MAX_INPUT_DEVS];
static uint32_t g_num_input_devs = 0;

static bh_input_event_t g_input_ring[INPUTMGR_RING_CAPACITY];
static uint32_t g_ring_head = 0;
static uint32_t g_ring_tail = 0;
static uint32_t g_ring_count = 0;

static bh_inputmgr_counters_t g_counters;

// Simple spinlock for synchronizing concurrent enqueues, drains, and coalescing.
static int g_ring_lock = 0;

static inline void ring_lock(void) {
    while (__atomic_test_and_set(&g_ring_lock, __ATOMIC_ACQUIRE)) {
        // Spin
    }
}

static inline void ring_unlock(void) {
    __atomic_clear(&g_ring_lock, __ATOMIC_RELEASE);
}

void inputmgr_init(void) {
    g_num_input_devs = 0;
    __builtin_memset(g_input_devs, 0, sizeof(g_input_devs));
    bh_inputmgr_reset();
}

void bh_inputmgr_reset(void) {
    ring_lock();
    g_ring_head = 0;
    g_ring_tail = 0;
    g_ring_count = 0;
    __builtin_memset(g_input_ring, 0, sizeof(g_input_ring));
    __builtin_memset(&g_counters, 0, sizeof(g_counters));
    ring_unlock();
}

const bh_inputmgr_counters_t *bh_inputmgr_get_counters(void) {
    return &g_counters;
}

static bool is_movement(uint16_t type, uint16_t code) {
    return type == BH_INPUT_EVENT_RELATIVE || type == BH_INPUT_EVENT_ABSOLUTE ||
           (type == BH_INPUT_EVENT_TOUCH && BH_INPUT_TOUCH_PART(code) != BH_INPUT_TOUCH_DOWN);
}

int bh_inputmgr_enqueue(uint32_t device_id, uint16_t type, uint16_t code, int32_t value) {
    ring_lock();

    // Merge movement with the movement since the last key, button or touch. The axes and the
    // fingers alternate, so the last event alone is often another one.
    for (uint32_t i = 1; is_movement(type, code) && i <= g_ring_count; ++i) {
        bh_input_event_t *queued =
            &g_input_ring[(g_ring_tail + INPUTMGR_RING_CAPACITY - i) % INPUTMGR_RING_CAPACITY];
        if (!is_movement(queued->type, queued->code)) break;
        if (queued->device_id != device_id || queued->type != type || queued->code != code) continue;
        const int64_t sum = type == BH_INPUT_EVENT_RELATIVE ? (int64_t)queued->value + value : value;
        queued->value = sum > INT32_MAX ? INT32_MAX : sum < INT32_MIN ? INT32_MIN : (int32_t)sum;
        ring_unlock();
        return 0; // Coalesced successfully
    }

    if (g_ring_count >= INPUTMGR_RING_CAPACITY) {
        g_counters.overflow_count++;
        ring_unlock();
        return -1; // Dropped
    }

    bh_input_event_t ev;
    // Real clock placeholder or monotonic ticks can be simulated
    ev.timestamp_ticks = g_counters.sequence;
    ev.device_id = device_id;
    ev.type = type;
    ev.code = code;
    ev.value = value;
    ev.sequence = (uint32_t)g_counters.sequence++;

    g_input_ring[g_ring_tail] = ev;

    g_ring_tail = (g_ring_tail + 1) % INPUTMGR_RING_CAPACITY;
    g_ring_count++;

    if (g_ring_count > g_counters.high_water_mark) {
        g_counters.high_water_mark = g_ring_count;
    }

    ring_unlock();
    return 0;
}

int bh_inputmgr_drain(bh_input_event_t *out_events, int max_events) {
    if (!out_events || max_events <= 0) return 0;

    ring_lock();
    int drained = 0;

    while (drained < max_events && g_ring_count > 0) {
        out_events[drained] = g_input_ring[g_ring_head];
        g_ring_head = (g_ring_head + 1) % INPUTMGR_RING_CAPACITY;
        g_ring_count--;
        drained++;
    }

    ring_unlock();
    return drained;
}

int bharat_input_register(bharat_input_device_t *dev) {
    if (!dev) {
        return -1;
    }

    // Input registration doesn't strictly need the ring lock, but to protect `g_num_input_devs`:
    ring_lock();
    if (g_num_input_devs >= BHARAT_MAX_INPUT_DEVS) {
        ring_unlock();
        return -2;
    }

    dev->id = g_num_input_devs;
    g_input_devs[g_num_input_devs++] = dev;

    if (dev->ops && dev->ops->open) {
        dev->ops->open(dev);
    }

    g_counters.reset_count++;
    ring_unlock();
    return 0;
}

void bharat_input_report_event(bharat_input_device_t *dev, uint16_t type, uint16_t code, int32_t value) {
    if (!dev) return;
    bh_inputmgr_enqueue(dev->id, type, code, value);
}

void bharat_input_sync(bharat_input_device_t *dev) {
    if (!dev) return;
    bh_inputmgr_enqueue(dev->id, 0, 0, 0); // EV_SYN == 0
}
