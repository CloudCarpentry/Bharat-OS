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
#include "udp.h"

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

static void build_tcp_seg_opts(netbuf_t *nb, uint32_t src_ip, uint16_t src_port,
                               uint32_t dst_ip, uint16_t dst_port,
                               uint32_t seq, uint32_t ack, uint8_t flags, uint16_t wnd,
                               const uint8_t *payload, uint16_t payload_len,
                               const uint8_t *options, uint8_t optlen) {
    netbuf_init(nb);
    if (payload_len > 0u) {
        uint8_t *p = netbuf_put(nb, payload_len);
        assert(p != NULL);
        memcpy(p, payload, payload_len);
    }
    uint8_t padded = (uint8_t)((optlen + 3u) & ~3u);
    if (padded > 0u) {
        uint8_t *o = netbuf_push(nb, padded);
        assert(o != NULL);
        memset(o, 0, padded);
        if (optlen > 0u) {
            memcpy(o, options, optlen);
        }
    }
    tcphdr_t *h = (tcphdr_t *)netbuf_push(nb, sizeof(tcphdr_t));
    assert(h != NULL);
    memset(h, 0, sizeof(tcphdr_t));
    h->source = bnet_htons(src_port);
    h->dest = bnet_htons(dst_port);
    h->seq = bnet_htonl(seq);
    h->ack_seq = (flags & TCP_FLAG_ACK) ? bnet_htonl(ack) : 0u;
    h->doff = (uint8_t)(5u + padded / 4u);
    h->fin = (flags & TCP_FLAG_FIN) ? 1u : 0u;
    h->syn = (flags & TCP_FLAG_SYN) ? 1u : 0u;
    h->rst = (flags & TCP_FLAG_RST) ? 1u : 0u;
    h->psh = (flags & TCP_FLAG_PSH) ? 1u : 0u;
    h->ack = (flags & TCP_FLAG_ACK) ? 1u : 0u;
    h->window = bnet_htons(wnd);
    h->check = 0;
    uint32_t total = sizeof(tcphdr_t) + (uint32_t)padded + (uint32_t)payload_len;
    h->check = net_csum_tcp_ipv4(h, total, src_ip, dst_ip);
}

static void inject_seg_opts(uint32_t src_ip, uint16_t src_port,
                            uint32_t dst_ip, uint16_t dst_port,
                            uint32_t seq, uint32_t ack, uint8_t flags, uint16_t wnd,
                            const uint8_t *payload, uint16_t payload_len,
                            const uint8_t *options, uint8_t optlen) {
    netbuf_t nb;
    build_tcp_seg_opts(&nb, src_ip, src_port, dst_ip, dst_port,
                       seq, ack, flags, wnd, payload, payload_len, options, optlen);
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
    int listener;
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
    p->listener = server;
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

static uint32_t sim_server_deliver(int id, uint32_t src_ip, uint16_t src_port,
                                   const uint8_t *data, uint16_t len,
                                   uint32_t *out_window) {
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

/* ------------------------------------------------------------------------- */
/* Generalized deterministic simulator for congestion-control scenarios.     */
/* ------------------------------------------------------------------------- */

#define NSIM_MAX_EVENTS 512u
#define NSIM_MAX_PAIRS 4u
#define NSIM_MAX_DROP 4u

typedef struct {
    netbuf_t nb;
    uint32_t src_ip;
    uint32_t dst_ip;
    uint64_t deliver_at;
    uint32_t order;
} nsim_event_t;

typedef struct {
    uint16_t cport;
    uint16_t sport;
    uint32_t max_sched[2];
    int impair;
    uint32_t delay_ms;
    uint32_t jitter_ms;
    uint32_t delay2_ms;
    uint32_t jitter2_ms;
    uint32_t delay_switch_after;
    uint32_t data_segments;
    int delay2_active;
    uint32_t data_loss_pct;
    uint32_t ack_loss_pct;
    uint32_t dup_pct;
    uint32_t drop_target[NSIM_MAX_DROP];
    uint8_t drop_used[NSIM_MAX_DROP];
    uint32_t drop_count;
    uint32_t dropped_data;
    uint32_t dropped_ack;
    uint32_t duplicated;
    uint32_t reordered;
} nsim_pair_t;

typedef struct {
    nsim_pair_t pairs[NSIM_MAX_PAIRS];
    uint32_t pair_count;
    nsim_event_t events[NSIM_MAX_EVENTS];
    uint32_t event_count;
    uint32_t order_counter;
    uint32_t rng;
    int tolerate_rejects;
} nsim_t;

static nsim_t g_ns;

static uint8_t g_ns_rx_a[131072u];
static uint8_t g_ns_rx_b[131072u];
static uint8_t g_ns_rx_big[1048576u + 64u];

typedef struct {
    uint8_t *buf;
    uint32_t cap;
    uint32_t len;
    uint32_t window;
    uint8_t salt;
    int enabled;
} nsim_stream_t;
static nsim_stream_t g_ns_streams[MAX_SOCKETS];

static uint8_t nsim_pattern(uint32_t index, uint8_t salt) {
    return (uint8_t)((index * 37u + 11u + (uint32_t)salt) & 0xffu);
}

static uint32_t nsim_rand(nsim_t *s) {
    uint32_t x = s->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s->rng = x;
    return x;
}

static void nsim_reset(uint32_t seed) {
    memset(&g_ns, 0, sizeof(g_ns));
    memset(g_ns_streams, 0, sizeof(g_ns_streams));
    g_ns.rng = seed ? seed : 1u;
}

static int nsim_add_pair(nsim_t *s, uint16_t cport, uint16_t sport) {
    assert(s->pair_count < NSIM_MAX_PAIRS);
    int idx = (int)s->pair_count++;
    memset(&s->pairs[idx], 0, sizeof(s->pairs[idx]));
    s->pairs[idx].cport = cport;
    s->pairs[idx].sport = sport;
    s->pairs[idx].delay_ms = 1u;
    return idx;
}

static int nsim_schedule(nsim_t *s, const netbuf_t *nb, uint32_t src_ip,
                         uint32_t dst_ip, uint64_t deliver_at) {
    if (s->event_count >= NSIM_MAX_EVENTS) {
        return -1;
    }
    nsim_event_t *ev = &s->events[s->event_count++];
    ev->nb = *nb;
    ev->src_ip = src_ip;
    ev->dst_ip = dst_ip;
    ev->deliver_at = deliver_at;
    ev->order = ++s->order_counter;
    return 0;
}

static int nsim_hook(netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip, void *ctx) {
    nsim_t *s = (nsim_t *)ctx;
    if (!nb || netbuf_len(nb) < sizeof(tcphdr_t)) {
        return -1;
    }
    tcphdr_t *h = (tcphdr_t *)netbuf_data(nb);
    if (h->doff < 5u) {
        return -1;
    }
    uint16_t hdr_len = (uint16_t)(h->doff * 4u);
    if (netbuf_len(nb) < hdr_len) {
        return -1;
    }
    uint16_t src_port = bnet_ntohs(h->source);
    uint16_t dst_port = bnet_ntohs(h->dest);
    uint16_t payload_len = (uint16_t)(netbuf_len(nb) - hdr_len);

    int pi = -1;
    int dir = -1;
    for (uint32_t i = 0; i < s->pair_count; i++) {
        if (src_port == s->pairs[i].cport && dst_port == s->pairs[i].sport) {
            pi = (int)i;
            dir = 0;
            break;
        }
        if (src_port == s->pairs[i].sport && dst_port == s->pairs[i].cport) {
            pi = (int)i;
            dir = 1;
            break;
        }
    }
    if (pi < 0) {
        return -1;
    }
    nsim_pair_t *p = &s->pairs[pi];
    int ack_only = (payload_len == 0u && h->ack && !h->syn && !h->fin && !h->rst);

    if (dir == 0 && payload_len > 0u) {
        p->data_segments++;
        if (p->delay_switch_after > 0u && p->data_segments > p->delay_switch_after) {
            p->delay2_active = 1;
        }
    }

    if (p->impair) {
        if (ack_only) {
            if (p->ack_loss_pct > 0u && (nsim_rand(s) % 100u) < p->ack_loss_pct) {
                p->dropped_ack++;
                return 0;
            }
        } else if (payload_len > 0u) {
            uint32_t seg_seq = bnet_ntohl(h->seq);
            int dropped = 0;
            for (uint32_t j = 0; j < p->drop_count; j++) {
                if (p->drop_used[j]) {
                    continue;
                }
                uint32_t target = p->drop_target[j];
                if (tcp_seq_le(seg_seq, target) &&
                    tcp_seq_gt(seg_seq + (uint32_t)payload_len, target)) {
                    p->drop_used[j] = 1u;
                    dropped = 1;
                    p->dropped_data++;
                    break;
                }
            }
            if (!dropped && p->data_loss_pct > 0u &&
                (nsim_rand(s) % 100u) < p->data_loss_pct) {
                dropped = 1;
                p->dropped_data++;
            }
            if (dropped) {
                return 0;
            }
        }
    }

    uint32_t delay = p->delay2_active ? p->delay2_ms : p->delay_ms;
    uint32_t jitter = p->delay2_active ? p->jitter2_ms : p->jitter_ms;
    if (jitter > 0u) {
        delay += nsim_rand(s) % (jitter + 1u);
    }
    uint64_t deliver_at = g_now_ms + delay;
    if (p->impair && deliver_at < (uint64_t)p->max_sched[dir]) {
        p->reordered++;
    } else {
        p->max_sched[dir] = (uint32_t)deliver_at;
    }
    if (nsim_schedule(s, nb, src_ip, dst_ip, deliver_at) != 0) {
        return -1;
    }
    if (p->impair && p->dup_pct > 0u && (nsim_rand(s) % 100u) < p->dup_pct) {
        uint32_t dup_delay = 5u + (nsim_rand(s) % 15u);
        if (nsim_schedule(s, nb, src_ip, dst_ip, deliver_at + dup_delay) != 0) {
            return -1;
        }
        p->duplicated++;
    }
    return 0;
}

static uint32_t nsim_deliver(int id, uint32_t src_ip, uint16_t src_port,
                             const uint8_t *data, uint16_t len,
                             uint32_t *out_window) {
    (void)src_ip;
    (void)src_port;
    assert(id >= 0 && id < MAX_SOCKETS);
    nsim_stream_t *st = &g_ns_streams[id];
    assert(st->enabled && st->buf != NULL);
    for (uint32_t i = 0; i < (uint32_t)len; i++) {
        assert(st->len < st->cap);
        assert(data[i] == nsim_pattern(st->len, st->salt));
        st->buf[st->len++] = data[i];
    }
    *out_window = st->window;
    return len;
}

static int nsim_deliver_due(nsim_t *s, uint64_t now_ms) {
    int delivered = 0;
    for (;;) {
        int idx = -1;
        uint64_t best_time = UINT64_MAX;
        uint32_t best_order = UINT32_MAX;
        for (uint32_t i = 0; i < s->event_count; i++) {
            const nsim_event_t *ev = &s->events[i];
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
        nsim_event_t ev = s->events[idx];
        s->event_count--;
        s->events[idx] = s->events[s->event_count];
        int rc = tcp_rx(&ev.nb, ev.src_ip, ev.dst_ip);
        if (rc != 0) {
            assert(s->tolerate_rejects);
        }
        delivered++;
    }
    return delivered;
}

static int nsim_next_time(nsim_t *s, uint64_t now_ms, uint64_t *out) {
    uint64_t next = UINT64_MAX;
    for (uint32_t i = 0; i < s->event_count; i++) {
        if (s->events[i].deliver_at < next) {
            next = s->events[i].deliver_at;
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

static void nsim_setup(uint32_t isn_seed, uint32_t rng_seed) {
    socket_table_init();
    g_now_ms = 1000ULL;
    tcp_set_clock(fake_clock_ms, NULL);
    tcp_set_isn_secret(TEST_SECRET);
    tcp_set_isn_seed(isn_seed);
    nsim_reset(rng_seed);
    tcp_set_output_hook(nsim_hook, &g_ns);
    ipv4_set_local_ip(LOCAL_IP);
    netstack_ipc_init();
}

typedef struct {
    int client;
    int server;
    uint16_t cport;
    uint16_t sport;
    int pair_index;
    uint8_t salt;
} ns_conn_t;

static void nsim_open_conn(ns_conn_t *c, uint16_t cport, uint16_t sport,
                           uint32_t client_wnd, uint32_t server_wnd,
                           uint8_t salt, uint8_t *rxbuf, uint32_t rxcap) {
    memset(c, 0, sizeof(*c));
    int srv = socket_create();
    int cli = socket_create();
    assert(srv >= 0 && cli >= 0);
    assert(socket_bind(srv, LOOP_IP, sport) == 0);
    assert(socket_bind(cli, LOOP_IP, cport) == 0);
    socket_t *srs = socket_get(srv);
    socket_t *scl = socket_get(cli);
    assert(srs && scl);
    srs->tcp_window = server_wnd;
    scl->tcp_window = client_wnd;
    assert(socket_set_tcp_rx_deliver(srv, nsim_deliver) == 0);
    assert(tcp_listen(srv) == 0);

    int pidx = nsim_add_pair(&g_ns, cport, sport);
    g_ns.pairs[pidx].delay_ms = 1u;
    assert(tcp_connect(cli, LOOP_IP, sport) == 0);

    int conn = -1;
    for (int steps = 0; steps < 200; steps++) {
        (void)nsim_deliver_due(&g_ns, g_now_ms);
        (void)tcp_timer_poll(g_now_ms);
        if (tcp_get_state(cli) == TCP_STATE_ESTABLISHED &&
            tcp_accept_pending(srv) > 0u) {
            conn = tcp_accept(srv);
            if (conn >= 0) {
                break;
            }
        }
        uint64_t next = 0;
        assert(nsim_next_time(&g_ns, g_now_ms, &next));
        g_now_ms = next;
    }
    assert(tcp_get_state(cli) == TCP_STATE_ESTABLISHED);
    assert(conn >= 0 && tcp_get_state(conn) == TCP_STATE_ESTABLISHED);

    nsim_stream_t *st = &g_ns_streams[conn];
    memset(st, 0, sizeof(*st));
    st->buf = rxbuf;
    st->cap = rxcap;
    st->len = 0u;
    st->window = server_wnd;
    st->salt = salt;
    st->enabled = 1;

    c->client = cli;
    c->server = conn;
    c->cport = cport;
    c->sport = sport;
    c->pair_index = pidx;
    c->salt = salt;

    assert(tcp_set_retx_config(cli, TCP_INITIAL_RTO_MS, 8u) == 0);
    assert(tcp_set_retx_config(conn, TCP_INITIAL_RTO_MS, 8u) == 0);
}

static int nsim_pump(ns_conn_t *c, uint32_t *sent, uint32_t total, uint16_t chunk) {
    socket_t *sock = socket_get(c->client);
    if (!sock || sock->tcp_state != TCP_STATE_ESTABLISHED) {
        return 0;
    }
    int progress = 0;
    while (*sent < total) {
        uint32_t unacked = sock->tcp_seq - sock->tcp_snd_una;
        uint32_t eff = sock->tcp_peer_window;
        if (sock->tcp_cwnd < eff) {
            eff = sock->tcp_cwnd;
        }
        uint32_t avail = (eff > unacked) ? (eff - unacked) : 0u;
        if (avail == 0u) {
            break;
        }
        uint16_t n = chunk;
        if ((uint32_t)n > avail) {
            n = (uint16_t)avail;
        }
        if ((uint32_t)n > total - *sent) {
            n = (uint16_t)(total - *sent);
        }
        if (n > TCP_RETX_MAX_PAYLOAD) {
            n = TCP_RETX_MAX_PAYLOAD;
        }
        if (n == 0u) {
            break;
        }
        uint8_t buf[TCP_RETX_MAX_PAYLOAD];
        for (uint32_t i = 0; i < (uint32_t)n; i++) {
            buf[i] = nsim_pattern(*sent + i, c->salt);
        }
        tcp_tx_status_t st = tcp_tx_ex(c->client, LOOP_IP, c->sport, buf, n);
        if (st == TCP_TX_OK) {
            *sent += n;
            progress = 1;
        } else if (st == TCP_TX_ERR_BACKPRESSURE) {
            break;
        } else {
            assert(0 && "unexpected TCP send status during congestion simulation");
        }
        sock = socket_get(c->client);
        if (!sock || sock->tcp_state != TCP_STATE_ESTABLISHED) {
            break;
        }
    }
    return progress;
}

static void nsim_run(ns_conn_t *conns, int count, uint32_t total, uint16_t chunk,
                     uint32_t max_steps, uint64_t *out_start, uint64_t *out_end) {
    uint32_t sent[NSIM_MAX_PAIRS];
    memset(sent, 0, sizeof(sent));
    uint64_t start = g_now_ms;
    uint64_t end = start;
    int steps = 0;
    for (; steps < (int)max_steps; steps++) {
        int all_done = 1;
        for (int i = 0; i < count; i++) {
            if (g_ns_streams[conns[i].server].len < total) {
                all_done = 0;
            }
        }
        if (all_done) {
            end = g_now_ms;
            break;
        }
        (void)nsim_deliver_due(&g_ns, g_now_ms);
        for (int i = 0; i < count; i++) {
            (void)nsim_pump(&conns[i], &sent[i], total, chunk);
        }
        (void)tcp_timer_poll(g_now_ms);
        all_done = 1;
        for (int i = 0; i < count; i++) {
            if (g_ns_streams[conns[i].server].len < total) {
                all_done = 0;
            }
        }
        if (all_done) {
            end = g_now_ms;
            break;
        }
        uint64_t next = 0;
        if (!nsim_next_time(&g_ns, g_now_ms, &next)) {
            break;
        }
        g_now_ms = next;
    }
    for (int i = 0; i < count; i++) {
        assert(sent[i] == total);
        assert(g_ns_streams[conns[i].server].len == total);
    }
    assert(steps < (int)max_steps);
    if (out_start) {
        *out_start = start;
    }
    if (out_end) {
        *out_end = end;
    }

    /* Drain the final acknowledgements so diagnostics reflect a settled
     * connection, without counting drain time in completion metrics. */
    for (int drain = 0; drain < 200; drain++) {
        (void)nsim_deliver_due(&g_ns, g_now_ms);
        (void)tcp_timer_poll(g_now_ms);
        int settled = (g_ns.event_count == 0u);
        for (int i = 0; i < count && settled; i++) {
            socket_t *cs = socket_get(conns[i].client);
            if (cs && cs->tcp_seq != cs->tcp_snd_una) {
                settled = 0;
            }
            if (tcp_retx_queue_count(conns[i].client) != 0u) {
                settled = 0;
            }
        }
        if (settled) {
            break;
        }
        uint64_t next = 0;
        if (!nsim_next_time(&g_ns, g_now_ms, &next)) {
            break;
        }
        g_now_ms = next;
    }
}

static void cc_print_metric(const char *label, uint32_t bytes, uint64_t start,
                            uint64_t end, uint32_t retx,
                            const tcp_cc_diagnostics_t *cc) {
    uint64_t dt = (end > start) ? (end - start) : 1ull;
    uint64_t goodput = ((uint64_t)bytes * 1000ull) / dt;
    printf("METRIC %s: bytes=%u sim_ms=%llu goodput_Bps=%llu retx=%u "
           "fast_retx=%u recoveries=%u timeout_red=%u peak_inflight=%u "
           "cwnd=%u ssthresh=%u\n",
           label, bytes, (unsigned long long)dt,
           (unsigned long long)goodput, retx, cc->fast_retransmits,
           cc->recovery_episodes, cc->timeout_reductions,
           cc->peak_inflight_bytes, cc->cwnd_bytes, cc->ssthresh_bytes);
}

/* 6. Congestion-window enforcement and negative ACK/window signals. */
static void test_cc_enforcement_and_negative_signals(void) {
    setup_with_clock(5000ULL);
    pair_t p;
    establish_pair_ex(&p, 40101u, 8101u, 8192u, 8192u);
    fresh_estimator(&p, TCP_INITIAL_RTO_MS, 8u);

    socket_t *c = socket_get(p.client);
    assert(c != NULL);
    tcp_cc_diagnostics_t cc;
    assert(tcp_get_cc_diagnostics(p.client, &cc) == 0);
    assert(cc.cwnd_bytes == TCP_CC_INITIAL_CWND);
    assert(cc.ssthresh_bytes == TCP_CC_MAX_CWND);
    assert(cc.state == TCP_CC_SLOW_START);
    assert(cc.in_recovery == 0u);

    /* Oversized payload fails closed without side effects. */
    uint8_t big[TCP_RETX_MAX_PAYLOAD + 1u];
    memset(big, 'C', sizeof(big));
    uint32_t seq_before = c->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, big, sizeof(big)) ==
           TCP_TX_ERR_INVALID);
    assert(c->tcp_seq == seq_before);
    assert(tcp_retx_queue_count(p.client) == 0u);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.cc_backpressure == 0u);
    assert(td.flow_control_backpressure == 0u);
    assert(tcp_get_cc_diagnostics(p.client, &cc) == 0);
    assert(cc.backpressure_events == 0u);

    /* Filling cwnd exactly works; the next byte is congestion backpressure
     * and is rejected as a whole without advancing SND.NXT or using a slot. */
    uint8_t seg[TCP_RETX_MAX_PAYLOAD];
    memset(seg, 'D', sizeof(seg));
    assert(TCP_CC_INITIAL_CWND == 3u * TCP_RETX_MAX_PAYLOAD);
    for (int i = 0; i < 3; i++) {
        assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, seg, TCP_RETX_MAX_PAYLOAD) == TCP_TX_OK);
        cap_pop();
    }
    assert(c->tcp_seq - c->tcp_snd_una == TCP_CC_INITIAL_CWND);
    uint8_t one = 'E';
    uint32_t seq_full = c->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, &one, 1u) == TCP_TX_ERR_BACKPRESSURE);
    assert(c->tcp_seq == seq_full);
    assert(tcp_retx_queue_count(p.client) == 3u);
    tcp_get_diagnostics(&td);
    assert(td.cc_backpressure == 1u);
    assert(td.flow_control_backpressure == 0u);
    assert(tcp_get_cc_diagnostics(p.client, &cc) == 0);
    assert(cc.backpressure_events == 1u);

    /* Duplicate ACKs below the threshold do not change cwnd or enter recovery. */
    uint32_t snd_una = c->tcp_snd_una;
    uint32_t cwnd_before = c->tcp_cwnd;
    peer_ack(&p, snd_una, 8192u);
    assert(c->tcp_dup_acks == 1u && c->tcp_cwnd == cwnd_before);
    assert(c->tcp_cc_in_recovery == 0u);
    peer_ack(&p, snd_una, 8192u);
    assert(c->tcp_dup_acks == 2u && c->tcp_cwnd == cwnd_before);
    assert(c->tcp_cc_in_recovery == 0u);

    /* A pure advertised-window update is not a congestion signal. */
    peer_ack(&p, snd_una, 8000u);
    assert(c->tcp_dup_acks == 2u && c->tcp_cwnd == cwnd_before);
    assert(c->tcp_cc_in_recovery == 0u);

    /* Third qualifying duplicate ACK triggers one fast retransmit episode. */
    peer_ack(&p, snd_una, 8000u);
    assert(c->tcp_cc_in_recovery == 1u);
    assert(c->tcp_cc_recovery_episodes == 1u);
    assert(c->tcp_cc_fast_retx == 1u);
    assert(c->tcp_cwnd == c->tcp_ssthresh);
    assert(c->tcp_cwnd == 2u * TCP_CC_MSS);
    assert(g_q.count == 1u);
    captured_seg_t fr = cap_pop();
    assert(seg_payload_len(&fr) == TCP_RETX_MAX_PAYLOAD);
    assert(seg_hdr(&fr)->seq == bnet_htonl(snd_una));

    /* More duplicate ACKs in the same recovery do not reduce cwnd again. */
    peer_ack(&p, snd_una, 8000u);
    peer_ack(&p, snd_una, 8000u);
    assert(c->tcp_cc_recovery_episodes == 1u);
    assert(c->tcp_cc_fast_retx == 1u);
    assert(c->tcp_cwnd == 2u * TCP_CC_MSS);
    assert(g_q.count == 0u);

    /* Stale and beyond-SND.NXT ACKs cannot increase cwnd. */
    peer_ack(&p, snd_una - 1u, 8000u);
    assert(c->tcp_cwnd == 2u * TCP_CC_MSS);
    peer_ack(&p, c->tcp_seq + 100u, 8000u);
    assert(c->tcp_cwnd == 2u * TCP_CC_MSS);
    (void)cap_pop(); /* Reject ACK emits a dup ACK. */

    /* Partial ACK keeps recovery active and retransmits the next hole. */
    peer_ack(&p, snd_una + TCP_RETX_MAX_PAYLOAD, 8000u);
    assert(c->tcp_cc_in_recovery == 1u);
    assert(c->tcp_cc_fast_retx == 2u);
    assert(c->tcp_cc_recovery_episodes == 1u);
    assert(g_q.count == 1u);
    captured_seg_t fr2 = cap_pop();
    assert(seg_hdr(&fr2)->seq == bnet_htonl(snd_una + TCP_RETX_MAX_PAYLOAD));

    /* ACK covering the recovery boundary exits recovery at ssthresh. */
    peer_ack(&p, snd_una + TCP_CC_INITIAL_CWND, 8000u);
    assert(c->tcp_cc_in_recovery == 0u);
    assert(c->tcp_cc_state == TCP_CC_CONGESTION_AVOIDANCE);
    assert(c->tcp_cwnd == 2u * TCP_CC_MSS);

    /* Timeout during/after recovery reduces cwnd once, keeps backoff bounded. */
    uint8_t hundred[100];
    memset(hundred, 'T', sizeof(hundred));
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, hundred, 100u) == TCP_TX_OK);
    cap_pop();
    uint32_t rto_before = c->tcp_rto_ms;
    g_now_ms += 200u;
    assert(tcp_timer_tick() == 1);
    cap_pop();
    assert(c->tcp_cwnd == TCP_CC_MSS);
    assert(c->tcp_cc_state == TCP_CC_SLOW_START);
    assert(c->tcp_cc_in_recovery == 0u);
    assert(c->tcp_cc_timeout_reductions == 1u);
    assert(c->tcp_rto_ms == rto_before * 2u);
    tcp_get_diagnostics(&td);
    assert(td.timeout_reductions == 1u);
    assert(td.fast_retransmits == 2u);
    assert(td.recovery_episodes == 1u);
    printf("PASS: test_cc_enforcement_and_negative_signals\n");
}

