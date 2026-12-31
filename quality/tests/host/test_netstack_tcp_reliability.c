#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "checksum.h"
#include "ipv4.h"
#include "netbuf.h"
#include "netstack_ipc.h"
#include "socket_table.h"
#include "tcp.h"

int arp_resolve(uint32_t ip, uint8_t *mac) { (void)ip; (void)mac; return -1; }
int ethernet_tx(netbuf_t *nb, const uint8_t *dst_mac, uint16_t proto) {
    (void)nb;
    (void)dst_mac;
    (void)proto;
    return -1;
}

static const uint32_t LOOP_IP = IPV4_ADDR(127, 0, 0, 1);
static const uint32_t LOCAL_IP = IPV4_ADDR(10, 0, 2, 15);
static const uint8_t TEST_SECRET[16] = {
    0x19, 0x28, 0x37, 0x46, 0x55, 0x64, 0x73, 0x82,
    0x91, 0xA0, 0xAF, 0xBE, 0xCD, 0xDC, 0xEB, 0xFA
};

static uint64_t g_now_ms = 1000ULL;
static uint64_t fake_clock_ms(void *ctx) { (void)ctx; return g_now_ms; }

typedef struct {
    netbuf_t nb;
    uint32_t src_ip;
    uint32_t dst_ip;
} captured_seg_t;

#define CAP_QUEUE_MAX 128
typedef struct {
    captured_seg_t items[CAP_QUEUE_MAX];
    int head;
    int tail;
    int count;
} cap_queue_t;
static cap_queue_t g_q;

static void cap_reset(void) { memset(&g_q, 0, sizeof(g_q)); }

static int cap_hook(netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip, void *ctx) {
    (void)ctx;
    if (g_q.count >= CAP_QUEUE_MAX) {
        return -1;
    }
    captured_seg_t *slot = &g_q.items[g_q.tail];
    slot->nb = *nb;
    slot->src_ip = src_ip;
    slot->dst_ip = dst_ip;
    g_q.tail = (g_q.tail + 1) % CAP_QUEUE_MAX;
    g_q.count++;
    return 0;
}

static captured_seg_t cap_pop(void) {
    assert(g_q.count > 0);
    captured_seg_t item = g_q.items[g_q.head];
    g_q.head = (g_q.head + 1) % CAP_QUEUE_MAX;
    g_q.count--;
    return item;
}

static tcphdr_t *seg_hdr(captured_seg_t *s) {
    return (tcphdr_t *)netbuf_data(&s->nb);
}

static uint16_t seg_payload_len(captured_seg_t *s) {
    uint32_t total = (uint32_t)netbuf_len(&s->nb);
    uint32_t hdr = (uint32_t)seg_hdr(s)->doff * 4u;
    assert(total >= hdr);
    return (uint16_t)(total - hdr);
}

static const uint8_t *seg_payload(captured_seg_t *s) {
    return (const uint8_t *)netbuf_data(&s->nb) + (uint32_t)seg_hdr(s)->doff * 4u;
}

static void build_tcp_seg(netbuf_t *nb, uint32_t src_ip, uint16_t src_port,
                          uint32_t dst_ip, uint16_t dst_port,
                          uint32_t seq, uint32_t ack, uint8_t flags, uint16_t wnd,
                          const uint8_t *payload, uint16_t payload_len) {
    netbuf_init(nb);
    if (payload_len > 0u) {
        uint8_t *p = netbuf_put(nb, payload_len);
        assert(p != NULL);
        memcpy(p, payload, payload_len);
    }
    tcphdr_t *h = (tcphdr_t *)netbuf_push(nb, sizeof(tcphdr_t));
    assert(h != NULL);
    memset(h, 0, sizeof(tcphdr_t));
    h->source = bnet_htons(src_port);
    h->dest = bnet_htons(dst_port);
    h->seq = bnet_htonl(seq);
    h->ack_seq = bnet_htonl(ack);
    h->doff = 5;
    h->fin = (flags & TCP_FLAG_FIN) ? 1u : 0u;
    h->syn = (flags & TCP_FLAG_SYN) ? 1u : 0u;
    h->rst = (flags & TCP_FLAG_RST) ? 1u : 0u;
    h->psh = (flags & TCP_FLAG_PSH) ? 1u : 0u;
    h->ack = (flags & TCP_FLAG_ACK) ? 1u : 0u;
    h->window = bnet_htons(wnd);
    h->check = 0;
    h->check = net_csum_tcp_ipv4(h, netbuf_len(nb), src_ip, dst_ip);
}

