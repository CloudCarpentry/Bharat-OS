#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "bharat_config.h"
#include "bharat/cpu_local.h"
#include "console/console_buffer.h"
#include "trace/bh_fast_trace.h"
#include "trace/trace.h"

/* Host stubs for trace.c and console_buffer.c */
cpu_local_t g_cpu_locals[MAX_CPUS];

uint32_t hal_cpu_id(void) {
    return 0;
}

cpu_local_t *arch_cpu_local_ptr(void) {
    return &g_cpu_locals[0];
}

void console_log(console_level_t level, const char *fmt, ...) {
    (void)level;
    (void)fmt;
}

static size_t g_replayed_count = 0;
static char g_last_replayed[64];

static size_t mock_backend_write(struct console_backend *backend, const char *data, size_t len) {
    (void)backend;
    g_replayed_count++;
    size_t copy = len < sizeof(g_last_replayed) - 1 ? len : sizeof(g_last_replayed) - 1;
    memcpy(g_last_replayed, data, copy);
    g_last_replayed[copy] = '\0';
    return len;
}

static void test_console_ring_wraparound_and_replay(void) {
    console_buffer_init();
    assert(console_buffer_dropped_count() == 0);

    const int extra = 7;
    for (int i = 0; i < CONSOLE_RING_CAPACITY + extra; i++) {
        console_record_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.level = (i % 2 == 0) ? CONSOLE_LEVEL_INFO : CONSOLE_LEVEL_PANIC;
        snprintf(rec.text, sizeof(rec.text), "rec-%d", i);
        rec.text_len = (console_len_t)strlen(rec.text);
        assert(console_buffer_push(&rec));
    }

    assert(console_buffer_dropped_count() == (uint32_t)extra);

    console_record_t oldest;
    assert(console_buffer_peek_oldest(&oldest, 0));
    char expected[32];
    snprintf(expected, sizeof(expected), "rec-%d", extra);
    assert(strcmp(oldest.text, expected) == 0);
    assert(oldest.seq_no == (uint32_t)extra);

    console_record_t newest;
    assert(console_buffer_peek_oldest(&newest, CONSOLE_RING_CAPACITY - 1));
    snprintf(expected, sizeof(expected), "rec-%d", CONSOLE_RING_CAPACITY + extra - 1);
    assert(strcmp(newest.text, expected) == 0);

    /* Out-of-range logical index fails closed */
    assert(!console_buffer_peek_oldest(&newest, CONSOLE_RING_CAPACITY));

    /* Replay all records */
    console_backend_ops_t ops = { .write = mock_backend_write };
    console_backend_t backend = {
        .name = "mock",
        .enabled = true,
        .ops = &ops,
        .early_ok = true,
        .min_level = CONSOLE_LEVEL_PANIC,
        .caps = CON_CAP_EARLY_BOOT | CON_CAP_RUNTIME,
    };
    g_replayed_count = 0;
    size_t replayed = console_buffer_replay_to_backend(&backend, true);
    assert(replayed == CONSOLE_RING_CAPACITY);
    assert(g_replayed_count == CONSOLE_RING_CAPACITY);
}

static void test_trace_and_fast_trace_rings(void) {
    trace_init();
    assert(g_cpu_locals[0].trace_ring != NULL);

    for (uint32_t i = 0; i < TRACE_BUFFER_SIZE + 5; i++) {
        trace_emit(TRACE_EVENT_CTX_SWITCH, i, i + 1, i + 2);
    }
    trace_ring_t *ring = (trace_ring_t *)g_cpu_locals[0].trace_ring;
    /* Note: trace_ring uses head/tail with 1 sentinel slot, so capacity-1 events fit before dropping */
    assert(ring->dropped == 6);

    bh_fast_trace_init();
    assert(bh_fast_trace_get_overflow_count() == 0);
    for (uint32_t i = 0; i < BHARAT_FAST_TRACE_BUFFER_SIZE + 11; i++) {
        bh_fast_trace_emit(i + 1, i, 0, 0);
    }
    assert(bh_fast_trace_get_overflow_count() == 11);

    bh_trace_record_t snap[32];
    size_t got = bh_fast_trace_snapshot(snap, 32);
    assert(got == 32);
    assert(snap[0].arg0 == 11);
}

int main(void) {
    test_console_ring_wraparound_and_replay();
    test_trace_and_fast_trace_rings();
    printf("All diagnostic ring tests passed (console=%d, trace=%d, fast_trace=%d).\n",
           CONSOLE_RING_CAPACITY, TRACE_BUFFER_SIZE, BHARAT_FAST_TRACE_BUFFER_SIZE);
    return 0;
}