/* 7. Retransmission-pool exhaustion remains backpressure, not cwnd bypass. */
static void test_cc_retransmission_pool_exhaustion(void) {
    setup_with_clock(6000ULL);
    pair_t p;
    establish_pair_ex(&p, 40102u, 8102u, 8192u, 8192u);
    fresh_estimator(&p, TCP_INITIAL_RTO_MS, 8u);
    uint8_t one = 'P';
    for (uint32_t i = 0; i < TCP_RETX_POOL_SIZE; i++) {
        assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, &one, 1u) == TCP_TX_OK);
    }
    cap_reset();
    socket_t *c = socket_get(p.client);
    uint32_t seq_before = c->tcp_seq;
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    uint32_t cc_bp_before = td.cc_backpressure;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, &one, 1u) == TCP_TX_ERR_BACKPRESSURE);
    assert(c->tcp_seq == seq_before);
    assert(tcp_retx_queue_count(p.client) == TCP_RETX_POOL_SIZE);
    tcp_get_diagnostics(&td);
    assert(td.retx_in_use == TCP_RETX_POOL_SIZE);
    assert(td.cc_backpressure == cc_bp_before);
    assert(c->tcp_cwnd == TCP_CC_INITIAL_CWND);

    peer_ack(&p, seq_before, 8192u);
    assert(tcp_retx_queue_count(p.client) == 0u);
    assert(c->tcp_cwnd > TCP_CC_INITIAL_CWND);
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, &one, 1u) == TCP_TX_OK);
    printf("PASS: test_cc_retransmission_pool_exhaustion\n");
}

/* 8. Zero-window persist probes do not trigger congestion recovery; window
 * reopening does not bypass congestion-window limits. */