static void inject_seg(uint32_t src_ip, uint16_t src_port,
                       uint32_t dst_ip, uint16_t dst_port,
                       uint32_t seq, uint32_t ack, uint8_t flags, uint16_t wnd,
                       const uint8_t *payload, uint16_t payload_len) {
    netbuf_t nb;
    build_tcp_seg(&nb, src_ip, src_port, dst_ip, dst_port,
                  seq, ack, flags, wnd, payload, payload_len);
    assert(tcp_rx(&nb, src_ip, dst_ip) == 0);
}

static void setup_with_clock(uint64_t start_ms) {
    socket_table_init();
    g_now_ms = start_ms;
    tcp_set_clock(fake_clock_ms, NULL);
    tcp_set_isn_seed(0x30000000u);
    tcp_set_isn_secret(TEST_SECRET);
    tcp_set_output_hook(cap_hook, NULL);
    ipv4_set_local_ip(LOCAL_IP);
    netstack_ipc_init();
    cap_reset();
}

typedef struct {
    int client;
    int server;
    uint16_t cport;
    uint16_t sport;
} pair_t;

/* Establish a raw client/server pair with explicit advertised windows. */
static void establish_pair_ex(pair_t *p, uint16_t cport, uint16_t sport,
                              uint16_t client_wnd, uint16_t server_wnd) {
    memset(p, 0, sizeof(*p));
    p->cport = cport;
    p->sport = sport;

    int server = socket_create();
    int client = socket_create();
    assert(server >= 0 && client >= 0);
    assert(socket_bind(server, LOOP_IP, sport) == 0);
    assert(socket_bind(client, LOOP_IP, cport) == 0);
    socket_t *srv = socket_get(server);
    socket_t *cli = socket_get(client);
    assert(srv && cli);
    srv->tcp_window = server_wnd;
    cli->tcp_window = client_wnd;

    assert(tcp_listen(server) == 0);
    assert(tcp_connect(client, LOOP_IP, sport) == 0);
    assert(g_q.count == 1u);
    captured_seg_t syn = cap_pop();
    assert(seg_hdr(&syn)->syn == 1u);
    assert(tcp_rx(&syn.nb, syn.src_ip, syn.dst_ip) == 0);

    assert(g_q.count == 1u);
    captured_seg_t synack = cap_pop();
    assert(tcp_rx(&synack.nb, synack.src_ip, synack.dst_ip) == 0);
    assert(tcp_get_state(client) == TCP_STATE_ESTABLISHED);

    assert(g_q.count == 1u);
    captured_seg_t ack = cap_pop();
    assert(tcp_rx(&ack.nb, ack.src_ip, ack.dst_ip) == 0);

    int child = tcp_accept(server);
    assert(child >= 0);
    assert(tcp_get_state(child) == TCP_STATE_ESTABLISHED);
    assert(g_q.count == 0);

    p->client = client;
    p->server = child;
}

static void establish_pair(pair_t *p, uint16_t cport, uint16_t sport) {
    establish_pair_ex(p, cport, sport, 8192u, 8192u);
}

static void peer_ack(const pair_t *p, uint32_t ack, uint16_t wnd) {
    socket_t *srv = socket_get(p->server);
    assert(srv != NULL);
    inject_seg(LOOP_IP, p->sport, LOOP_IP, p->cport,
               srv->tcp_seq, ack, TCP_FLAG_ACK, wnd, NULL, 0);
}

static void peer_rst(const pair_t *p) {
    socket_t *srv = socket_get(p->server);
    socket_t *cli = socket_get(p->client);
    assert(srv && cli);
    inject_seg(LOOP_IP, p->sport, LOOP_IP, p->cport,
               srv->tcp_seq, cli->tcp_seq, TCP_FLAG_RST | TCP_FLAG_ACK, 0u, NULL, 0);
}

