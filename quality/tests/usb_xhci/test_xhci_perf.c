// SPDX-License-Identifier: MIT
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "xhci_event.h"
#include "xhci_ring.h"
#include "xhci_transaction.h"
#include "xhci_trb.h"
#include "xhci_transfer.h"

static bh_xhci_trb_t g_ring_trbs[BH_XHCI_MAX_RING_TRBS];
static uint8_t g_ring_active[BH_XHCI_MAX_RING_TRBS];
static bh_xhci_trb_t g_ev_storage[256];
static bh_xhci_transaction_t g_tx_entries[BH_XHCI_TX_MAX_CAPACITY];
static volatile uint64_t g_sink = 0u;
static uint64_t g_clock_now = 0u;

static uint64_t host_now_ns(void)
{
    struct timespec ts;
    assert(clock_gettime(CLOCK_MONOTONIC, &ts) == 0);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static uint64_t fake_now_ns(void *ctx)
{
    (void)ctx;
    return g_clock_now;
}

static void report_rate(const char *label, uint64_t ops, uint64_t elapsed_ns)
{
    double seconds = (double)elapsed_ns / 1e9;
    double rate = (seconds > 0.0) ? ((double)ops / seconds) : 0.0;
    double ns_per_op = (ops > 0u) ? ((double)elapsed_ns / (double)ops) : 0.0;
    printf("PERF %-32s ops=%llu elapsed_ns=%llu rate_ops_s=%.0f ns_per_op=%.2f\n",
           label, (unsigned long long)ops, (unsigned long long)elapsed_ns,
           rate, ns_per_op);
}

static void bench_trb_construction(void)
{
    const uint64_t ops = 500000u;
    uint64_t t0;
    uint64_t t1;
    bh_xhci_normal_trb_t n;
    bh_xhci_trb_t trb;

    memset(&n, 0, sizeof(n));
    n.data_buffer = 0x500000ull;
    n.length = 512u;
    n.interrupter_target = 1u;
    n.ioc = true;
    t0 = host_now_ns();
    for (uint64_t i = 0u; i < ops; i++) {
        n.data_buffer = 0x500000ull + ((i & 0xFFFu) << 4u);
        n.length = (uint32_t)(i % (BH_XHCI_MAX_TRANSFER_LENGTH + 1u));
        assert(bh_xhci_trb_encode_normal(&n, (uint8_t)(i & 1u), &trb) ==
               BH_XHCI_OK);
        g_sink += trb.bytes[0];
    }
    t1 = host_now_ns();
    report_rate("trb_construct_normal", ops, t1 - t0);
}

static void bench_ring_submission(void)
{
    bh_xhci_ring_t ring;
    bh_xhci_ring_config_t cfg;
    bh_xhci_trb_t trb;
    bh_xhci_td_t td;
    const uint64_t ops = 200000u;
    uint64_t t0;
    uint64_t t1;

    memset(&cfg, 0, sizeof(cfg));
    cfg.trbs = g_ring_trbs;
    cfg.slot_active = g_ring_active;
    cfg.dma_base = 0x100000ull;
    cfg.trb_count = 256u;
    cfg.kind = BH_XHCI_RING_COMMAND;
    assert(bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_OK);
    {
        bh_xhci_enable_slot_trb_t en;
        memset(&en, 0, sizeof(en));
        en.slot_type = 1u;
        assert(bh_xhci_trb_encode_enable_slot(&en, 0u, &trb) == BH_XHCI_OK);
    }
    t0 = host_now_ns();
    for (uint64_t i = 0u; i < ops; i++) {
        assert(bh_xhci_ring_submit_trb(&ring, &trb, &td) == BH_XHCI_OK);
        assert(bh_xhci_ring_retire_td(&ring, &td) == BH_XHCI_OK);
    }
    t1 = host_now_ns();
    report_rate("command_ring_submit_retire", ops, t1 - t0);

    cfg.kind = BH_XHCI_RING_TRANSFER;
    assert(bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_OK);
    assert(bh_xhci_prepare_bulk(0x500000ull, 512u, true, 1u, &trb) ==
           BH_XHCI_OK);
    t0 = host_now_ns();
    for (uint64_t i = 0u; i < ops; i++) {
        assert(bh_xhci_ring_submit_trb(&ring, &trb, &td) == BH_XHCI_OK);
        assert(bh_xhci_ring_retire_td(&ring, &td) == BH_XHCI_OK);
    }
    t1 = host_now_ns();
    report_rate("transfer_ring_submit_retire", ops, t1 - t0);
}

static void bench_event_consumption(void)
{
    bh_xhci_event_segment_t seg;
    bh_xhci_event_ring_config_t cfg;
    bh_xhci_event_ring_t ring;
    const uint64_t ops = 200000u;
    uint32_t prod_idx = 0u;
    uint8_t prod_cycle = 1u;
    uint64_t t0;
    uint64_t t1;
    bh_xhci_trb_t template;
    bh_xhci_transfer_event_t te;

    memset(&seg, 0, sizeof(seg));
    seg.dma_base = 0x300000ull;
    seg.storage = g_ev_storage;
    seg.trb_count = 256u;
    memset(&cfg, 0, sizeof(cfg));
    cfg.segments = &seg;
    cfg.segment_count = 1u;
    assert(bh_xhci_event_ring_init(&ring, &cfg) == BH_XHCI_OK);

    memset(&te, 0, sizeof(te));
    te.trb_pointer = 0x200000ull;
    te.completion_code = BH_XHCI_CC_SUCCESS;
    te.slot_id = 1u;
    te.endpoint_id = 1u;
    assert(bh_xhci_trb_encode_transfer_event(&te, 0u, &template) ==
           BH_XHCI_OK);

    t0 = host_now_ns();
    for (uint64_t i = 0u; i < ops; i++) {
        bh_xhci_event_t ev;
        uint32_t count = 0u;
        bh_xhci_trb_t trb = template;
        bh_xhci_trb_set_cycle(&trb, prod_cycle);
        g_ev_storage[prod_idx] = trb;
        prod_idx++;
        if (prod_idx >= 256u) {
            prod_idx = 0u;
            prod_cycle ^= 1u;
        }
        assert(bh_xhci_event_ring_poll(&ring, 1u, &ev, &count) == BH_XHCI_OK);
        assert(count == 1u);
        assert(ev.decode_status == BH_XHCI_OK);
        g_sink += ev.u.transfer.trb_pointer;
        /* Consumer wraps one iteration behind the producer write above. */
        if (ring.events_consumed + 32u < ops) {
            /* keep producer from running more than one lap ahead */
            assert(ring.events_consumed == i + 1u);
        }
    }
    t1 = host_now_ns();
    report_rate("event_consume_decode", ops, t1 - t0);
}

static void bench_transaction_lookup(void)
{
    bh_xhci_tx_manager_t mgr;
    bh_xhci_tx_manager_config_t cfg;
    bh_xhci_clock_ops_t clock;
    const uint64_t lookups = 500000u;
    uint64_t id = 0u;
    uint64_t t0;
    uint64_t t1;

    memset(&clock, 0, sizeof(clock));
    clock.now_ns = fake_now_ns;
    memset(&cfg, 0, sizeof(cfg));
    cfg.entries = g_tx_entries;
    cfg.capacity = BH_XHCI_TX_MAX_CAPACITY;
    cfg.clock = &clock;
    assert(bh_xhci_tx_init(&mgr, &cfg) == BH_XHCI_OK);

    for (uint32_t i = 0u; i < 128u; i++) {
        bh_xhci_tx_params_t p;
        memset(&p, 0, sizeof(p));
        p.kind = BH_XHCI_TX_KIND_TRANSFER;
        p.slot_id = 1u;
        p.endpoint_id = 1u;
        p.length = 64u;
        p.buffer_dma = 0x500000ull;
        assert(bh_xhci_tx_begin(&mgr, &p, &id) == BH_XHCI_OK);
        assert(bh_xhci_tx_mark_submitted(
                   &mgr, id, 0x200000ull + (uint64_t)i * 16u) == BH_XHCI_OK);
    }
    {
        const bh_xhci_transaction_t *probe = bh_xhci_tx_find(&mgr, 64u);
        assert(probe != NULL);
    }
    t0 = host_now_ns();
    for (uint64_t i = 0u; i < lookups; i++) {
        const bh_xhci_transaction_t *tx =
            bh_xhci_tx_find(&mgr, 64u);
        assert(tx != NULL);
        g_sink += tx->id;
    }
    t1 = host_now_ns();
    report_rate("transaction_find_active", lookups, t1 - t0);
    for (uint32_t i = 0u; i < 128u; i++) {
        const bh_xhci_transaction_t *tx = bh_xhci_tx_find(&mgr, (uint64_t)i + 1u);
        assert(tx != NULL);
        assert(bh_xhci_tx_cancel(&mgr, tx->id) == BH_XHCI_IN_PROGRESS);
        assert(bh_xhci_tx_ack_cancel(&mgr, tx->id, BH_XHCI_OK) == BH_XHCI_OK);
        assert(bh_xhci_tx_release(&mgr, tx->id) == BH_XHCI_OK);
    }
    assert(bh_xhci_tx_active_count(&mgr) == 0u);
}

static void report_memory(void)
{
    static const uint32_t ring_sizes[4] = { 16u, 64u, 256u, 1024u };
    printf("MEM sizeof(bh_xhci_trb_t)=%zu\n", sizeof(bh_xhci_trb_t));
    printf("MEM sizeof(bh_xhci_trb_t)*? ring metadata: bh_xhci_ring_t=%zu\n",
           sizeof(bh_xhci_ring_t));
    printf("MEM sizeof(bh_xhci_ring_config_t)=%zu\n",
           sizeof(bh_xhci_ring_config_t));
    printf("MEM sizeof(bh_xhci_td_t)=%zu sizeof(bh_xhci_td_builder_t)=%zu\n",
           sizeof(bh_xhci_td_t), sizeof(bh_xhci_td_builder_t));
    printf("MEM sizeof(bh_xhci_transaction_t)=%zu\n",
           sizeof(bh_xhci_transaction_t));
    printf("MEM sizeof(bh_xhci_tx_manager_t)=%zu\n",
           sizeof(bh_xhci_tx_manager_t));
    printf("MEM sizeof(bh_xhci_event_ring_t)=%zu sizeof(bh_xhci_event_t)=%zu\n",
           sizeof(bh_xhci_event_ring_t), sizeof(bh_xhci_event_t));
    for (uint32_t i = 0u; i < 4u; i++) {
        uint32_t n = ring_sizes[i];
        uint64_t trb_bytes = (uint64_t)n * sizeof(bh_xhci_trb_t);
        uint64_t bitmap_bytes = (uint64_t)n;
        uint64_t total = (uint64_t)sizeof(bh_xhci_ring_t) + trb_bytes +
                         bitmap_bytes;
        printf("MEM ring trbs=%u trb_bytes=%llu slot_bitmap=%llu ring_struct=%zu total=%llu\n",
               n, (unsigned long long)trb_bytes,
               (unsigned long long)bitmap_bytes, sizeof(bh_xhci_ring_t),
               (unsigned long long)total);
    }
}

int main(void)
{
    bench_trb_construction();
    bench_ring_submission();
    bench_event_consumption();
    bench_transaction_lookup();
    report_memory();
    printf("SINK=%llu\n", (unsigned long long)g_sink);
    printf("PASS: test_xhci_perf (host-only measurements, not hardware performance)\n");
    return 0;
}