static void test_cc_zero_window_persist_and_reopen(void) {
    setup_with_clock(7000ULL);
    pair_t p;
    establish_pair_ex(&p, 40103u, 8103u, 8192u, 8192u);
    fresh_estimator(&p, TCP_INITIAL_RTO_MS, 8u);
    assert(tcp_set_persist_config(p.client, 100u, 4u) == 0);
    uint8_t hundred[100];
    memset(hundred, 'Z', sizeof(hundred));
    uint32_t snd_una = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, hundred, 100u) == TCP_TX_OK);
    cap_pop();

    peer_ack(&p, snd_una, 0u);
    socket_t *c = socket_get(p.client);
    assert(c->tcp_peer_window == 0u);
    assert(c->tcp_persist_armed == 1u);
    tcp_cc_diagnostics_t cc;
    assert(tcp_get_cc_diagnostics(p.client, &cc) == 0);
    assert(cc.cwnd_bytes == TCP_CC_INITIAL_CWND);
    assert(cc.dup_acks == 0u);
    assert(cc.recovery_episodes == 0u);
    assert(cc.timeout_reductions == 0u);

    /* One persist probe before the retransmission deadline. */
    g_now_ms += 100u;
    assert(tcp_timer_tick() >= 1);
    assert(g_q.count == 1u);
    captured_seg_t probe = cap_pop();
    assert(seg_payload_len(&probe) == 1u);
    assert(seg_hdr(&probe)->seq == bnet_htonl(snd_una + 99u));
    assert(c->tcp_cwnd == TCP_CC_INITIAL_CWND);
    assert(c->tcp_cc_in_recovery == 0u);
    assert(c->tcp_cc_recovery_episodes == 0u);
    assert(c->tcp_cc_timeout_reductions == 0u);
    assert(c->tcp_dup_acks == 0u);
    assert(c->tcp_rto_ms == TCP_INITIAL_RTO_MS);
    assert(tcp_get_cc_diagnostics(p.client, &cc) == 0);
    assert(cc.acked_bytes == 0u);

    /* Reopening the window preserves cwnd and does not count as a dup ACK. */
    g_now_ms += 10u;
    peer_ack(&p, snd_una, 8192u);
    assert(c->tcp_peer_window == 8192u);
    assert(c->tcp_persist_armed == 0u);
    assert(c->tcp_cwnd == TCP_CC_INITIAL_CWND);
    assert(c->tcp_dup_acks == 0u);
    assert(c->tcp_cc_in_recovery == 0u);

    /* After reopening, only cwnd (not the large peer window) caps the burst. */
    uint8_t seg[TCP_RETX_MAX_PAYLOAD];
    memset(seg, 'R', sizeof(seg));
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, seg, TCP_RETX_MAX_PAYLOAD) == TCP_TX_OK);
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, seg, TCP_RETX_MAX_PAYLOAD) == TCP_TX_OK);
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, seg, TCP_RETX_MAX_PAYLOAD - 100u) == TCP_TX_OK);
    uint8_t extra = 'X';
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    uint32_t cc_bp = td.cc_backpressure;
    uint32_t fc_bp = td.flow_control_backpressure;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, &extra, 1u) == TCP_TX_ERR_BACKPRESSURE);
    tcp_get_diagnostics(&td);
    assert(td.cc_backpressure == cc_bp + 1u);
    assert(td.flow_control_backpressure == fc_bp);
    printf("PASS: test_cc_zero_window_persist_and_reopen\n");
}

/* 9. Idle restart caps a burst after a long idle period. */
static void test_cc_idle_restart(void) {
    setup_with_clock(8000ULL);
    pair_t p;
    establish_pair_ex(&p, 40104u, 8104u, 8192u, 8192u);
    fresh_estimator(&p, TCP_INITIAL_RTO_MS, 8u);
    uint8_t seg[TCP_RETX_MAX_PAYLOAD];
    memset(seg, 'I', sizeof(seg));
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, seg, TCP_RETX_MAX_PAYLOAD) == TCP_TX_OK);
    cap_pop();
    g_now_ms += 50u;
    peer_ack(&p, seq0 + TCP_RETX_MAX_PAYLOAD, 8192u);
    socket_t *c = socket_get(p.client);
    assert(c->tcp_cwnd == TCP_CC_INITIAL_CWND + TCP_RETX_MAX_PAYLOAD);

    g_now_ms += 5000u; /* Long idle: larger than the current RTO. */
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, seg, TCP_RETX_MAX_PAYLOAD) == TCP_TX_OK);
    assert(c->tcp_cwnd == TCP_CC_INITIAL_CWND);
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, seg, TCP_RETX_MAX_PAYLOAD) == TCP_TX_OK);
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, seg, TCP_RETX_MAX_PAYLOAD) == TCP_TX_OK);
    uint8_t one = 'Y';
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, &one, 1u) == TCP_TX_ERR_BACKPRESSURE);
    printf("PASS: test_cc_idle_restart\n");
}

/* 10. Low-latency network without loss: slow-start growth and exact delivery. */
static void test_cc_sim_low_latency_no_loss(void) {
    nsim_setup(0x10000000u, 0x1111u);
    ns_conn_t c;
    nsim_open_conn(&c, 41001u, 8101u, 8192u, 8192u, 0x11u, g_ns_rx_a, sizeof(g_ns_rx_a));
    nsim_pair_t *p = &g_ns.pairs[c.pair_index];
    p->delay_ms = 1u;
    p->jitter_ms = 0u;
    tcp_cc_diagnostics_t pre;
    assert(tcp_get_cc_diagnostics(c.client, &pre) == 0);
    tcp_diagnostics_reset();
    uint64_t st = 0, en = 0;
    nsim_run(&c, 1, 60000u, 1000u, 50000u, &st, &en);
    assert(g_ns_streams[c.server].len == 60000u);
    tcp_cc_diagnostics_t post;
    assert(tcp_get_cc_diagnostics(c.client, &post) == 0);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(post.cwnd_bytes > pre.cwnd_bytes);
    assert(post.recovery_episodes == 0u && post.timeout_reductions == 0u);
    assert(td.recovery_episodes == 0u && td.timeout_reductions == 0u);
    assert(td.retransmissions == 0u);
    assert(post.acked_bytes >= 60000u);
    assert(post.peak_inflight_bytes <= 8192u);
    cc_print_metric("low_latency_no_loss", 60000u, st, en, td.retransmissions, &post);
    printf("PASS: test_cc_sim_low_latency_no_loss\n");
}

/* 11. High-latency network without loss. */
static void test_cc_sim_high_latency(void) {
    nsim_setup(0x20000000u, 0x2222u);
    ns_conn_t c;
    nsim_open_conn(&c, 41002u, 8102u, 8192u, 8192u, 0x22u, g_ns_rx_a, sizeof(g_ns_rx_a));
    nsim_pair_t *p = &g_ns.pairs[c.pair_index];
    p->delay_ms = 150u;
    p->jitter_ms = 0u;
    assert(tcp_set_retx_config(c.client, 1000u, 8u) == 0);
    tcp_diagnostics_reset();
    uint64_t st = 0, en = 0;
    nsim_run(&c, 1, 30000u, 1000u, 50000u, &st, &en);
    assert(g_ns_streams[c.server].len == 30000u);
    tcp_cc_diagnostics_t post;
    assert(tcp_get_cc_diagnostics(c.client, &post) == 0);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.rtt_samples > 0u);
    assert(post.recovery_episodes == 0u && td.retransmissions == 0u);
    assert(en > st);
    cc_print_metric("high_latency", 30000u, st, en, td.retransmissions, &post);
    printf("PASS: test_cc_sim_high_latency\n");
}

/* 12. Sudden latency change during the transfer. */
static void test_cc_sim_sudden_latency_change(void) {
    nsim_setup(0x30000000u, 0x3333u);
    ns_conn_t c;
    nsim_open_conn(&c, 41003u, 8103u, 8192u, 8192u, 0x33u, g_ns_rx_a, sizeof(g_ns_rx_a));
    nsim_pair_t *p = &g_ns.pairs[c.pair_index];
    p->delay_ms = 5u;
    p->jitter_ms = 0u;
    p->delay2_ms = 150u;
    p->jitter2_ms = 10u;
    p->delay_switch_after = 10u;
    tcp_diagnostics_reset();
    uint64_t st = 0, en = 0;
    nsim_run(&c, 1, 40000u, 1000u, 60000u, &st, &en);
    assert(g_ns_streams[c.server].len == 40000u);
    assert(p->delay2_active == 1);
    assert(p->data_segments > p->delay_switch_after);
    tcp_cc_diagnostics_t post;
    assert(tcp_get_cc_diagnostics(c.client, &post) == 0);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.rtt_samples > 0u);
    assert(post.in_recovery == 0u);
    cc_print_metric("sudden_latency_change", 40000u, st, en, td.retransmissions, &post);
    printf("PASS: test_cc_sim_sudden_latency_change\n");
}

/* 13. Single packet loss with enough following packets for fast retransmit. */
static void test_cc_sim_single_loss_fast_retransmit(void) {
    nsim_setup(0x40000000u, 0x4444u);
    ns_conn_t c;
    nsim_open_conn(&c, 41004u, 8104u, 8192u, 8192u, 0x44u, g_ns_rx_a, sizeof(g_ns_rx_a));
    nsim_pair_t *p = &g_ns.pairs[c.pair_index];
    uint32_t start_seq = socket_get(c.client)->tcp_seq;
    p->delay_ms = 10u;
    p->jitter_ms = 0u;
    p->impair = 1;
    p->drop_count = 1u;
    p->drop_target[0] = start_seq;
    tcp_diagnostics_reset();
    uint64_t st = 0, en = 0;
    nsim_run(&c, 1, 20000u, 1000u, 50000u, &st, &en);
    assert(g_ns_streams[c.server].len == 20000u);
    assert(p->dropped_data == 1u);
    tcp_cc_diagnostics_t post;
    assert(tcp_get_cc_diagnostics(c.client, &post) == 0);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(post.recovery_episodes >= 1u);
    assert(post.fast_retransmits >= 1u);
    assert(td.fast_retransmits >= 1u);
    assert(td.retransmissions >= 1u);
    assert(td.timeout_reductions == 0u);
    assert(post.in_recovery == 0u);
    assert(post.ssthresh_bytes == 2u * TCP_CC_MSS);
    cc_print_metric("single_loss_fast_retx", 20000u, st, en, td.retransmissions, &post);
    printf("PASS: test_cc_sim_single_loss_fast_retransmit\n");
}

/* 14. Multiple packet losses in one transfer. */
static void test_cc_sim_multiple_losses(void) {
    nsim_setup(0x50000000u, 0x5555u);
    ns_conn_t c;
    nsim_open_conn(&c, 41005u, 8105u, 8192u, 8192u, 0x55u, g_ns_rx_a, sizeof(g_ns_rx_a));
    nsim_pair_t *p = &g_ns.pairs[c.pair_index];
    uint32_t start_seq = socket_get(c.client)->tcp_seq;
    p->delay_ms = 10u;
    p->impair = 1;
    p->drop_count = 2u;
    p->drop_target[0] = start_seq;
    p->drop_target[1] = start_seq + 6000u;
    tcp_diagnostics_reset();
    uint64_t st = 0, en = 0;
    nsim_run(&c, 1, 30000u, 1000u, 60000u, &st, &en);
    assert(g_ns_streams[c.server].len == 30000u);
    assert(p->dropped_data == 2u);
    tcp_cc_diagnostics_t post;
    assert(tcp_get_cc_diagnostics(c.client, &post) == 0);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.retransmissions >= 2u);
    assert(post.recovery_episodes >= 1u);
    assert(post.in_recovery == 0u);
    cc_print_metric("multiple_losses", 30000u, st, en, td.retransmissions, &post);
    printf("PASS: test_cc_sim_multiple_losses\n");
}

/* 15. Duplicate ACKs from the network do not corrupt delivery. */
static void test_cc_sim_duplicate_acks(void) {
    nsim_setup(0x60000000u, 0x6666u);
    ns_conn_t c;
    nsim_open_conn(&c, 41006u, 8106u, 8192u, 8192u, 0x66u, g_ns_rx_a, sizeof(g_ns_rx_a));
    nsim_pair_t *p = &g_ns.pairs[c.pair_index];
    p->delay_ms = 10u;
    p->jitter_ms = 5u;
    p->impair = 1;
    p->dup_pct = 60u;
    tcp_diagnostics_reset();
    uint64_t st = 0, en = 0;
    nsim_run(&c, 1, 30000u, 1000u, 60000u, &st, &en);
    assert(g_ns_streams[c.server].len == 30000u);
    assert(p->duplicated > 0u);
    tcp_cc_diagnostics_t post;
    assert(tcp_get_cc_diagnostics(c.client, &post) == 0);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.timeout_reductions == 0u);
    assert(post.in_recovery == 0u);
    cc_print_metric("duplicate_acks", 30000u, st, en, td.retransmissions, &post);
    printf("PASS: test_cc_sim_duplicate_acks\n");
}

/* 16. Packet reordering without loss. */
static void test_cc_sim_reordering(void) {
    nsim_setup(0x70000000u, 0x7777u);
    ns_conn_t c;
    nsim_open_conn(&c, 41007u, 8107u, 8192u, 8192u, 0x77u, g_ns_rx_a, sizeof(g_ns_rx_a));
    nsim_pair_t *p = &g_ns.pairs[c.pair_index];
    p->delay_ms = 20u;
    p->jitter_ms = 30u;
    p->impair = 1;
    tcp_diagnostics_reset();
    uint64_t st = 0, en = 0;
    nsim_run(&c, 1, 30000u, 1000u, 60000u, &st, &en);
    assert(g_ns_streams[c.server].len == 30000u);
    assert(p->reordered > 0u);
    tcp_cc_diagnostics_t post;
    assert(tcp_get_cc_diagnostics(c.client, &post) == 0);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(post.in_recovery == 0u);
    cc_print_metric("reordering", 30000u, st, en, td.retransmissions, &post);
    printf("PASS: test_cc_sim_reordering\n");
}