/* Start a clean RTT estimator on a pair. */
static void fresh_estimator(pair_t *p, uint32_t initial_rto_ms, uint8_t retries) {
    assert(tcp_set_retx_config(p->client, initial_rto_ms, retries) == 0);
    tcp_diagnostics_reset();
}

/* 1. RFC 6298 SRTT/RTTVAR/RTO across changing latencies. */
static void test_rtt_estimator_across_latency_changes(void) {
    setup_with_clock(1000ULL);
    pair_t p;
    establish_pair(&p, 40001u, 8080u);
    fresh_estimator(&p, TCP_INITIAL_RTO_MS, 8u);

    uint8_t data[10];
    memset(data, 'r', sizeof(data));
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 10u) == TCP_TX_OK);
    cap_pop();
    g_now_ms += 100u;
    peer_ack(&p, seq0 + 10u, 8192u);

    tcp_rtt_diagnostics_t rt;
    assert(tcp_get_rtt_diagnostics(p.client, &rt) == 0);
    assert(rt.samples == 1u && rt.rejected_samples == 0u);
    assert(rt.srtt_ms == 100u);
    assert(rt.rttvar_ms == 50u);
    assert(rt.rto_ms == 300u);

    /* Second sample 200 ms: SRTT=(7*100+200)/8=112.5, RTTVAR=(3*50+100)/4=62.5. */
    seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 10u) == TCP_TX_OK);
    cap_pop();
    g_now_ms += 200u;
    peer_ack(&p, seq0 + 10u, 8192u);
    assert(tcp_get_rtt_diagnostics(p.client, &rt) == 0);
    assert(rt.samples == 2u && rt.rejected_samples == 0u);
    assert(rt.srtt_ms == 113u);
    assert(rt.rttvar_ms == 63u);
    assert(rt.rto_ms == 363u);

    /* Third sample 50 ms lowers the estimate again. */
    seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 10u) == TCP_TX_OK);
    cap_pop();
    g_now_ms += 50u;
    peer_ack(&p, seq0 + 10u, 8192u);
    assert(tcp_get_rtt_diagnostics(p.client, &rt) == 0);
    assert(rt.samples == 3u && rt.rejected_samples == 0u);
    assert(rt.srtt_ms == 105u);
    assert(rt.rttvar_ms == 63u);
    assert(rt.rto_ms == 355u);

    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.rtt_samples == 3u);
    assert(td.rtt_samples_rejected == 0u);
    assert(td.current_rto_ms >= rt.rto_ms);
    printf("PASS: test_rtt_estimator_across_latency_changes\n");
}

/* 2. Karn's algorithm rejects samples from retransmitted segments. */
static void test_karn_rejects_retransmitted_sample(void) {
    setup_with_clock(2000ULL);
    pair_t p;
    establish_pair(&p, 40002u, 8081u);
    fresh_estimator(&p, TCP_INITIAL_RTO_MS, 8u);

    uint8_t data[10];
    memset(data, 'k', sizeof(data));
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 10u) == TCP_TX_OK);
    cap_pop(); /* Drop original data segment. */

    g_now_ms = 2200ULL;
    assert(tcp_timer_tick() == 1);
    assert(g_q.count == 1u);
    captured_seg_t retx = cap_pop();
    assert(seg_payload_len(&retx) == 10u);
    assert(memcmp(seg_payload(&retx), data, 10u) == 0);

    /* ACK arrives after retransmission: ambiguous RTT, reject the sample. */
    g_now_ms = 2250ULL;
    peer_ack(&p, seq0 + 10u, 8192u);
    tcp_rtt_diagnostics_t rt;
    assert(tcp_get_rtt_diagnostics(p.client, &rt) == 0);
    assert(rt.samples == 0u);
    assert(rt.rejected_samples == 1u);
    assert(rt.srtt_ms == 0u && rt.rttvar_ms == 0u);
    assert(rt.retransmissions == 1u);
    assert(rt.rto_ms == TCP_INITIAL_RTO_MS);

    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.rtt_samples == 0u);
    assert(td.rtt_samples_rejected == 1u);
    assert(td.retransmissions == 1u);
    assert(td.timeout_events == 0u);

    /* A later unretransmitted segment produces a valid sample. */
    g_now_ms = 3000ULL;
    seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 10u) == TCP_TX_OK);
    cap_pop();
    g_now_ms = 3100ULL;
    peer_ack(&p, seq0 + 10u, 8192u);
    assert(tcp_get_rtt_diagnostics(p.client, &rt) == 0);
    assert(rt.samples == 1u && rt.rejected_samples == 1u);
    assert(rt.srtt_ms == 100u && rt.rttvar_ms == 50u && rt.rto_ms == 300u);
    printf("PASS: test_karn_rejects_retransmitted_sample\n");
}