/* 17. Receiver window exhaustion: peer window caps in-flight data below cwnd. */
static void test_cc_sim_receiver_window_exhaustion(void) {
    nsim_setup(0x80000000u, 0x8888u);
    ns_conn_t c;
    nsim_open_conn(&c, 41008u, 8108u, 8192u, 1000u, 0x88u, g_ns_rx_a, sizeof(g_ns_rx_a));
    nsim_pair_t *p = &g_ns.pairs[c.pair_index];
    socket_t *cli = socket_get(c.client);
    assert(cli->tcp_peer_window == 1000u);
    uint8_t over[1200];
    memset(over, 'W', sizeof(over));
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    uint32_t fc_before = td.flow_control_backpressure;
    uint32_t cc_before = td.cc_backpressure;
    assert(tcp_tx_ex(c.client, LOOP_IP, c.sport, over, sizeof(over)) ==
           TCP_TX_ERR_BACKPRESSURE);
    assert(cli->tcp_seq - cli->tcp_snd_una == 0u);
    tcp_get_diagnostics(&td);
    assert(td.flow_control_backpressure == fc_before + 1u);
    assert(td.cc_backpressure == cc_before);
    p->delay_ms = 5u;
    tcp_diagnostics_reset();
    uint64_t st = 0, en = 0;
    nsim_run(&c, 1, 10000u, 1000u, 60000u, &st, &en);
    assert(g_ns_streams[c.server].len == 10000u);
    tcp_cc_diagnostics_t post;
    assert(tcp_get_cc_diagnostics(c.client, &post) == 0);
    assert(post.peak_inflight_bytes <= 1000u);
    assert(post.cwnd_bytes >= TCP_CC_INITIAL_CWND);
    tcp_get_diagnostics(&td);
    cc_print_metric("receiver_window", 10000u, st, en, td.retransmissions, &post);
    printf("PASS: test_cc_sim_receiver_window_exhaustion\n");
}

/* 18. Multiple competing connections sharing the impaired channel. */
static void test_cc_sim_multiple_connections(void) {
    nsim_setup(0x90000000u, 0x9999u);
    ns_conn_t c[2];
    nsim_open_conn(&c[0], 41011u, 8111u, 8192u, 8192u, 0x91u, g_ns_rx_a, sizeof(g_ns_rx_a));
    nsim_open_conn(&c[1], 41012u, 8112u, 8192u, 8192u, 0x92u, g_ns_rx_b, sizeof(g_ns_rx_b));
    uint32_t s0 = socket_get(c[0].client)->tcp_seq;
    uint32_t s1 = socket_get(c[1].client)->tcp_seq;
    for (int i = 0; i < 2; i++) {
        nsim_pair_t *p = &g_ns.pairs[c[i].pair_index];
        p->delay_ms = 15u;
        p->jitter_ms = 10u;
        p->impair = 1;
        p->data_loss_pct = 6u;
        p->ack_loss_pct = 6u;
        p->dup_pct = 6u;
        p->drop_count = 1u;
        p->drop_target[0] = (i == 0) ? s0 : s1;
    }
    tcp_diagnostics_reset();
    uint64_t st = 0, en = 0;
    nsim_run(c, 2, 20000u, 1000u, 100000u, &st, &en);
    assert(g_ns_streams[c[0].server].len == 20000u);
    assert(g_ns_streams[c[1].server].len == 20000u);
    tcp_cc_diagnostics_t cc0, cc1;
    assert(tcp_get_cc_diagnostics(c[0].client, &cc0) == 0);
    assert(tcp_get_cc_diagnostics(c[1].client, &cc1) == 0);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.sockets_bound >= 4u);
    assert(td.recovery_episodes >= 1u);
    assert(cc0.in_recovery == 0u && cc1.in_recovery == 0u);
    cc_print_metric("competing_conn_a", 20000u, st, en, td.retransmissions, &cc0);
    cc_print_metric("competing_conn_b", 20000u, st, en, td.retransmissions, &cc1);
    printf("PASS: test_cc_sim_multiple_connections\n");
}

/* 19. Congestion recovery followed by reliable connection teardown. */
static void nsim_step_once(void) {
    uint64_t next = 0;
    if (nsim_next_time(&g_ns, g_now_ms, &next)) {
        g_now_ms = next;
    }
    (void)nsim_deliver_due(&g_ns, g_now_ms);
    (void)tcp_timer_poll(g_now_ms);
}

static void test_cc_sim_recovery_then_teardown(void) {
    nsim_setup(0xA0000000u, 0xAAAAu);
    ns_conn_t c;
    nsim_open_conn(&c, 41013u, 8113u, 8192u, 8192u, 0xA1u, g_ns_rx_a, sizeof(g_ns_rx_a));
    nsim_pair_t *p = &g_ns.pairs[c.pair_index];
    uint32_t start_seq = socket_get(c.client)->tcp_seq;
    p->delay_ms = 10u;
    p->impair = 1;
    p->drop_count = 1u;
    p->drop_target[0] = start_seq;
    tcp_diagnostics_reset();
    uint64_t st = 0, en = 0;
    nsim_run(&c, 1, 10000u, 1000u, 50000u, &st, &en);
    assert(g_ns_streams[c.server].len == 10000u);
    tcp_cc_diagnostics_t before_close;
    assert(tcp_get_cc_diagnostics(c.client, &before_close) == 0);
    assert(before_close.recovery_episodes >= 1u);

    /* Clean channel for teardown (FIN/ACK/FIN/ACK and TIME_WAIT). */
    p->impair = 0;
    p->delay_ms = 5u;
    g_ns.tolerate_rejects = 1; /* Stale final ACKs to a closed socket are refused. */
    assert(tcp_close(c.client) == 0);
    assert(tcp_get_state(c.client) == TCP_STATE_FIN_WAIT_1);
    int steps = 0;
    while (steps++ < 500 &&
           !(tcp_get_state(c.client) == TCP_STATE_FIN_WAIT_2 &&
             tcp_get_state(c.server) == TCP_STATE_CLOSE_WAIT)) {
        nsim_step_once();
    }
    assert(tcp_get_state(c.client) == TCP_STATE_FIN_WAIT_2);
    assert(tcp_get_state(c.server) == TCP_STATE_CLOSE_WAIT);

    assert(tcp_close(c.server) == 0);
    assert(tcp_get_state(c.server) == TCP_STATE_LAST_ACK);
    steps = 0;
    while (steps++ < 500 &&
           !(tcp_get_state(c.client) == TCP_STATE_TIME_WAIT &&
             tcp_get_state(c.server) == TCP_STATE_CLOSED)) {
        nsim_step_once();
    }
    assert(tcp_get_state(c.client) == TCP_STATE_TIME_WAIT);
    assert(tcp_get_state(c.server) == TCP_STATE_CLOSED);

    steps = 0;
    while (steps++ < 500 && tcp_get_state(c.client) != TCP_STATE_CLOSED) {
        nsim_step_once();
    }
    assert(tcp_get_state(c.client) == TCP_STATE_CLOSED);
    assert(tcp_get_state(c.server) == TCP_STATE_CLOSED);
    assert(tcp_retx_queue_count(c.client) == 0u);
    assert(tcp_retx_queue_count(c.server) == 0u);

    tcp_cc_diagnostics_t after_close;
    assert(tcp_get_cc_diagnostics(c.client, &after_close) == 0);
    assert(after_close.cwnd_bytes == TCP_CC_INITIAL_CWND);
    assert(after_close.state == TCP_CC_SLOW_START);
    assert(after_close.in_recovery == 0u);
    assert(after_close.recovery_episodes == before_close.recovery_episodes);
    assert(g_ns_streams[c.server].len == 10000u);
    printf("PASS: test_cc_sim_recovery_then_teardown\n");
}

/* 20. Sequence-number wraparound during a lossy transfer. */
static void test_cc_sim_sequence_wraparound(void) {
    nsim_setup(0xFFFFF000u, 0xBBBBu);
    ns_conn_t c;
    nsim_open_conn(&c, 41014u, 8114u, 8192u, 8192u, 0xB1u, g_ns_rx_a, sizeof(g_ns_rx_a));
    nsim_pair_t *p = &g_ns.pairs[c.pair_index];
    socket_t *cli = socket_get(c.client);
    uint32_t start_seq = cli->tcp_seq;
    assert(start_seq == 0xFFFFF001u);
    p->delay_ms = 10u;
    p->impair = 1;
    p->data_loss_pct = 5u;
    p->ack_loss_pct = 3u;
    p->drop_count = 1u;
    p->drop_target[0] = start_seq;
    tcp_diagnostics_reset();
    uint64_t st = 0, en = 0;
    nsim_run(&c, 1, 25000u, 1000u, 60000u, &st, &en);
    assert(g_ns_streams[c.server].len == 25000u);
    assert(cli->tcp_seq == start_seq + 25000u);
    assert(cli->tcp_seq < start_seq); /* wrapped */
    assert(p->dropped_data >= 1u);
    tcp_cc_diagnostics_t post;
    assert(tcp_get_cc_diagnostics(c.client, &post) == 0);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(post.acked_bytes >= 25000u);
    assert(post.in_recovery == 0u);
    cc_print_metric("sequence_wraparound", 25000u, st, en, td.retransmissions, &post);
    printf("PASS: test_cc_sim_sequence_wraparound\n");
}

/* 21. Measurements: emulated flow-only baseline vs congestion control, and a
 * 1 MiB host-simulated transfer. */
static void test_cc_sim_metrics_and_1mib(void) {
    /* Emulated pre-CC baseline: test sets cwnd to the maximum to model a
     * sender limited only by peer window and retransmission-pool capacity. */
    nsim_setup(0xC0000000u, 0xCCCCu);
    ns_conn_t base;
    nsim_open_conn(&base, 41021u, 8121u, 8192u, 8192u, 0xC1u, g_ns_rx_big, sizeof(g_ns_rx_big));
    socket_t *bcli = socket_get(base.client);
    bcli->tcp_cwnd = TCP_CC_MAX_CWND;
    bcli->tcp_ssthresh = TCP_CC_MAX_CWND;
    bcli->tcp_cc_state = TCP_CC_CONGESTION_AVOIDANCE;
    nsim_pair_t *bp = &g_ns.pairs[base.pair_index];
    bp->delay_ms = 10u;
    tcp_diagnostics_reset();
    uint64_t bst = 0, ben = 0;
    nsim_run(&base, 1, 100000u, 1000u, 200000u, &bst, &ben);
    assert(g_ns_streams[base.server].len == 100000u);
    tcp_cc_diagnostics_t bcc;
    assert(tcp_get_cc_diagnostics(base.client, &bcc) == 0);
    tcp_diagnostics_t btd;
    tcp_get_diagnostics(&btd);
    cc_print_metric("baseline_emulated_no_cc", 100000u, bst, ben, btd.retransmissions, &bcc);

    /* Same loss-free transfer with congestion control enabled. */
    nsim_setup(0xC0000000u, 0xCCCCu);
    ns_conn_t cc;
    nsim_open_conn(&cc, 41021u, 8121u, 8192u, 8192u, 0xC1u, g_ns_rx_big, sizeof(g_ns_rx_big));
    nsim_pair_t *cp = &g_ns.pairs[cc.pair_index];
    cp->delay_ms = 10u;
    tcp_diagnostics_reset();
    uint64_t cst = 0, cen = 0;
    nsim_run(&cc, 1, 100000u, 1000u, 200000u, &cst, &cen);
    assert(g_ns_streams[cc.server].len == 100000u);
    tcp_cc_diagnostics_t ccc;
    assert(tcp_get_cc_diagnostics(cc.client, &ccc) == 0);
    tcp_diagnostics_t ctd;
    tcp_get_diagnostics(&ctd);
    assert(ctd.recovery_episodes == 0u && ctd.retransmissions == 0u);
    cc_print_metric("cc_loss_free", 100000u, cst, cen, ctd.retransmissions, &ccc);

    /* 1 MiB transfer with bounded loss, ACK loss, duplication and jitter. */
    nsim_setup(0xD0000000u, 0xDDDDu);
    ns_conn_t big;
    nsim_open_conn(&big, 41022u, 8122u, 8192u, 8192u, 0xD1u, g_ns_rx_big, sizeof(g_ns_rx_big));
    nsim_pair_t *gp = &g_ns.pairs[big.pair_index];
    uint32_t big_seq = socket_get(big.client)->tcp_seq;
    gp->delay_ms = 10u;
    gp->jitter_ms = 5u;
    gp->impair = 1;
    gp->drop_count = 1u;
    gp->drop_target[0] = big_seq;
    gp->data_loss_pct = 2u;
    gp->ack_loss_pct = 2u;
    gp->dup_pct = 2u;
    tcp_diagnostics_reset();
    uint64_t gst = 0, gen = 0;
    nsim_run(&big, 1, 1048576u, 1460u, 300000u, &gst, &gen);
    assert(g_ns_streams[big.server].len == 1048576u);
    tcp_cc_diagnostics_t gcc;
    assert(tcp_get_cc_diagnostics(big.client, &gcc) == 0);
    tcp_diagnostics_t gtd;
    tcp_get_diagnostics(&gtd);
    assert(gcc.in_recovery == 0u);
    assert(gtd.timeout_events == 0u);
    cc_print_metric("cc_1mib_lossy", 1048576u, gst, gen, gtd.retransmissions, &gcc);
    printf("PASS: test_cc_sim_metrics_and_1mib\n");
}

/* ------------------------------------------------------------------------- */
/* BH-NET-P0-007A: bounded out-of-order reassembly regression tests.         */
/* ------------------------------------------------------------------------- */

typedef struct {
    uint8_t  data[4096];
    uint32_t len;
    uint32_t cap;
    uint16_t fixed_window;
    uint16_t free_bytes;
    uint16_t max_per_call;
    uint32_t calls;
    int      use_free_bytes;
} rtest_rx_t;

static rtest_rx_t g_rtest_rx[MAX_SOCKETS];

static uint8_t rpat(uint32_t off) {
    return (uint8_t)(((off * 37u) + 11u) & 0xffu);
}

static void rfill(uint8_t *buf, uint32_t off, uint16_t len) {
    for (uint32_t i = 0; i < (uint32_t)len; i++) {
        buf[i] = rpat(off + i);
    }
}

static uint32_t rtest_deliver(int id, uint32_t src_ip, uint16_t src_port,
                              const uint8_t *data, uint16_t len,
                              uint32_t *out_window) {
    (void)src_ip;
    (void)src_port;
    assert(id >= 0 && id < MAX_SOCKETS);
    rtest_rx_t *r = &g_rtest_rx[id];
    uint32_t freeb = r->use_free_bytes ? (uint32_t)r->free_bytes : (r->cap - r->len);
    uint16_t take = len;
    if ((uint32_t)take > freeb) {
        take = (uint16_t)freeb;
    }
    if (r->max_per_call > 0u && take > r->max_per_call) {
        take = r->max_per_call;
    }
    for (uint16_t i = 0; i < take; i++) {
        assert(r->len < r->cap);
        assert(data[i] == rpat(r->len));
        r->data[r->len++] = data[i];
    }
    r->calls++;
    if (r->use_free_bytes) {
        r->free_bytes = (uint16_t)(r->free_bytes - take);
        if (out_window) {
            *out_window = r->free_bytes;
        }
    } else if (out_window) {
        *out_window = r->fixed_window;
    }
    return take;
}

static void rtest_rx_reset(int sock_id, uint32_t cap, uint16_t window) {
    assert(sock_id >= 0 && sock_id < MAX_SOCKETS);
    memset(&g_rtest_rx[sock_id], 0, sizeof(g_rtest_rx[sock_id]));
    g_rtest_rx[sock_id].cap = cap;
    g_rtest_rx[sock_id].fixed_window = window;
}

typedef struct {
    pair_t   p;
    socket_t *srv;
    uint32_t base;
    uint16_t window;
} rtest_t;

static void rtest_open_pair(rtest_t *t, uint16_t cport, uint16_t sport,
                            uint16_t wnd, uint32_t cap) {
    memset(t, 0, sizeof(*t));
    establish_pair_ex(&t->p, cport, sport, 8192u, wnd);
    t->srv = socket_get(t->p.server);
    assert(t->srv != NULL);
    t->srv->tcp_window = wnd;
    rtest_rx_reset(t->p.server, cap, wnd);
    assert(socket_set_tcp_rx_deliver(t->p.server, rtest_deliver) == 0);
    t->base = t->srv->tcp_ack;
    t->window = wnd;
    cap_reset();
}

static void rtest_setup(rtest_t *t, uint16_t cport, uint16_t sport,
                        uint16_t wnd, uint32_t cap) {
    setup_with_clock(9000ULL);
    rtest_open_pair(t, cport, sport, wnd, cap);
}

static void rtest_inject_abs(rtest_t *t, uint32_t seq, const uint8_t *data,
                             uint16_t len, uint8_t flags) {
    inject_seg(LOOP_IP, t->p.cport, LOOP_IP, t->p.sport,
               seq, t->srv->tcp_snd_una,
               (uint8_t)(TCP_FLAG_ACK | flags), 8192u, data, len);
}

static void rtest_send_raw(rtest_t *t, uint32_t off, const uint8_t *data,
                           uint16_t len, uint8_t flags) {
    rtest_inject_abs(t, t->base + off, data, len, flags);
}

static void rtest_send(rtest_t *t, uint32_t off, uint16_t len, uint8_t flags) {
    uint8_t buf[1500];
    assert(len <= sizeof(buf));
    rfill(buf, off, len);
    rtest_send_raw(t, off, buf, len, flags);
}

static captured_seg_t rtest_pop_ack(void) {
    assert(g_q.count > 0);
    captured_seg_t s = cap_pop();
    assert(seg_payload_len(&s) == 0u);
    assert(seg_hdr(&s)->ack == 1u);
    return s;
}

static void rtest_rst_server(rtest_t *t) {
    inject_seg(LOOP_IP, t->p.cport, LOOP_IP, t->p.sport,
               t->srv->tcp_ack, t->srv->tcp_snd_una,
               TCP_FLAG_RST | TCP_FLAG_ACK, 0u, NULL, 0u);
}

/* 22. Two segments received in reverse order. */
static void test_reasm_two_segments_reverse_order(void) {
    rtest_t t;
    rtest_setup(&t, 42001u, 8201u, 8192u, sizeof(g_rtest_rx[0].data));

    rtest_send(&t, 10u, 10u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base);
    assert(g_rtest_rx[t.p.server].len == 0u);
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 10u && rd.segments_retained == 1u);
    captured_seg_t a = rtest_pop_ack();
    assert(bnet_ntohl(seg_hdr(&a)->ack_seq) == t.base);

    rtest_send(&t, 0u, 10u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 20u);
    assert(g_rtest_rx[t.p.server].len == 20u);
    for (uint32_t i = 0; i < 20u; i++) {
        assert(g_rtest_rx[t.p.server].data[i] == rpat(i));
    }
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u && rd.segments_retained == 0u);
    assert(rd.reassembly_hits >= 1u);
    a = rtest_pop_ack();
    assert(bnet_ntohl(seg_hdr(&a)->ack_seq) == t.base + 20u);
    printf("PASS: test_reasm_two_segments_reverse_order\n");
}

/* 23. Multiple out-of-order segments in scrambled order. */
static void test_reasm_multiple_out_of_order_segments(void) {
    rtest_t t;
    rtest_setup(&t, 42002u, 8202u, 8192u, sizeof(g_rtest_rx[0].data));

    const uint32_t offs[3] = {40u, 10u, 20u};
    for (int i = 0; i < 3; i++) {
        rtest_send(&t, offs[i], 10u, TCP_FLAG_PSH);
    }
    assert(t.srv->tcp_ack == t.base);
    assert(g_rtest_rx[t.p.server].len == 0u);
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    /* [10,20) and [20,30) coalesce; [40,50) stays separate. */
    assert(rd.bytes_retained == 30u && rd.segments_retained == 2u);

    rtest_send(&t, 0u, 10u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 30u);
    assert(g_rtest_rx[t.p.server].len == 30u);
    rtest_send(&t, 30u, 10u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 50u);
    assert(g_rtest_rx[t.p.server].len == 50u);
    for (uint32_t i = 0; i < 50u; i++) {
        assert(g_rtest_rx[t.p.server].data[i] == rpat(i));
    }
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u && rd.segments_retained == 0u);
    printf("PASS: test_reasm_multiple_out_of_order_segments\n");
}

/* 24. Missing segment followed by successful reassembly. */
static void test_reasm_missing_segment_then_reassembly(void) {
    rtest_t t;
    rtest_setup(&t, 42003u, 8203u, 8192u, sizeof(g_rtest_rx[0].data));

    rtest_send(&t, 20u, 10u, TCP_FLAG_PSH);
    rtest_send(&t, 40u, 10u, TCP_FLAG_PSH);
    rtest_send(&t, 30u, 10u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base);
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 30u);

    rtest_send(&t, 0u, 20u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 50u);
    assert(g_rtest_rx[t.p.server].len == 50u);
    for (uint32_t i = 0; i < 50u; i++) {
        assert(g_rtest_rx[t.p.server].data[i] == rpat(i));
    }
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u && rd.segments_retained == 0u);
    printf("PASS: test_reasm_missing_segment_then_reassembly\n");
}

/* 25. Duplicate segment reception. */
static void test_reasm_duplicate_segment(void) {
    rtest_t t;
    rtest_setup(&t, 42004u, 8204u, 8192u, sizeof(g_rtest_rx[0].data));

    rtest_send(&t, 10u, 10u, TCP_FLAG_PSH);
    rtest_send(&t, 10u, 10u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base);
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 10u && rd.segments_retained == 1u);
    assert(rd.duplicate_segments == 1u);

    rtest_send(&t, 0u, 10u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 20u);
    assert(g_rtest_rx[t.p.server].len == 20u);
    for (uint32_t i = 0; i < 20u; i++) {
        assert(g_rtest_rx[t.p.server].data[i] == rpat(i));
    }
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.duplicate_segments == 1u);
    printf("PASS: test_reasm_duplicate_segment\n");
}

/* 26. Partial and complete overlap (with adjacent coalescing). */
static void test_reasm_partial_and_complete_overlap(void) {
    rtest_t t;
    rtest_setup(&t, 42005u, 8205u, 8192u, sizeof(g_rtest_rx[0].data));

    rtest_send(&t, 10u, 20u, TCP_FLAG_PSH);
    rtest_send(&t, 10u, 20u, TCP_FLAG_PSH); /* complete overlap */
    rtest_send(&t, 5u, 15u, TCP_FLAG_PSH);  /* partial overlap, adds [5,10) */
    assert(t.srv->tcp_ack == t.base);
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 25u);
    assert(rd.segments_retained == 1u); /* [5,30) coalesced */
    assert(rd.duplicate_segments == 1u);
    assert(rd.overlap_segments == 1u);
    assert(rd.conflicting_overlaps == 0u);

    rtest_send(&t, 0u, 5u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 30u);
    assert(g_rtest_rx[t.p.server].len == 30u);
    for (uint32_t i = 0; i < 30u; i++) {
        assert(g_rtest_rx[t.p.server].data[i] == rpat(i));
    }
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u);
    printf("PASS: test_reasm_partial_and_complete_overlap\n");
}

/* 27. Conflicting overlapping payload: first accepted bytes win. */
static void test_reasm_conflicting_overlap_first_wins(void) {
    rtest_t t;
    rtest_setup(&t, 42006u, 8206u, 8192u, sizeof(g_rtest_rx[0].data));

    rtest_send(&t, 10u, 10u, TCP_FLAG_PSH);
    uint8_t bad[10];
    for (int i = 0; i < 5; i++) {
        bad[i] = rpat(5u + (uint32_t)i); /* correct new prefix [5,10) */
    }
    for (int i = 5; i < 10; i++) {
        bad[i] = 0xEEu; /* conflicting retransmission for retained [10,15) */
    }
    rtest_send_raw(&t, 5u, bad, 10u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base);
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 15u);
    assert(rd.overlap_segments == 1u);
    assert(rd.conflicting_overlaps == 5u);

    rtest_send(&t, 0u, 5u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 20u);
    assert(g_rtest_rx[t.p.server].len == 20u);
    for (uint32_t i = 0; i < 20u; i++) {
        assert(g_rtest_rx[t.p.server].data[i] == rpat(i));
    }
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u);
    printf("PASS: test_reasm_conflicting_overlap_first_wins\n");
}

/* 28. Segment crossing the receive-window boundary. */
static void test_reasm_segment_crosses_receive_window(void) {
    rtest_t t;
    rtest_setup(&t, 42007u, 8207u, 100u, sizeof(g_rtest_rx[0].data));

    rtest_send(&t, 90u, 30u, TCP_FLAG_PSH); /* only [90,100) is inside */
    assert(t.srv->tcp_ack == t.base);
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 10u && rd.segments_retained == 1u);
    captured_seg_t a = rtest_pop_ack();
    assert(bnet_ntohl(seg_hdr(&a)->ack_seq) == t.base);
    assert(bnet_ntohs(seg_hdr(&a)->window) == 100u);

    rtest_send(&t, 0u, 90u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 100u);
    assert(g_rtest_rx[t.p.server].len == 100u);
    for (uint32_t i = 0; i < 100u; i++) {
        assert(g_rtest_rx[t.p.server].data[i] == rpat(i));
    }
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u);
    printf("PASS: test_reasm_segment_crosses_receive_window\n");
}

/* 29. Invalid sequence numbers are rejected without side effects. */
static void test_reasm_invalid_sequence_numbers(void) {
    rtest_t t;
    rtest_setup(&t, 42008u, 8208u, 100u, sizeof(g_rtest_rx[0].data));

    uint8_t buf[10];
    rfill(buf, 0u, 10u);
    rtest_inject_abs(&t, t.base - 10u, buf, 10u, TCP_FLAG_PSH);
    rtest_inject_abs(&t, t.base + 120u, buf, 10u, TCP_FLAG_PSH);
    rtest_inject_abs(&t, t.base + 100u, buf, 10u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base);
    assert(g_rtest_rx[t.p.server].len == 0u);
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u && rd.segments_retained == 0u);
    assert(rd.stored_segments == 0u);

    rtest_send(&t, 50u, 10u, TCP_FLAG_PSH); /* valid OOO */
    rtest_inject_abs(&t, t.base + 150u, buf, 10u, TCP_FLAG_PSH);
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 10u && rd.stored_segments == 1u);
    printf("PASS: test_reasm_invalid_sequence_numbers\n");
}

/* 30. Sequence-number wraparound during reassembly. */
static void test_reasm_sequence_wraparound(void) {
    rtest_t t;
    rtest_setup(&t, 42009u, 8209u, 8192u, sizeof(g_rtest_rx[0].data));

    t.base = 0xFFFFFFF0u;
    t.srv->tcp_ack = t.base;
    rtest_send(&t, 0x20u, 8u, TCP_FLAG_PSH); /* 0x00000010 */
    rtest_send(&t, 0x18u, 8u, TCP_FLAG_PSH); /* 0x00000008, merges */
    assert(t.srv->tcp_ack == t.base);
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 16u && rd.segments_retained == 1u);

    rtest_send(&t, 0u, 0x18u, TCP_FLAG_PSH); /* wraps across 0 */
    assert(t.srv->tcp_ack == (uint32_t)(t.base + 40u));
    assert(g_rtest_rx[t.p.server].len == 40u);
    for (uint32_t i = 0; i < 40u; i++) {
        assert(g_rtest_rx[t.p.server].data[i] == rpat(i));
    }
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u);
    printf("PASS: test_reasm_sequence_wraparound\n");
}

/* 31. Reassembly-pool exhaustion does not block the earliest gap. */
static void test_reasm_pool_exhaustion(void) {
    rtest_t t;
    rtest_setup(&t, 42010u, 8210u, 8192u, sizeof(g_rtest_rx[0].data));
    assert(tcp_set_reassembly_config(64u, 32u, 2u) == 0);

    rtest_send(&t, 40u, 16u, TCP_FLAG_PSH);
    rtest_send(&t, 80u, 16u, TCP_FLAG_PSH);
    rtest_send(&t, 120u, 16u, TCP_FLAG_PSH); /* exceeds socket quota */
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 32u && rd.segments_retained == 2u);
    assert(rd.pool_exhaustions == 1u);
    assert(t.srv->tcp_ack == t.base);

    /* Pool is full, but the in-order gap segment must still deliver. */
    rtest_send(&t, 0u, 40u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 56u);
    assert(g_rtest_rx[t.p.server].len == 56u);
    for (uint32_t i = 0; i < 56u; i++) {
        assert(g_rtest_rx[t.p.server].data[i] == rpat(i));
    }
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 16u && rd.pool_exhaustions == 1u);

    rtest_send(&t, 56u, 24u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 96u);
    assert(g_rtest_rx[t.p.server].len == 96u);
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u);

    /* Retransmitting the refused segment succeeds once capacity is free. */
    rtest_send(&t, 120u, 16u, TCP_FLAG_PSH);
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 16u);
    rtest_send(&t, 96u, 24u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 136u);
    assert(g_rtest_rx[t.p.server].len == 136u);
    for (uint32_t i = 0; i < 136u; i++) {
        assert(g_rtest_rx[t.p.server].data[i] == rpat(i));
    }
    printf("PASS: test_reasm_pool_exhaustion\n");
}