/* 3. Exponential backoff, ACK recovery, reset recovery, timeout events. */
static void test_backoff_recovery_and_reset(void) {
    setup_with_clock(4000ULL);
    pair_t p;
    establish_pair(&p, 40003u, 8082u);
    fresh_estimator(&p, TCP_INITIAL_RTO_MS, 8u);

    uint8_t data[10];
    memset(data, 'b', sizeof(data));
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 10u) == TCP_TX_OK);
    cap_pop();

    g_now_ms = 4200ULL;
    assert(tcp_timer_tick() == 1);
    cap_pop();
    assert(socket_get(p.client)->tcp_rto_ms == 400u);
    uint64_t deadline = 0;
    assert(tcp_next_timer_deadline(&deadline) == 1);
    assert(deadline == 4600ULL);

    g_now_ms = 4600ULL;
    assert(tcp_timer_tick() == 1);
    cap_pop();
    assert(socket_get(p.client)->tcp_rto_ms == 800u);
    assert(tcp_next_timer_deadline(&deadline) == 1);
    assert(deadline == 5400ULL);

    /* Valid ACK clears backoff for future sends without changing entry data. */
    g_now_ms = 5500ULL;
    peer_ack(&p, seq0 + 10u, 8192u);
    tcp_rtt_diagnostics_t rt;
    assert(tcp_get_rtt_diagnostics(p.client, &rt) == 0);
    assert(rt.rejected_samples == 1u);
    assert(rt.rto_ms == TCP_INITIAL_RTO_MS);
    assert(socket_get(p.client)->tcp_rto_ms == TCP_INITIAL_RTO_MS);

    seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 10u) == TCP_TX_OK);
    cap_pop();
    assert(tcp_next_timer_deadline(&deadline) == 1);
    assert(deadline == 5700ULL);

    /* Connection reset restores the estimator and base RTO. */
    g_now_ms = 6000ULL;
    peer_ack(&p, seq0 + 10u, 8192u);
    seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 10u) == TCP_TX_OK);
    cap_pop();
    peer_rst(&p);
    assert(tcp_get_state(p.client) == TCP_STATE_CLOSED);
    assert(socket_get(p.client)->tcp_rto_ms == TCP_INITIAL_RTO_MS);
    assert(socket_get(p.client)->tcp_srtt_q8 == 0u);
    assert(socket_get(p.client)->tcp_rttvar_q8 == 0u);
    assert(socket_get(p.client)->tcp_rtt_valid == 0u);

    /* Retry-limit timeout increments the bounded timeout event counter. */
    setup_with_clock(7000ULL);
    establish_pair(&p, 40004u, 8083u);
    assert(tcp_set_retx_config(p.client, 100u, 1u) == 0);
    tcp_diagnostics_reset();
    uint8_t one = 't';
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, &one, 1u) == TCP_TX_OK);
    cap_pop();
    g_now_ms = 7100ULL;
    assert(tcp_timer_tick() == 1);
    assert(g_q.count == 1u);
    cap_pop();
    g_now_ms = 7300ULL;
    assert(tcp_timer_tick() == 1);
    assert(tcp_get_state(p.client) == TCP_STATE_CLOSED);
    assert(socket_get(p.client)->tcp_timed_out == 1u);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.retx_exhausted == 1u);
    assert(td.timeout_events == 1u);
    assert(td.retransmissions == 1u);
    printf("PASS: test_backoff_recovery_and_reset\n");
}

/* 4. Absolute RTO bounds and saturating monotonic deadlines. */
static void test_rto_bounds_and_deadline_overflow(void) {
    setup_with_clock(8000ULL);
    pair_t p;
    establish_pair(&p, 40005u, 8084u);
    fresh_estimator(&p, TCP_INITIAL_RTO_MS, 8u);

    uint8_t data[10];
    memset(data, 'o', sizeof(data));
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 10u) == TCP_TX_OK);
    cap_pop();
    g_now_ms += 5000ULL; /* Sample is clamped before estimator update. */
    peer_ack(&p, seq0 + 10u, 8192u);
    tcp_rtt_diagnostics_t rt;
    assert(tcp_get_rtt_diagnostics(p.client, &rt) == 0);
    assert(rt.srtt_ms == TCP_MAX_RTO_MS);
    assert(rt.rttvar_ms == TCP_MAX_RTO_MS / 2u);
    assert(rt.rto_ms == TCP_MAX_RTO_MS);

    fresh_estimator(&p, TCP_INITIAL_RTO_MS, 8u);
    seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 10u) == TCP_TX_OK);
    cap_pop();
    peer_ack(&p, seq0 + 10u, 8192u);
    assert(tcp_get_rtt_diagnostics(p.client, &rt) == 0);
    assert(rt.srtt_ms == 0u && rt.rttvar_ms == 0u);
    assert(rt.rto_ms == TCP_MIN_RTO_MS);

    /* Near the end of the monotonic clock, deadlines saturate, never wrap. */
    setup_with_clock(UINT64_MAX - 100ULL);
    establish_pair(&p, 40006u, 8085u);
    fresh_estimator(&p, TCP_INITIAL_RTO_MS, 8u);
    seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 10u) == TCP_TX_OK);
    cap_pop();
    uint64_t deadline = 0;
    assert(tcp_next_timer_deadline(&deadline) == 1);
    assert(deadline == UINT64_MAX);
    assert(tcp_next_wait_ms() == 100ULL);
    assert(tcp_timer_tick() == 0);
    printf("PASS: test_rto_bounds_and_deadline_overflow\n");
}

/* ------------------------------------------------------------------------- */
/* Deterministic host network simulator: delay, loss, ACK loss, duplication, */
/* and reordering. Both endpoints use the native TCP stack under test.       */
/* ------------------------------------------------------------------------- */

#define SIM_QUEUE_CAP 256u
#define SIM_TOTAL_BYTES 10000u
#define SIM_CPORT 40000u
#define SIM_SPORT 8080u
#define SIM_WINDOW 8192u

typedef struct {
    netbuf_t nb;
    uint32_t src_ip;
    uint32_t dst_ip;
    uint64_t deliver_at;
    uint32_t order;
} sim_event_t;

static sim_event_t g_sim_events[SIM_QUEUE_CAP];
static uint32_t g_sim_event_count = 0u;
static uint32_t g_sim_order_counter = 0u;
static uint32_t g_sim_rng_state = 0xC0FFEE01u;
static uint32_t g_sim_cport = 0u;
static uint32_t g_sim_sport = 0u;

typedef struct {
    int impair;
    uint32_t delay_ms;
    uint32_t jitter_ms;
    uint32_t data_loss_pct;
    uint32_t ack_loss_pct;
    uint32_t dup_pct;
    uint64_t max_sched[2];
    uint32_t dropped_data;
    uint32_t dropped_ack;
    uint32_t duplicated;
    uint32_t reordered;
} sim_config_t;
static sim_config_t g_sim;

static uint32_t sim_rand(void) {
    uint32_t x = g_sim_rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_sim_rng_state = x;
    return x;
}