/* 32. Recovery after reassembly-pool exhaustion. */
static void test_reasm_recovery_after_pool_exhaustion(void) {
    rtest_t t;
    rtest_setup(&t, 42011u, 8211u, 8192u, sizeof(g_rtest_rx[0].data));
    assert(tcp_set_reassembly_config(64u, 32u, 2u) == 0);

    rtest_send(&t, 30u, 16u, TCP_FLAG_PSH);
    rtest_send(&t, 50u, 16u, TCP_FLAG_PSH);
    rtest_send(&t, 70u, 16u, TCP_FLAG_PSH);
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.pool_exhaustions == 1u && rd.bytes_retained == 32u);

    rtest_send(&t, 0u, 30u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 46u);
    assert(g_rtest_rx[t.p.server].len == 46u);
    rtest_send(&t, 46u, 4u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 66u);
    assert(g_rtest_rx[t.p.server].len == 66u);
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u && rd.pool_exhaustions == 1u);

    rtest_send(&t, 70u, 16u, TCP_FLAG_PSH); /* retry now succeeds */
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 16u);
    assert(rd.stored_segments == 3u);
    rtest_send(&t, 66u, 4u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 86u);
    assert(g_rtest_rx[t.p.server].len == 86u);
    for (uint32_t i = 0; i < 86u; i++) {
        assert(g_rtest_rx[t.p.server].data[i] == rpat(i));
    }
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u && rd.segments_retained == 0u);
    printf("PASS: test_reasm_recovery_after_pool_exhaustion\n");
}

/* 33. Multiple independent sockets with isolated reassembly state. */
static void test_reasm_multiple_independent_sockets(void) {
    setup_with_clock(9000ULL);
    assert(tcp_set_reassembly_config(64u, 32u, 2u) == 0);
    rtest_t a, b;
    rtest_open_pair(&a, 42012u, 8212u, 8192u, sizeof(g_rtest_rx[0].data));
    rtest_open_pair(&b, 42013u, 8213u, 8192u, sizeof(g_rtest_rx[0].data));

    rtest_send(&a, 40u, 16u, TCP_FLAG_PSH);
    rtest_send(&a, 80u, 16u, TCP_FLAG_PSH);
    rtest_send(&a, 120u, 16u, TCP_FLAG_PSH);
    rtest_send(&b, 40u, 16u, TCP_FLAG_PSH);
    rtest_send(&b, 80u, 16u, TCP_FLAG_PSH);

    tcp_reassembly_diagnostics_t rda, rdb;
    assert(tcp_get_reassembly_diagnostics(a.p.server, &rda) == 0);
    assert(tcp_get_reassembly_diagnostics(b.p.server, &rdb) == 0);
    assert(rda.bytes_retained == 32u && rda.pool_exhaustions == 1u);
    assert(rdb.bytes_retained == 32u && rdb.pool_exhaustions == 0u);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.reasm_bytes_used == 64u && td.reasm_segments_used == 4u);

    /* Reset socket A: only A's entries are released. */
    rtest_rst_server(&a);
    assert(a.srv->tcp_state == TCP_STATE_CLOSED);
    tcp_get_diagnostics(&td);
    assert(td.reasm_bytes_used == 32u && td.reasm_segments_used == 2u);
    assert(tcp_get_reassembly_diagnostics(b.p.server, &rdb) == 0);
    assert(rdb.bytes_retained == 32u && rdb.segments_retained == 2u);

    /* Socket B still reassembles and delivers its independent stream. */
    rtest_send(&b, 0u, 40u, TCP_FLAG_PSH);
    assert(b.srv->tcp_ack == b.base + 56u);
    rtest_send(&b, 56u, 24u, TCP_FLAG_PSH);
    assert(b.srv->tcp_ack == b.base + 96u);
    assert(g_rtest_rx[b.p.server].len == 96u);
    assert(g_rtest_rx[a.p.server].len == 0u);
    for (uint32_t i = 0; i < 96u; i++) {
        assert(g_rtest_rx[b.p.server].data[i] == rpat(i));
    }
    tcp_get_diagnostics(&td);
    assert(td.reasm_bytes_used == 0u && td.reasm_segments_used == 0u);
    printf("PASS: test_reasm_multiple_independent_sockets\n");
}

/* 34. Receive-window contraction and reopening. */
static void test_reasm_receive_window_contraction_reopening(void) {
    rtest_t t;
    rtest_setup(&t, 42014u, 8214u, 200u, sizeof(g_rtest_rx[0].data));

    rtest_send(&t, 50u, 50u, TCP_FLAG_PSH);
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 50u);
    assert(rd.available_rcv_bytes == 150u);

    cap_reset();
    assert(tcp_advertise_window(t.p.server, 100u) == 0);
    captured_seg_t a = rtest_pop_ack();
    assert(bnet_ntohs(seg_hdr(&a)->window) == 100u);
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.available_rcv_bytes == 50u);

    rtest_send(&t, 160u, 20u, TCP_FLAG_PSH); /* outside contracted window */
    assert(t.srv->tcp_ack == t.base);
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 50u);

    rtest_send(&t, 20u, 20u, TCP_FLAG_PSH); /* inside contracted window */
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 70u && rd.available_rcv_bytes == 30u);

    cap_reset();
    assert(tcp_advertise_window(t.p.server, 200u) == 0);
    a = rtest_pop_ack();
    assert(bnet_ntohs(seg_hdr(&a)->window) == 200u);
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.available_rcv_bytes == 130u);

    rtest_send(&t, 120u, 20u, TCP_FLAG_PSH); /* now inside reopened window */
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 90u);

    rtest_send(&t, 0u, 20u, TCP_FLAG_PSH);
    rtest_send(&t, 40u, 10u, TCP_FLAG_PSH);
    rtest_send(&t, 100u, 20u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 140u);
    assert(g_rtest_rx[t.p.server].len == 140u);
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u && rd.available_rcv_bytes == 200u);

    /* The segment rejected during contraction is retransmitted and accepted. */
    rtest_send(&t, 160u, 20u, TCP_FLAG_PSH);
    rtest_send(&t, 140u, 20u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 180u);
    assert(g_rtest_rx[t.p.server].len == 180u);
    for (uint32_t i = 0; i < 180u; i++) {
        assert(g_rtest_rx[t.p.server].data[i] == rpat(i));
    }
    printf("PASS: test_reasm_receive_window_contraction_reopening\n");
}

/* 35. Slow application reader applies backpressure to reassembly. */
static void test_reasm_slow_application_reader(void) {
    rtest_t t;
    rtest_setup(&t, 42015u, 8215u, 512u, sizeof(g_rtest_rx[0].data));
    rtest_rx_t *r = &g_rtest_rx[t.p.server];
    r->use_free_bytes = 1;
    r->free_bytes = 8u;
    assert(tcp_advertise_window(t.p.server, 8u) == 0);
    cap_reset();

    rtest_send(&t, 0u, 20u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 8u);
    assert(r->len == 8u);
    assert(t.srv->tcp_window == 0u);
    captured_seg_t a = rtest_pop_ack();
    assert(bnet_ntohl(seg_hdr(&a)->ack_seq) == t.base + 8u);
    assert(bnet_ntohs(seg_hdr(&a)->window) == 0u);

    r->free_bytes = 16u;
    assert(tcp_advertise_window(t.p.server, 16u) == 0);
    cap_reset();
    rtest_send(&t, 16u, 8u, TCP_FLAG_PSH); /* queued while app slow */
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 8u && rd.available_rcv_bytes == 8u);
    cap_reset();

    rtest_send(&t, 8u, 8u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 24u);
    assert(r->len == 24u);
    assert(r->free_bytes == 0u && t.srv->tcp_window == 0u);
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u && rd.available_rcv_bytes == 0u);
    a = rtest_pop_ack();
    assert(bnet_ntohl(seg_hdr(&a)->ack_seq) == t.base + 24u);

    /* Zero window rejects out-of-order payload without retaining it. */
    rtest_send(&t, 50u, 10u, TCP_FLAG_PSH);
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u && r->len == 24u);
    cap_reset();

    /* Application reads: window reopens and remaining data reassembles. */
    r->free_bytes = 30u;
    assert(tcp_advertise_window(t.p.server, 30u) == 0);
    cap_reset();
    rtest_send(&t, 40u, 10u, TCP_FLAG_PSH);
    rtest_send(&t, 24u, 16u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 50u);
    assert(r->len == 50u);
    for (uint32_t i = 0; i < 50u; i++) {
        assert(r->data[i] == rpat(i));
    }
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u);
    printf("PASS: test_reasm_slow_application_reader\n");
}

/* 36. Out-of-order FIN: EOF follows all preceding payload. */
static void test_reasm_out_of_order_fin(void) {
    rtest_t t;
    rtest_setup(&t, 42016u, 8216u, 8192u, sizeof(g_rtest_rx[0].data));

    rtest_send(&t, 20u, 10u, (uint8_t)(TCP_FLAG_PSH | TCP_FLAG_FIN));
    assert(t.srv->tcp_state == TCP_STATE_ESTABLISHED);
    assert(t.srv->tcp_ack == t.base);
    assert(g_rtest_rx[t.p.server].len == 0u);
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 10u);
    assert(rd.fin_pending == 1u && rd.fin_seq == t.base + 30u);
    captured_seg_t a = rtest_pop_ack();
    assert(bnet_ntohl(seg_hdr(&a)->ack_seq) == t.base);

    rtest_send(&t, 0u, 20u, TCP_FLAG_PSH);
    assert(t.srv->tcp_ack == t.base + 31u);
    assert(g_rtest_rx[t.p.server].len == 30u);
    for (uint32_t i = 0; i < 30u; i++) {
        assert(g_rtest_rx[t.p.server].data[i] == rpat(i));
    }
    assert(t.srv->tcp_state == TCP_STATE_CLOSE_WAIT);
    assert(t.srv->tcp_fin_received == 1u);
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u && rd.fin_pending == 0u);
    a = rtest_pop_ack();
    assert(bnet_ntohl(seg_hdr(&a)->ack_seq) == t.base + 31u);
    printf("PASS: test_reasm_out_of_order_fin\n");
}

/* 37. Reset and close during reassembly release pool resources. */
static void test_reasm_reset_and_close_cleanup(void) {
    rtest_t t;
    rtest_setup(&t, 42017u, 8217u, 8192u, sizeof(g_rtest_rx[0].data));
    rtest_send(&t, 10u, 20u, TCP_FLAG_PSH);
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 20u && rd.global_bytes_used == 20u);

    rtest_rst_server(&t);
    assert(t.srv->tcp_state == TCP_STATE_CLOSED);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.reasm_bytes_used == 0u && td.reasm_segments_used == 0u);
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u && rd.segments_retained == 0u);

    /* Graceful close clears retained payload immediately. */
    rtest_setup(&t, 42018u, 8218u, 8192u, sizeof(g_rtest_rx[0].data));
    rtest_send(&t, 10u, 20u, TCP_FLAG_PSH);
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 20u);
    cap_reset();
    assert(tcp_close(t.p.server) == 0);
    assert(t.srv->tcp_state == TCP_STATE_FIN_WAIT_1);
    tcp_get_diagnostics(&td);
    assert(td.reasm_bytes_used == 0u && td.reasm_segments_used == 0u);
    assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
    assert(rd.bytes_retained == 0u);

    /* Hard close frees the slot and the pool remains usable. */
    rtest_setup(&t, 42019u, 8219u, 8192u, sizeof(g_rtest_rx[0].data));
    rtest_send(&t, 10u, 20u, TCP_FLAG_PSH);
    assert(socket_close(t.p.server) == 0);
    assert(socket_close(t.p.client) == 0);
    tcp_get_diagnostics(&td);
    assert(td.reasm_bytes_used == 0u && td.reasm_segments_used == 0u);
    int fresh = socket_create();
    assert(fresh >= 0);
    assert(socket_close(fresh) == 0);
    printf("PASS: test_reasm_reset_and_close_cleanup\n");
}

/* 38. Repeated socket creation and destruction leaves no pool residue. */
static void test_reasm_repeated_socket_lifecycle(void) {
    setup_with_clock(10000ULL);
    for (int iter = 0; iter < 10000; iter++) {
        rtest_t t;
        rtest_open_pair(&t, 42020u, 8220u, 8192u, sizeof(g_rtest_rx[0].data));
        rtest_send(&t, 10u, 16u, TCP_FLAG_PSH);
        tcp_reassembly_diagnostics_t rd;
        assert(tcp_get_reassembly_diagnostics(t.p.server, &rd) == 0);
        assert(rd.bytes_retained == 16u && rd.segments_retained == 1u);
        if ((iter & 1) == 0) {
            tcp_abort(t.p.server);
        }
        assert(socket_close(t.p.server) == 0);
        assert(socket_close(t.p.client) == 0);
        assert(socket_close(t.p.listener) == 0);
        tcp_diagnostics_t td;
        tcp_get_diagnostics(&td);
        assert(td.reasm_bytes_used == 0u && td.reasm_segments_used == 0u);
        cap_reset();
    }
    printf("PASS: test_reasm_repeated_socket_lifecycle\n");
}

/* 39. Deterministic randomized reordering, loss and duplication. */
static void test_reasm_randomized_impairment(void) {
    nsim_setup(0xE0000000u, 0xEEEEu);
    ns_conn_t c;
    nsim_open_conn(&c, 42030u, 8230u, 8192u, 8192u, 0xE1u,
                   g_ns_rx_a, sizeof(g_ns_rx_a));
    nsim_pair_t *p = &g_ns.pairs[c.pair_index];
    p->delay_ms = 8u;
    p->jitter_ms = 24u;
    p->impair = 1;
    p->data_loss_pct = 3u;
    p->ack_loss_pct = 2u;
    p->dup_pct = 5u;
    tcp_diagnostics_reset();
    uint64_t st = 0, en = 0;
    nsim_run(&c, 1, 120000u, 1000u, 150000u, &st, &en);
    assert(g_ns_streams[c.server].len == 120000u);
    assert(p->reordered > 0u);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.reasm_stored_segments > 0u);
    assert(td.reasm_hits > 0u);
    assert(td.reasm_peak_bytes > 0u);
    assert(td.reasm_pool_exhaustions == 0u);
    assert(td.reasm_bytes_used == 0u);
    assert(td.reasm_segments_used == 0u);
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(c.server, &rd) == 0);
    assert(rd.bytes_retained == 0u && rd.segments_retained == 0u);
    cc_print_metric("reasm_random_impairment", 120000u, st, en,
                    td.retransmissions, &(tcp_cc_diagnostics_t){0});
    printf("PASS: test_reasm_randomized_impairment "
           "(stored=%u hits=%u dup=%u overlap=%u conflict=%u exhaust=%u "
           "peak=%u)\n",
           td.reasm_stored_segments, td.reasm_hits,
           td.reasm_duplicate_segments, td.reasm_overlap_segments,
           td.reasm_conflicting_overlaps, td.reasm_pool_exhaustions,
           td.reasm_peak_bytes);
}