static void sim_reset(uint64_t seed) {
    memset(&g_sim, 0, sizeof(g_sim));
    memset(g_sim_events, 0, sizeof(g_sim_events));
    g_sim_event_count = 0u;
    g_sim_order_counter = 0u;
    g_sim_rng_state = (uint32_t)seed;
    g_sim_cport = SIM_CPORT;
    g_sim_sport = SIM_SPORT;
    g_sim.delay_ms = 20u;
}

static int sim_schedule(const netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip,
                        uint64_t deliver_at) {
    if (g_sim_event_count >= SIM_QUEUE_CAP) {
        return -1;
    }
    sim_event_t *ev = &g_sim_events[g_sim_event_count++];
    ev->nb = *nb;
    ev->src_ip = src_ip;
    ev->dst_ip = dst_ip;
    ev->deliver_at = deliver_at;
    ev->order = ++g_sim_order_counter;
    return 0;
}

static int sim_hook(netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip, void *ctx) {
    (void)ctx;
    if (!nb || netbuf_len(nb) < sizeof(tcphdr_t)) {
        return -1;
    }
    tcphdr_t *h = (tcphdr_t *)netbuf_data(nb);
    if (h->doff < 5u) {
        return -1;
    }
    uint16_t src_port = bnet_ntohs(h->source);
    uint16_t dst_port = bnet_ntohs(h->dest);
    uint16_t hdr_len = (uint16_t)(h->doff * 4u);
    if (netbuf_len(nb) < hdr_len) {
        return -1;
    }
    uint16_t payload_len = (uint16_t)(netbuf_len(nb) - hdr_len);
    int ack_only = (payload_len == 0u && h->ack && !h->syn && !h->fin && !h->rst);
    int dir = -1;
    if (src_port == g_sim_cport && dst_port == g_sim_sport) {
        dir = 0;
    } else if (src_port == g_sim_sport && dst_port == g_sim_cport) {
        dir = 1;
    } else {
        return -1;
    }

    if (g_sim.impair) {
        if (ack_only) {
            if (g_sim.ack_loss_pct > 0u && (sim_rand() % 100u) < g_sim.ack_loss_pct) {
                g_sim.dropped_ack++;
                return 0; /* Network drop: sender observes no ACK. */
            }
        } else {
            if (g_sim.data_loss_pct > 0u && (sim_rand() % 100u) < g_sim.data_loss_pct) {
                g_sim.dropped_data++;
                return 0; /* Network drop: sender must retransmit. */
            }
        }
    }

    uint32_t delay = g_sim.delay_ms;
    if (g_sim.jitter_ms > 0u) {
        delay += sim_rand() % (g_sim.jitter_ms + 1u);
    }
    uint64_t deliver_at = g_now_ms + delay;
    if (g_sim.impair && deliver_at < g_sim.max_sched[dir]) {
        g_sim.reordered++;
    } else {
        g_sim.max_sched[dir] = deliver_at;
    }

    if (sim_schedule(nb, src_ip, dst_ip, deliver_at) != 0) {
        return -1;
    }

    if (g_sim.impair && g_sim.dup_pct > 0u &&
        (sim_rand() % 100u) < g_sim.dup_pct) {
        uint32_t dup_delay = 5u + (sim_rand() % 15u);
        if (sim_schedule(nb, src_ip, dst_ip, deliver_at + dup_delay) != 0) {
            return -1;
        }
        g_sim.duplicated++;
    }
    return 0;
}

static int sim_deliver_due(uint64_t now_ms) {
    int delivered = 0;
    for (;;) {
        int idx = -1;
        uint64_t best_time = UINT64_MAX;
        uint32_t best_order = UINT32_MAX;
        for (uint32_t i = 0; i < g_sim_event_count; i++) {
            const sim_event_t *ev = &g_sim_events[i];
            if (ev->deliver_at > now_ms) {
                continue;
            }
            if (ev->deliver_at < best_time ||
                (ev->deliver_at == best_time && ev->order < best_order)) {
                idx = (int)i;
                best_time = ev->deliver_at;
                best_order = ev->order;
            }
        }
        if (idx < 0) {
            break;
        }
        sim_event_t ev = g_sim_events[idx];
        g_sim_event_count--;
        g_sim_events[idx] = g_sim_events[g_sim_event_count];
        assert(tcp_rx(&ev.nb, ev.src_ip, ev.dst_ip) == 0);
        delivered++;
    }
    return delivered;
}

static int sim_next_time(uint64_t now_ms, uint64_t *out) {
    uint64_t next = UINT64_MAX;
    for (uint32_t i = 0; i < g_sim_event_count; i++) {
        if (g_sim_events[i].deliver_at < next) {
            next = g_sim_events[i].deliver_at;
        }
    }
    uint64_t timer_deadline = 0;
    if (tcp_next_timer_deadline(&timer_deadline) && timer_deadline < next) {
        next = timer_deadline;
    }
    if (next == UINT64_MAX) {
        return 0;
    }
    if (next <= now_ms) {
        next = now_ms + 1u;
    }
    *out = next;
    return 1;
}

static uint8_t g_sim_rx_buf[SIM_TOTAL_BYTES + 64u];
static uint32_t g_sim_rx_len = 0u;

static uint8_t sim_pattern(uint32_t index) {
    return (uint8_t)((index * 37u + 11u) & 0xffu);
}

static uint16_t sim_server_deliver(int id, uint32_t src_ip, uint16_t src_port,
                                   const uint8_t *data, uint16_t len,
                                   uint16_t *out_window) {
    (void)id;
    (void)src_ip;
    (void)src_port;
    for (uint32_t i = 0; i < (uint32_t)len; i++) {
        /* In-order, exactly-once delivery required: any duplicate or gap fails. */
        assert(g_sim_rx_len < SIM_TOTAL_BYTES);
        assert(data[i] == sim_pattern(g_sim_rx_len));
        g_sim_rx_buf[g_sim_rx_len++] = data[i];
    }
    *out_window = SIM_WINDOW;
    return len;
}

static void sim_pump_send(int client, uint32_t *sent_off) {
    while (*sent_off < SIM_TOTAL_BYTES) {
        socket_t *sock = socket_get(client);
        if (!sock || sock->tcp_state != TCP_STATE_ESTABLISHED) {
            return;
        }
        uint32_t unacked = sock->tcp_seq - sock->tcp_snd_una;
        uint32_t avail = (sock->tcp_peer_window > unacked)
                             ? (uint32_t)(sock->tcp_peer_window - unacked)
                             : 0u;
        if (avail == 0u) {
            return;
        }
        uint16_t chunk = 1000u;
        if ((uint32_t)chunk > avail) {
            chunk = (uint16_t)avail;
        }
        if ((uint32_t)chunk > SIM_TOTAL_BYTES - *sent_off) {
            chunk = (uint16_t)(SIM_TOTAL_BYTES - *sent_off);
        }
        if (chunk == 0u) {
            return;
        }
        uint8_t buf[1000];
        for (uint32_t i = 0; i < (uint32_t)chunk; i++) {
            buf[i] = sim_pattern(*sent_off + i);
        }
        tcp_tx_status_t st = tcp_tx_ex(client, LOOP_IP, SIM_SPORT, buf, chunk);
        if (st == TCP_TX_OK) {
            *sent_off += chunk;
        } else if (st == TCP_TX_ERR_BACKPRESSURE) {
            return;
        } else {
            assert(0 && "unexpected TCP send status during simulation");
        }
    }
}