/* 40. Before/after 1 MiB benchmark: identical workload, seeds and network
 * parameters, with reassembly disabled then enabled. */
typedef struct {
    uint64_t sim_ms;
    uint32_t retx;
    uint32_t fast_retx;
    uint32_t recoveries;
    uint32_t timeout_red;
    uint32_t peak_inflight;
    uint32_t cwnd;
    uint32_t reasm_stored;
    uint32_t reasm_hits;
    uint32_t reasm_dup;
    uint32_t reasm_overlap;
    uint32_t reasm_conflict;
    uint32_t reasm_exhaust;
    uint32_t reasm_peak_bytes;
    uint32_t reasm_bytes_used;
} reasm_perf_t;

static void run_reasm_1mib_scenario(int reassembly_enabled, uint32_t *out_start_seq,
                                    reasm_perf_t *out) {
    nsim_setup(0xD0000000u, 0xDDDDu);
    ns_conn_t c;
    nsim_open_conn(&c, 41022u, 8122u, 8192u, 8192u, 0xD1u,
                   g_ns_rx_big, sizeof(g_ns_rx_big));
    nsim_pair_t *p = &g_ns.pairs[c.pair_index];
    uint32_t big_seq = socket_get(c.client)->tcp_seq;
    if (out_start_seq) {
        *out_start_seq = big_seq;
    }
    p->delay_ms = 10u;
    p->jitter_ms = 5u;
    p->impair = 1;
    p->drop_count = 1u;
    p->drop_target[0] = big_seq;
    p->data_loss_pct = 2u;
    p->ack_loss_pct = 2u;
    p->dup_pct = 2u;
    if (!reassembly_enabled) {
        assert(tcp_set_reassembly_config(0u, 0u, 0u) == 0);
    }
    tcp_diagnostics_reset();
    uint64_t st = 0, en = 0;
    nsim_run(&c, 1, 1048576u, 1460u, 400000u, &st, &en);
    assert(g_ns_streams[c.server].len == 1048576u);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    tcp_cc_diagnostics_t cc;
    assert(tcp_get_cc_diagnostics(c.client, &cc) == 0);
    tcp_reassembly_diagnostics_t rd;
    assert(tcp_get_reassembly_diagnostics(c.server, &rd) == 0);
    memset(out, 0, sizeof(*out));
    out->sim_ms = (en > st) ? (en - st) : 1ull;
    out->retx = td.retransmissions;
    out->fast_retx = td.fast_retransmits;
    out->recoveries = td.recovery_episodes;
    out->timeout_red = td.timeout_reductions;
    out->peak_inflight = td.peak_inflight_bytes;
    out->cwnd = cc.cwnd_bytes;
    out->reasm_stored = td.reasm_stored_segments;
    out->reasm_hits = td.reasm_hits;
    out->reasm_dup = td.reasm_duplicate_segments;
    out->reasm_overlap = td.reasm_overlap_segments;
    out->reasm_conflict = td.reasm_conflicting_overlaps;
    out->reasm_exhaust = td.reasm_pool_exhaustions;
    out->reasm_peak_bytes = td.reasm_peak_bytes;
    out->reasm_bytes_used = td.reasm_bytes_used;
    assert(rd.bytes_retained == 0u && rd.segments_retained == 0u);
}

static void reasm_print_perf(const char *label, const reasm_perf_t *m) {
    uint64_t goodput = (1048576ull * 1000ull) / m->sim_ms;
    printf("METRIC reasm_%s: bytes=1048576 sim_ms=%llu goodput_Bps=%llu "
           "retx=%u fast_retx=%u recoveries=%u timeout_red=%u "
           "peak_inflight=%u cwnd=%u reasm_stored=%u reasm_hits=%u "
           "reasm_dup=%u reasm_overlap=%u reasm_conflict=%u "
           "reasm_exhaust=%u reasm_peak_bytes=%u reasm_bytes_used=%u\n",
           label, (unsigned long long)m->sim_ms, (unsigned long long)goodput,
           m->retx, m->fast_retx, m->recoveries, m->timeout_red,
           m->peak_inflight, m->cwnd, m->reasm_stored, m->reasm_hits,
           m->reasm_dup, m->reasm_overlap, m->reasm_conflict,
           m->reasm_exhaust, m->reasm_peak_bytes, m->reasm_bytes_used);
}

static void test_reasm_metrics_before_after_1mib(void) {
    uint32_t base_seq = 0u, opt_seq = 0u;
    reasm_perf_t base, opt;
    run_reasm_1mib_scenario(0, &base_seq, &base);
    assert(base.reasm_stored == 0u && base.reasm_hits == 0u);
    run_reasm_1mib_scenario(1, &opt_seq, &opt);
    assert(base_seq == opt_seq);
    assert(opt.reasm_stored > 0u && opt.reasm_hits > 0u);
    assert(opt.reasm_bytes_used == 0u);
    assert(opt.sim_ms <= base.sim_ms);
    assert(opt.retx <= base.retx);
    reasm_print_perf("baseline_1mib", &base);
    reasm_print_perf("optimized_1mib", &opt);
    printf("PASS: test_reasm_metrics_before_after_1mib\n");
}

static void test_sack_negotiation_success_and_fallback(void) {
    setup_with_clock(1000ULL);
    tcp_set_sack_enabled(1);
    pair_t p;
    establish_pair(&p, 41001u, 8101u);
    tcp_sack_diagnostics_t sd;
    assert(tcp_get_sack_diagnostics(p.client, &sd) == 0);
    assert(sd.sack_permitted_local == 1u && sd.sack_permitted_remote == 1u);
    assert(tcp_get_sack_diagnostics(p.server, &sd) == 0);
    assert(sd.sack_permitted_local == 1u && sd.sack_permitted_remote == 1u);

    setup_with_clock(1000ULL);
    tcp_set_sack_enabled(0);
    establish_pair(&p, 41002u, 8102u);
    assert(tcp_get_sack_diagnostics(p.client, &sd) == 0);
    assert(sd.sack_permitted_local == 0u && sd.sack_permitted_remote == 0u);
    assert(tcp_get_sack_diagnostics(p.server, &sd) == 0);
    assert(sd.sack_permitted_local == 0u && sd.sack_permitted_remote == 0u);
    tcp_set_sack_enabled(1);
    printf("PASS: test_sack_negotiation_success_and_fallback\n");
}

static void test_sack_receiver_generation(void) {
    setup_with_clock(1000ULL);
    tcp_set_sack_enabled(1);
    pair_t p;
    establish_pair(&p, 41011u, 8111u);
    socket_t *cli = socket_get(p.client);
    assert(cli != NULL);
    uint32_t base = cli->tcp_seq;

    uint8_t data1[100];
    memset(data1, 'a', sizeof(data1));
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data1, 100u) == TCP_TX_OK);
    captured_seg_t seg1 = cap_pop();
    assert(tcp_rx(&seg1.nb, seg1.src_ip, seg1.dst_ip) == 0);
    assert(g_q.count == 1u);
    (void)cap_pop(); /* in-order ACK */

    uint8_t data2[100];
    memset(data2, 'b', sizeof(data2));
    inject_seg(LOOP_IP, p.cport, LOOP_IP, p.sport,
               base + 200u, cli->tcp_ack, TCP_FLAG_ACK | TCP_FLAG_PSH, 8192u,
               data2, 100u);
    assert(g_q.count == 1u);
    captured_seg_t ack = cap_pop();
    tcphdr_t *h = seg_hdr(&ack);
    assert(h->ack == 1u);
    uint8_t *opt = (uint8_t *)h + 20u;
    uint16_t optend = (uint16_t)(h->doff * 4u);
    int found = 0;
    uint16_t pos = 0u;
    while (pos + 2u <= (uint16_t)(optend - 20u)) {
        uint8_t kind = opt[pos];
        if (kind == 0u) break;
        if (kind == 1u) { pos++; continue; }
        uint8_t len = opt[pos + 1u];
        assert(len >= 2u);
        if (kind == 5u) {
            uint32_t left = ((uint32_t)opt[pos + 2u] << 24) | ((uint32_t)opt[pos + 3u] << 16) |
                            ((uint32_t)opt[pos + 4u] << 8) | (uint32_t)opt[pos + 5u];
            uint32_t right = ((uint32_t)opt[pos + 6u] << 24) | ((uint32_t)opt[pos + 7u] << 16) |
                             ((uint32_t)opt[pos + 8u] << 8) | (uint32_t)opt[pos + 9u];
            assert(left == base + 200u);
            assert(right == base + 300u);
            found = 1;
        }
        pos = (uint16_t)(pos + len);
    }
    assert(found == 1);
    printf("PASS: test_sack_receiver_generation\n");
}

static void test_sack_sender_scoreboard(void) {
    setup_with_clock(1000ULL);
    tcp_set_sack_enabled(1);
    pair_t p;
    establish_pair(&p, 41021u, 8121u);
    socket_t *cli = socket_get(p.client);
    socket_t *srv = socket_get(p.server);
    assert(cli && srv);
    uint32_t base = cli->tcp_seq;

    uint8_t data[100];
    memset(data, 'x', sizeof(data));
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 100u) == TCP_TX_OK);
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 100u) == TCP_TX_OK);

    uint8_t opts[10];
    opts[0] = 5u; opts[1] = 10u;
    uint32_t left = base + 100u;
    uint32_t right = base + 200u;
    opts[2] = (uint8_t)((left >> 24) & 0xFFu);
    opts[3] = (uint8_t)((left >> 16) & 0xFFu);
    opts[4] = (uint8_t)((left >> 8) & 0xFFu);
    opts[5] = (uint8_t)(left & 0xFFu);
    opts[6] = (uint8_t)((right >> 24) & 0xFFu);
    opts[7] = (uint8_t)((right >> 16) & 0xFFu);
    opts[8] = (uint8_t)((right >> 8) & 0xFFu);
    opts[9] = (uint8_t)(right & 0xFFu);

    inject_seg_opts(LOOP_IP, p.sport, LOOP_IP, p.cport,
                    srv->tcp_seq, base, TCP_FLAG_ACK, 8192u,
                    NULL, 0u, opts, 10u);

    tcp_sack_diagnostics_t sd;
    assert(tcp_get_sack_diagnostics(p.client, &sd) == 0);
    assert(sd.scoreboard_entries == 2u);
    assert(sd.sacked_segments == 1u);
    assert(sd.missing_segments == 1u);
    assert(sd.sack_blocks_received >= 1u);
    printf("PASS: test_sack_sender_scoreboard\n");
}

static void test_sack_malformed_options(void) {
    setup_with_clock(1000ULL);
    tcp_set_sack_enabled(1);
    pair_t p;
    establish_pair(&p, 41031u, 8131u);
    socket_t *srv = socket_get(p.server);
    assert(srv != NULL);

    socket_t *cli = socket_get(p.client);
    assert(cli != NULL);
    uint8_t bad_opts[2] = { 4u, 3u }; /* invalid SACK permitted length */
    netbuf_t nb;
    build_tcp_seg_opts(&nb, LOOP_IP, p.sport, LOOP_IP, p.cport,
                       srv->tcp_seq, cli->tcp_snd_una, TCP_FLAG_ACK, 8192u,
                       NULL, 0u, bad_opts, 2u);
    assert(tcp_rx(&nb, LOOP_IP, LOOP_IP) == -1);
    printf("PASS: test_sack_malformed_options\n");
}

static void test_sack_unnegotiated_ignored(void) {
    setup_with_clock(1000ULL);
    tcp_set_sack_enabled(0);
    pair_t p;
    establish_pair(&p, 41041u, 8141u);
    tcp_set_sack_enabled(1);
    socket_t *cli = socket_get(p.client);
    socket_t *srv = socket_get(p.server);
    assert(cli && srv);
    uint8_t data[100]; memset(data, 'y', sizeof(data));
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 100u) == TCP_TX_OK);

    uint8_t opts[10];
    opts[0]=5u; opts[1]=10u;
    uint32_t left = cli->tcp_seq; /* arbitrary */
    uint32_t right = left + 10u;
    opts[2]=(uint8_t)((left>>24)&0xFFu); opts[3]=(uint8_t)((left>>16)&0xFFu);
    opts[4]=(uint8_t)((left>>8)&0xFFu); opts[5]=(uint8_t)(left&0xFFu);
    opts[6]=(uint8_t)((right>>24)&0xFFu); opts[7]=(uint8_t)((right>>16)&0xFFu);
    opts[8]=(uint8_t)((right>>8)&0xFFu); opts[9]=(uint8_t)(right&0xFFu);
    inject_seg_opts(LOOP_IP, p.sport, LOOP_IP, p.cport,
                    srv->tcp_seq, cli->tcp_snd_una, TCP_FLAG_ACK, 8192u,
                    NULL, 0u, opts, 10u);
    tcp_sack_diagnostics_t sd;
    assert(tcp_get_sack_diagnostics(p.client, &sd) == 0);
    assert(sd.sack_blocks_received == 0u);
    printf("PASS: test_sack_unnegotiated_ignored\n");
}

static uint16_t reference_checksum(const uint8_t *data, size_t len) {
    uint64_t sum = 0u;
    while (len >= 2u) {
        sum += ((uint16_t)data[0] << 8) | data[1];
        data += 2u;
        len -= 2u;
    }
    if (len != 0u) {
        sum += (uint16_t)data[0] << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xffffu) + (sum >> 16);
    }
    return (uint16_t)~sum;
}

static void assert_checksum_wire_value(uint16_t actual, uint16_t expected) {
    uint8_t actual_bytes[sizeof(actual)];
    memcpy(actual_bytes, &actual, sizeof(actual));
    assert(actual_bytes[0] == (uint8_t)(expected >> 8));
    assert(actual_bytes[1] == (uint8_t)expected);
}

static uint8_t g_offload_rx_data[32];
static uint16_t g_offload_rx_len;

static void capture_udp_payload(int id, uint32_t src_ip, uint16_t src_port,
                                const uint8_t *data, uint16_t len) {
    (void)id;
    (void)src_ip;
    (void)src_port;
    assert(len <= sizeof(g_offload_rx_data));
    memcpy(g_offload_rx_data, data, len);
    g_offload_rx_len = len;
}

static uint16_t reference_transport_checksum(const uint8_t *segment, size_t len,
                                            const uint8_t src[4],
                                            const uint8_t dst[4],
                                            uint8_t protocol) {
    uint8_t pseudo[12 + NETBUF_MAX_SIZE];
    assert(len <= NETBUF_MAX_SIZE);
    memcpy(pseudo, src, 4u);
    memcpy(pseudo + 4u, dst, 4u);
    pseudo[8] = 0u;
    pseudo[9] = protocol;
    pseudo[10] = (uint8_t)(len >> 8);
    pseudo[11] = (uint8_t)len;
    memcpy(pseudo + 12u, segment, len);
    return reference_checksum(pseudo, 12u + len);
}

static void test_independent_checksum_reference(void) {
    uint8_t storage[NETBUF_MAX_SIZE + 1u];
    uint8_t *data = storage + 1u;
    uint32_t seed = 0x4e455431u;
    for (size_t i = 0; i < NETBUF_MAX_SIZE; i++) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        data[i] = (uint8_t)seed;
    }

    for (size_t len = 0; len <= NETBUF_MAX_SIZE; len++) {
        uint16_t expected = reference_checksum(data, len);
        assert_checksum_wire_value(net_csum_finalize(net_csum_partial(data, len, 0u)),
                                   expected);
        size_t split = (len * 37u) % (len + 1u);
        uint32_t partial = net_csum_partialv(data, split, data + split, len - split, 0u);
        assert_checksum_wire_value(net_csum_finalize(partial), expected);
    }

    const uint8_t src[4] = {10u, 0u, 2u, 15u};
    const uint8_t dst[4] = {10u, 0u, 2u, 1u};
    for (size_t len = 0; len <= NETBUF_MAX_SIZE; len++) {
        uint16_t tcp_expected = reference_transport_checksum(data, len, src, dst, 6u);
        assert_checksum_wire_value(net_csum_tcp_ipv4(data, len, LOCAL_IP,
                                                     IPV4_ADDR(10, 0, 2, 1)),
                                   tcp_expected);
        uint16_t udp_expected = reference_transport_checksum(data, len, src, dst, 17u);
        if (udp_expected == 0u) {
            udp_expected = 0xffffu;
        }
        assert_checksum_wire_value(net_csum_udp_ipv4(data, len, LOCAL_IP,
                                                     IPV4_ADDR(10, 0, 2, 1)),
                                   udp_expected);
    }
    printf("PASS: test_independent_checksum_reference\n");
}

static void test_tx_checksum_offload_software_fallback(void) {
    static const uint8_t payload[] = {0x42u, 0x48u, 0x2du, 0x4eu, 0x45u};
    setup_with_clock(1000ULL);
    int receiver = socket_create();
    assert(receiver >= 0);
    assert(socket_bind(receiver, LOOP_IP, 9001u) == 0);
    assert(socket_set_rx_callback(receiver, capture_udp_payload) == 0);
    memset(g_offload_rx_data, 0, sizeof(g_offload_rx_data));
    g_offload_rx_len = 0u;

    netbuf_t nb;
    netbuf_init(&nb);
    uint8_t *data = netbuf_put(&nb, sizeof(payload));
    assert(data != NULL);
    memcpy(data, payload, sizeof(payload));
    udphdr_t *udp = (udphdr_t *)netbuf_push(&nb, sizeof(*udp));
    assert(udp != NULL);
    memset(udp, 0, sizeof(*udp));
    udp->source = bnet_htons(9000u);
    udp->dest = bnet_htons(9001u);
    udp->len = bnet_htons((uint16_t)(sizeof(*udp) + sizeof(payload)));
    nb.flags = NETBUF_F_TX_IP_CSUM_PARTIAL | NETBUF_F_TX_L4_CSUM_PARTIAL;

    assert(ipv4_tx(&nb, LOOP_IP, IPPROTO_UDP) == 0);
    assert((nb.flags & NETBUF_F_TX_IP_CSUM_PARTIAL) == 0u);
    assert((nb.flags & NETBUF_F_TX_L4_CSUM_PARTIAL) == 0u);
    assert((nb.flags & NETBUF_F_TX_IP_CSUM_DONE) != 0u);
    assert((nb.flags & NETBUF_F_TX_L4_CSUM_DONE) != 0u);
    assert(g_offload_rx_len == sizeof(payload));
    assert(memcmp(g_offload_rx_data, payload, sizeof(payload)) == 0);

    netbuf_init(&nb);
    nb.flags = NETBUF_F_TX_IP_CSUM_PARTIAL | NETBUF_F_TX_IP_CSUM_DONE;
    assert(ipv4_tx(&nb, LOOP_IP, IPPROTO_UDP) == -1);
    assert(socket_close(receiver) == 0);
    printf("PASS: test_tx_checksum_offload_software_fallback\n");
}

static void test_rx_checksum_advisory_flags_do_not_bypass_validation(void) {
    setup_with_clock(1000ULL);
    pair_t p;
    establish_pair(&p, 41990u, 8190u);
    socket_t *server = socket_get(p.server);
    assert(server != NULL);
    uint32_t ack_before = server->tcp_ack;
    netbuf_t invalid_offset;
    build_tcp_seg(&invalid_offset, LOOP_IP, p.cport, LOOP_IP, p.sport,
                  server->tcp_ack, server->tcp_seq, TCP_FLAG_ACK,
                  8192u, NULL, 0u);
    ((tcphdr_t *)netbuf_data(&invalid_offset))->doff = 4u;
    assert(tcp_rx(&invalid_offset, LOOP_IP, LOOP_IP) == -1);
    ((tcphdr_t *)netbuf_data(&invalid_offset))->doff = 15u;
    assert(tcp_rx(&invalid_offset, LOOP_IP, LOOP_IP) == -1);

    static const uint8_t payload[] = {0x31u, 0x32u, 0x33u};
    netbuf_t nb;
    build_tcp_seg(&nb, LOOP_IP, p.cport, LOOP_IP, p.sport,
                  server->tcp_ack, server->tcp_seq, TCP_FLAG_ACK,
                  8192u, payload, sizeof(payload));
    ((tcphdr_t *)netbuf_data(&nb))->check ^= 0x0100u;
    nb.flags = NETBUF_F_RX_L4_CSUM_OK;
    assert(tcp_rx(&nb, LOOP_IP, LOOP_IP) == -1);
    assert(server->tcp_ack == ack_before);
    assert(server->tcp_state == TCP_STATE_ESTABLISHED);
    printf("PASS: test_rx_checksum_advisory_flags_do_not_bypass_validation\n");
}

static uint32_t mutation_next(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void test_packet_boundary_and_mutation_regressions(void) {
    netbuf_t nb;
    netbuf_init(&nb);
    assert(netbuf_len(&nb) == 0u);
    assert(netbuf_data(&nb) != NULL);
    nb.head = 5u;
    nb.tail = 4u;
    assert(netbuf_len(&nb) == 0u);
    assert(netbuf_data(&nb) == NULL);
    assert(netbuf_push(&nb, 1u) == NULL);
    assert(netbuf_pull(&nb, 0u) == NULL);
    assert(netbuf_put(&nb, 0u) == NULL);

    netbuf_init(&nb);
    nb.size = NETBUF_MAX_SIZE + 1u;
    assert(netbuf_data(&nb) == NULL);
    assert(netbuf_put(&nb, 0u) == NULL);

    netbuf_init(&nb);
    nb.tail = NETBUF_MAX_SIZE;
    assert(netbuf_put(&nb, 1u) == NULL);
    assert(nb.tail == NETBUF_MAX_SIZE);

    ipv4_set_local_ip(LOCAL_IP);
    netbuf_init(&nb);
    iphdr_t *ip = (iphdr_t *)netbuf_put(&nb, sizeof(*ip));
    assert(ip != NULL);
    memset(ip, 0, sizeof(*ip));
    ip->version = 4u;
    ip->ihl = 5u;
    ip->tot_len = bnet_htons((uint16_t)(sizeof(*ip) - 1u));
    ip->frag_off = bnet_htons(0x4000u);
    ip->daddr = IPV4_ADDR(192, 0, 2, 1);
    ip->check = net_csum_finalize(net_csum_partial(ip, sizeof(*ip), 0u));
    assert(ipv4_rx(&nb) == -1);

    ip->tot_len = bnet_htons((uint16_t)(sizeof(*ip) + 1u));
    ip->check = 0u;
    ip->check = net_csum_finalize(net_csum_partial(ip, sizeof(*ip), 0u));
    assert(ipv4_rx(&nb) == -1);

    ip->tot_len = bnet_htons(sizeof(*ip));
    ip->frag_off = bnet_htons(0x2000u);
    ip->check = 0u;
    ip->check = net_csum_finalize(net_csum_partial(ip, sizeof(*ip), 0u));
    assert(ipv4_rx(&nb) == -1);
    ip->frag_off = bnet_htons(0x8000u);
    ip->check = 0u;
    ip->check = net_csum_finalize(net_csum_partial(ip, sizeof(*ip), 0u));
    assert(ipv4_rx(&nb) == -1);

    ip->frag_off = bnet_htons(0x4000u);
    ip->ihl = 6u;
    ip->check = 0u;
    ip->check = net_csum_finalize(net_csum_partial(ip, sizeof(*ip), 0u));
    assert(ipv4_rx(&nb) == -1);
    ip->ihl = 5u;
    ip->check = 0u;
    ip->check = net_csum_finalize(net_csum_partial(ip, sizeof(*ip), 0u));
    ip->check ^= 0x0100u;
    nb.flags = NETBUF_F_RX_IP_CSUM_OK;
    assert(ipv4_rx(&nb) == -1);

    uint32_t state = 0x010a5eedu;
    for (uint32_t iteration = 0; iteration < 100000u; iteration++) {
        netbuf_init(&nb);
        uint16_t len = (uint16_t)(20u + mutation_next(&state) % 45u);
        uint8_t *bytes = netbuf_put(&nb, len);
        assert(bytes != NULL);
        for (uint16_t i = 0; i < len; i++) {
            bytes[i] = (uint8_t)mutation_next(&state);
        }
        if (len >= sizeof(iphdr_t)) {
            iphdr_t *mutated = (iphdr_t *)bytes;
            mutated->daddr = IPV4_ADDR(192, 0, 2, 1);
        }
        (void)ipv4_rx(&nb);
        assert(netbuf_data(&nb) != NULL);
        assert(netbuf_len(&nb) <= NETBUF_MAX_SIZE - NETBUF_DEFAULT_HEADROOM);
    }
    printf("PASS: test_packet_boundary_and_mutation_regressions (seed=0x010a5eed cases=100000)\n");
}

#if defined(BH_NETSTACK_EXTENDED_CWND_TEST)
static void test_extended_cwnd_with_provisioned_resources(void) {
    assert(TCP_CC_MAX_CWND > 65535u);
    nsim_setup(0xA0100000u, 0x010a5eedu);
    const uint32_t retx_slots = 128u;
    assert(tcp_set_retx_pool_config(retx_slots, retx_slots,
                                    retx_slots * TCP_RETX_MAX_PAYLOAD) == 0);
    ns_conn_t c;
    nsim_open_conn(&c, 41023u, 8123u, 262144u, 262144u, 0xE3u,
                   g_ns_rx_big, sizeof(g_ns_rx_big));
    socket_t *client = socket_get(c.client);
    assert(client != NULL);
    assert(client->tcp_peer_window > 65535u);

    uint64_t start = 0u;
    uint64_t end = 0u;
    const uint32_t total = 200000u;
    nsim_run(&c, 1, total, TCP_RETX_MAX_PAYLOAD, 100000u, &start, &end);
    tcp_cc_diagnostics_t cc;
    assert(tcp_get_cc_diagnostics(c.client, &cc) == 0);
    assert(cc.peak_inflight_bytes > 65535u);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.retx_in_use == 0u);
    cc_print_metric("extended-cwnd", total, start, end, td.retransmissions, &cc);
    printf("PASS: test_extended_cwnd_with_provisioned_resources "
           "(peak_inflight=%u bytes, retx_slots=%u)\n",
           cc.peak_inflight_bytes, retx_slots);
}
#endif

int main(void) {
    test_independent_checksum_reference();
    test_tx_checksum_offload_software_fallback();
    test_rx_checksum_advisory_flags_do_not_bypass_validation();
    test_packet_boundary_and_mutation_regressions();
    test_sack_negotiation_success_and_fallback();
    test_sack_receiver_generation();
    test_sack_sender_scoreboard();
    test_sack_malformed_options();
    test_sack_unnegotiated_ignored();
    test_rtt_estimator_across_latency_changes();
    test_karn_rejects_retransmitted_sample();
    test_backoff_recovery_and_reset();
    test_rto_bounds_and_deadline_overflow();
    test_deterministic_network_simulation();
    test_cc_enforcement_and_negative_signals();
    test_cc_retransmission_pool_exhaustion();
    test_cc_zero_window_persist_and_reopen();
    test_cc_idle_restart();
    test_cc_sim_low_latency_no_loss();
    test_cc_sim_high_latency();
    test_cc_sim_sudden_latency_change();
    test_cc_sim_single_loss_fast_retransmit();
    test_cc_sim_multiple_losses();
    test_cc_sim_duplicate_acks();
    test_cc_sim_reordering();
    test_cc_sim_receiver_window_exhaustion();
    test_cc_sim_multiple_connections();
    test_cc_sim_recovery_then_teardown();
    test_cc_sim_sequence_wraparound();
    test_cc_sim_metrics_and_1mib();
    test_reasm_two_segments_reverse_order();
    test_reasm_multiple_out_of_order_segments();
    test_reasm_missing_segment_then_reassembly();
    test_reasm_duplicate_segment();
    test_reasm_partial_and_complete_overlap();
    test_reasm_conflicting_overlap_first_wins();
    test_reasm_segment_crosses_receive_window();
    test_reasm_invalid_sequence_numbers();
    test_reasm_sequence_wraparound();
    test_reasm_pool_exhaustion();
    test_reasm_recovery_after_pool_exhaustion();
    test_reasm_multiple_independent_sockets();
    test_reasm_receive_window_contraction_reopening();
    test_reasm_slow_application_reader();
    test_reasm_out_of_order_fin();
    test_reasm_reset_and_close_cleanup();
    test_reasm_repeated_socket_lifecycle();
    test_reasm_randomized_impairment();
    test_reasm_metrics_before_after_1mib();
#if defined(BH_NETSTACK_EXTENDED_CWND_TEST)
    test_extended_cwnd_with_provisioned_resources();
#endif
    printf("ALL test_netstack_tcp_reliability tests PASSED\n");
    return 0;
}