/* 5. 10,000-byte native transfer with delay, loss, ACK loss, dup, reorder. */
static void test_deterministic_network_simulation(void) {
    socket_table_init();
    g_now_ms = 1000ULL;
    tcp_set_clock(fake_clock_ms, NULL);
    tcp_set_isn_seed(0x50000000u);
    tcp_set_isn_secret(TEST_SECRET);
    tcp_set_output_hook(sim_hook, NULL);
    ipv4_set_local_ip(LOCAL_IP);
    netstack_ipc_init();
    sim_reset(0xC0FFEE01u);
    g_sim_rx_len = 0u;
    memset(g_sim_rx_buf, 0, sizeof(g_sim_rx_buf));

    int srv = socket_create();
    int cli = socket_create();
    assert(srv >= 0 && cli >= 0);
    assert(socket_bind(srv, LOOP_IP, SIM_SPORT) == 0);
    assert(socket_bind(cli, LOOP_IP, SIM_CPORT) == 0);
    assert(socket_set_tcp_rx_deliver(srv, sim_server_deliver) == 0);
    assert(tcp_listen(srv) == 0);
    assert(tcp_connect(cli, LOOP_IP, SIM_SPORT) == 0);

    /* Complete the handshake with a clean channel. */
    int conn = -1;
    for (int steps = 0; steps < 100 && conn < 0; steps++) {
        (void)sim_deliver_due(g_now_ms);
        (void)tcp_timer_poll(g_now_ms);
        if (tcp_get_state(cli) == TCP_STATE_ESTABLISHED &&
            tcp_accept_pending(srv) > 0u) {
            conn = tcp_accept(srv);
            if (conn >= 0) {
                break;
            }
        }
        uint64_t next = 0;
        assert(sim_next_time(g_now_ms, &next));
        g_now_ms = next;
    }
    assert(tcp_get_state(cli) == TCP_STATE_ESTABLISHED);
    assert(conn >= 0 && tcp_get_state(conn) == TCP_STATE_ESTABLISHED);

    assert(tcp_set_retx_config(cli, TCP_INITIAL_RTO_MS, 8u) == 0);
    assert(tcp_set_retx_config(conn, TCP_INITIAL_RTO_MS, 8u) == 0);
    tcp_diagnostics_reset();
    g_sim_rx_len = 0u;

    /* Enable deterministic impairment for the data transfer. */
    g_sim.impair = 1;
    g_sim.delay_ms = 20u;
    g_sim.jitter_ms = 15u;
    g_sim.data_loss_pct = 15u;
    g_sim.ack_loss_pct = 15u;
    g_sim.dup_pct = 12u;

    uint32_t sent_off = 0u;
    uint64_t start_ms = g_now_ms;
    int steps = 0;
    while (g_sim_rx_len < SIM_TOTAL_BYTES && steps < 20000) {
        (void)sim_deliver_due(g_now_ms);
        if (g_sim_rx_len >= SIM_TOTAL_BYTES) {
            break;
        }
        sim_pump_send(cli, &sent_off);
        (void)tcp_timer_poll(g_now_ms);
        if (g_sim_rx_len >= SIM_TOTAL_BYTES) {
            break;
        }
        uint64_t next = 0;
        if (!sim_next_time(g_now_ms, &next)) {
            break;
        }
        g_now_ms = next;
        steps++;
    }

    assert(sent_off == SIM_TOTAL_BYTES);
    assert(g_sim_rx_len == SIM_TOTAL_BYTES);
    for (uint32_t i = 0; i < SIM_TOTAL_BYTES; i++) {
        assert(g_sim_rx_buf[i] == sim_pattern(i));
    }
    assert(g_sim.dropped_data > 0u);
    assert(g_sim.dropped_ack > 0u);
    assert(g_sim.duplicated > 0u);
    assert(g_sim.reordered > 0u);

    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.retransmissions > 0u);
    assert(td.rtt_samples > 0u);
    assert(td.rtt_samples_rejected > 0u);
    assert(td.timeout_events == 0u);
    assert(g_now_ms >= start_ms);

    printf("PASS: test_deterministic_network_simulation "
           "(10000 bytes, drops=%u data/%u ack, dup=%u, reorder=%u, "
           "rtt=%u rej=%u retx=%u)\n",
           g_sim.dropped_data, g_sim.dropped_ack, g_sim.duplicated,
           g_sim.reordered, td.rtt_samples, td.rtt_samples_rejected,
           td.retransmissions);

    tcp_set_output_hook(NULL, NULL);
}

int main(void) {
    test_rtt_estimator_across_latency_changes();
    test_karn_rejects_retransmitted_sample();
    test_backoff_recovery_and_reset();
    test_rto_bounds_and_deadline_overflow();
    test_deterministic_network_simulation();
    printf("ALL test_netstack_tcp_reliability tests PASSED\n");
    return 0;
}
