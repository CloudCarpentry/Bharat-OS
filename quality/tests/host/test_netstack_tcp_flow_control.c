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
static const uint32_t PEER_IP = IPV4_ADDR(10, 0, 2, 16);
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

static void setup(void) {
    setup_with_clock(1000ULL);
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
    assert(bnet_ntohs(seg_hdr(&syn)->window) == client_wnd);
    assert(tcp_rx(&syn.nb, syn.src_ip, syn.dst_ip) == 0);

    assert(g_q.count == 1u);
    captured_seg_t synack = cap_pop();
    assert(seg_hdr(&synack)->syn == 1u && seg_hdr(&synack)->ack == 1u);
    assert(bnet_ntohs(seg_hdr(&synack)->window) == server_wnd);
    assert(tcp_rx(&synack.nb, synack.src_ip, synack.dst_ip) == 0);
    assert(tcp_get_state(client) == TCP_STATE_ESTABLISHED);

    assert(g_q.count == 1u);
    captured_seg_t ack = cap_pop();
    assert(seg_hdr(&ack)->ack == 1u);
    assert(tcp_rx(&ack.nb, ack.src_ip, ack.dst_ip) == 0);

    int child = tcp_accept(server);
    assert(child >= 0);
    assert(tcp_get_state(child) == TCP_STATE_ESTABLISHED);
    assert(g_q.count == 0);
    assert(socket_get(client)->tcp_peer_window == server_wnd);
    assert(socket_get(child)->tcp_peer_window == client_wnd);

    p->client = client;
    p->server = child;
}

static void establish_pair(pair_t *p, uint16_t cport, uint16_t sport,
                           uint16_t server_wnd) {
    establish_pair_ex(p, cport, sport, 8192u, server_wnd);
}

/* Inject an ACK from the raw server peer to the client. */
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

static void expect_send_rejected(pair_t *p, const uint8_t *data, uint16_t len,
                                 uint32_t expected_retx) {
    socket_t *cli = socket_get(p->client);
    uint32_t seq_before = cli->tcp_seq;
    uint32_t snd_una_before = cli->tcp_snd_una;
    uint32_t retx_before = tcp_retx_queue_count(p->client);
    assert(retx_before == expected_retx);
    assert(tcp_tx_ex(p->client, LOOP_IP, p->sport, data, len) ==
           TCP_TX_ERR_BACKPRESSURE);
    assert(cli->tcp_seq == seq_before);
    assert(cli->tcp_snd_una == snd_una_before);
    assert(tcp_retx_queue_count(p->client) == retx_before);
    assert(g_q.count == 0);
}

/* 1. Normal transmission fits the peer window and advances on ACK. */
static void test_normal_transmission(void) {
    setup();
    pair_t p;
    establish_pair(&p, 40001u, 8080u, 100u);
    const uint8_t data[5] = {'h', 'e', 'l', 'l', 'o'};
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 5u) == TCP_TX_OK);
    assert(g_q.count == 1u);
    captured_seg_t seg = cap_pop();
    assert(bnet_ntohl(seg_hdr(&seg)->seq) == seq0);
    assert(seg_payload_len(&seg) == 5u);
    assert(memcmp(seg_payload(&seg), data, 5u) == 0);
    assert(tcp_retx_queue_count(p.client) == 1u);
    assert(socket_get(p.client)->tcp_seq == seq0 + 5u);

    peer_ack(&p, seq0 + 5u, 100u);
    assert(socket_get(p.client)->tcp_snd_una == seq0 + 5u);
    assert(tcp_retx_queue_count(p.client) == 0u);
    printf("PASS: test_normal_transmission\n");
}

/* 2. Send exactly within peer window; next byte is rejected. */
static void test_send_exact_window(void) {
    setup();
    pair_t p;
    establish_pair(&p, 40002u, 8081u, 10u);
    uint8_t data[10];
    for (int i = 0; i < 10; i++) data[i] = (uint8_t)('A' + i);
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 10u) == TCP_TX_OK);
    assert(socket_get(p.client)->tcp_seq == seq0 + 10u);
    captured_seg_t seg = cap_pop();
    assert(seg_payload_len(&seg) == 10u);

    expect_send_rejected(&p, (const uint8_t *)"x", 1u, 1u);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.flow_control_backpressure >= 1u);

    peer_ack(&p, seq0 + 10u, 10u);
    assert(tcp_retx_queue_count(p.client) == 0u);
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, (const uint8_t *)"y", 1u) ==
           TCP_TX_OK);
    printf("PASS: test_send_exact_window\n");
}

/* 3. Send exceeding peer window is rejected as a whole. */
static void test_send_exceeds_window(void) {
    setup();
    pair_t p;
    establish_pair(&p, 40003u, 8082u, 8u);
    uint8_t data[9];
    memset(data, 'Q', sizeof(data));
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 9u) ==
           TCP_TX_ERR_BACKPRESSURE);
    assert(socket_get(p.client)->tcp_seq == seq0);
    assert(tcp_retx_queue_count(p.client) == 0u);
    assert(g_q.count == 0);
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 8u) == TCP_TX_OK);
    assert(socket_get(p.client)->tcp_seq == seq0 + 8u);
    assert(tcp_retx_queue_count(p.client) == 1u);
    printf("PASS: test_send_exceeds_window\n");
}

/* 4. Multiple outstanding transmissions share one receive window. */
static void test_multiple_outstanding(void) {
    setup();
    pair_t p;
    establish_pair(&p, 40004u, 8083u, 100u);
    uint8_t a[30], b[40], c[31], d[30];
    memset(a, 1, sizeof(a));
    memset(b, 2, sizeof(b));
    memset(c, 3, sizeof(c));
    memset(d, 4, sizeof(d));
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, a, 30u) == TCP_TX_OK);
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, b, 40u) == TCP_TX_OK);
    assert(g_q.count == 2u);
    cap_reset();
    expect_send_rejected(&p, c, 31u, 2u);
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, d, 30u) == TCP_TX_OK);
    assert(socket_get(p.client)->tcp_seq == seq0 + 100u);
    assert(tcp_retx_queue_count(p.client) == 3u);
    printf("PASS: test_multiple_outstanding\n");
}

/* 5. A partial acknowledgement frees send capacity. */
static void test_partial_ack_frees_capacity(void) {
    setup();
    pair_t p;
    establish_pair(&p, 40005u, 8084u, 50u);
    uint8_t data[50], extra[21];
    memset(data, 'M', sizeof(data));
    memset(extra, 'N', sizeof(extra));
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 50u) == TCP_TX_OK);
    captured_seg_t seg = cap_pop();
    assert(seg_payload_len(&seg) == 50u);

    peer_ack(&p, seq0 + 20u, 50u);
    assert(socket_get(p.client)->tcp_snd_una == seq0 + 20u);
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, extra, 20u) == TCP_TX_OK);
    cap_reset();
    expect_send_rejected(&p, extra, 1u, 2u);
    assert(socket_get(p.client)->tcp_seq == seq0 + 70u);
    printf("PASS: test_partial_ack_frees_capacity\n");
}

/* 6. Window contraction blocks new data but keeps outstanding data. */
static void test_window_contraction(void) {
    setup();
    pair_t p;
    establish_pair(&p, 40006u, 8085u, 100u);
    uint8_t data[30];
    memset(data, 'C', sizeof(data));
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, data, 30u) == TCP_TX_OK);
    cap_pop();

    /* ACK advances 10 bytes and shrinks window to 20: 20 bytes remain
     * outstanding, so capacity is zero but the retx entry is retained. */
    peer_ack(&p, seq0 + 10u, 20u);
    assert(socket_get(p.client)->tcp_peer_window == 20u);
    assert(socket_get(p.client)->tcp_snd_una == seq0 + 10u);
    assert(tcp_retx_queue_count(p.client) == 1u);
    cap_reset();
    expect_send_rejected(&p, (const uint8_t *)"z", 1u, 1u);

    /* ACK the remaining 20 bytes: capacity is now 20. */
    peer_ack(&p, seq0 + 30u, 20u);
    assert(tcp_retx_queue_count(p.client) == 0u);
    uint8_t twenty[20];
    memset(twenty, 'D', sizeof(twenty));
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, twenty, 20u) == TCP_TX_OK);
    printf("PASS: test_window_contraction\n");
}

/* 7. Zero-window advertisement causes explicit backpressure and persist arming. */
static void test_zero_window_backpressure(void) {
    setup();
    pair_t p;
    establish_pair(&p, 40007u, 8086u, 100u);
    assert(tcp_set_persist_config(p.client, 100u, 4u) == 0);
    uint8_t ten[10];
    memset(ten, 'Z', sizeof(ten));
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, ten, 10u) == TCP_TX_OK);
    cap_pop();
    peer_ack(&p, seq0 + 10u, 0u);
    assert(socket_get(p.client)->tcp_peer_window == 0u);
    assert(socket_get(p.client)->tcp_persist_armed == 1u);
    assert(socket_get(p.client)->tcp_persist_deadline_ms == g_now_ms + 100u);

    uint64_t deadline = 0;
    assert(tcp_next_timer_deadline(&deadline) == 1);
    assert(deadline == g_now_ms + 100u);
    assert(tcp_next_wait_ms() == 100u);

    expect_send_rejected(&p, (const uint8_t *)"x", 1u, 0u);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.flow_control_backpressure >= 1u);
    assert(td.zero_window_events >= 1u);
    assert(td.persist_probes == 0u);
    printf("PASS: test_zero_window_backpressure\n");
}

/* 8. Window reopening disarms persist and allows successful transmission. */
static void test_window_reopening(void) {
    setup();
    pair_t p;
    establish_pair(&p, 40008u, 8087u, 100u);
    assert(tcp_set_persist_config(p.client, 100u, 4u) == 0);
    uint8_t ten[10], fifty[50];
    memset(ten, 'R', sizeof(ten));
    memset(fifty, 'S', sizeof(fifty));
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, ten, 10u) == TCP_TX_OK);
    cap_pop();
    peer_ack(&p, seq0 + 10u, 0u);
    assert(socket_get(p.client)->tcp_persist_armed == 1u);

    peer_ack(&p, seq0 + 10u, 50u);
    assert(socket_get(p.client)->tcp_peer_window == 50u);
    assert(socket_get(p.client)->tcp_persist_armed == 0u);
    assert(socket_get(p.client)->tcp_persist_probes == 0u);
    assert(socket_get(p.client)->tcp_tx_recovery_pending == 1u);
    uint64_t deadline = 0;
    assert(tcp_next_timer_deadline(&deadline) == 0);

    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, fifty, 50u) == TCP_TX_OK);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.window_reopenings >= 1u);
    assert(td.tx_after_recovery >= 1u);
    assert(socket_get(p.client)->tcp_tx_recovery_pending == 0u);
    printf("PASS: test_window_reopening\n");
}

/* 9. A lost window-update ACK is recovered by a persist probe. */
static void test_lost_window_update_ack(void) {
    setup();
    pair_t p;
    establish_pair(&p, 40009u, 8088u, 100u);
    assert(tcp_set_persist_config(p.client, 100u, 3u) == 0);
    uint8_t ten[10], sixty[60];
    memset(ten, 'L', sizeof(ten));
    memset(sixty, 'W', sizeof(sixty));
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, ten, 10u) == TCP_TX_OK);
    cap_pop();
    peer_ack(&p, seq0 + 10u, 0u);
    assert(tcp_retx_queue_count(p.client) == 0u);
    assert(socket_get(p.client)->tcp_persist_armed == 1u);

    /* The peer reopens its window but the window-update ACK is lost. */
    g_now_ms += 100u;
    assert(tcp_timer_tick() == 1);
    assert(g_q.count == 1u);
    captured_seg_t probe = cap_pop();
    assert(seg_hdr(&probe)->ack == 1u);
    assert(bnet_ntohl(seg_hdr(&probe)->seq) == socket_get(p.client)->tcp_seq - 1u);
    assert(seg_payload_len(&probe) == 0u); /* no retained data, no fabricated byte */
    assert(tcp_retx_queue_count(p.client) == 0u);
    assert(socket_get(p.client)->tcp_seq == seq0 + 10u);

    /* The probe elicits a fresh ACK carrying the reopened window. */
    peer_ack(&p, seq0 + 10u, 64u);
    assert(socket_get(p.client)->tcp_peer_window == 64u);
    assert(socket_get(p.client)->tcp_persist_armed == 0u);
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, sixty, 60u) == TCP_TX_OK);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.persist_probes >= 1u);
    assert(td.window_reopenings >= 1u);
    assert(td.tx_after_recovery >= 1u);
    printf("PASS: test_lost_window_update_ack\n");
}

/* 10. Persist scheduling is bounded and uses retained data for a legal probe. */
static void test_persist_timer_scheduling(void) {
    setup_with_clock(2000ULL);
    pair_t p;
    establish_pair(&p, 40010u, 8089u, 100u);
    assert(tcp_set_retx_config(p.client, 1000u, 3u) == 0);
    assert(tcp_set_persist_config(p.client, 100u, 2u) == 0);
    uint8_t ten[10];
    for (int i = 0; i < 10; i++) ten[i] = (uint8_t)('a' + i);
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, ten, 10u) == TCP_TX_OK);
    cap_pop();
    peer_ack(&p, seq0 + 5u, 0u);
    assert(tcp_retx_queue_count(p.client) == 1u);
    assert(socket_get(p.client)->tcp_persist_armed == 1u);
    uint64_t deadline = 0;
    assert(tcp_next_timer_deadline(&deadline) == 1);
    assert(deadline == 2100u);

    g_now_ms = 2099u;
    assert(tcp_timer_tick() == 0);
    assert(g_q.count == 0);

    g_now_ms = 2100u;
    assert(tcp_timer_tick() == 1);
    assert(g_q.count == 1u);
    captured_seg_t probe1 = cap_pop();
    assert(bnet_ntohl(seg_hdr(&probe1)->seq) == seq0 + 9u);
    assert(seg_payload_len(&probe1) == 1u);
    assert(seg_payload(&probe1)[0] == ten[9]);
    assert(socket_get(p.client)->tcp_seq == seq0 + 10u);
    assert(tcp_retx_queue_count(p.client) == 1u);
    assert(socket_get(p.client)->tcp_persist_probes == 1u);
    assert(tcp_next_timer_deadline(&deadline) == 1);
    assert(deadline == 2200u);

    g_now_ms = 2200u;
    assert(tcp_timer_tick() == 1);
    assert(g_q.count == 1u);
    cap_pop();
    assert(socket_get(p.client)->tcp_persist_probes == 2u);
    assert(socket_get(p.client)->tcp_persist_armed == 0u);
    /* Only the outstanding retransmission deadline remains. */
    assert(tcp_next_timer_deadline(&deadline) == 1);
    assert(deadline == 3000u);

    g_now_ms = 2300u;
    assert(tcp_timer_tick() == 0);
    assert(g_q.count == 0);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.persist_probes == 2u);
    assert(td.flow_control_backpressure == 0u);
    printf("PASS: test_persist_timer_scheduling\n");
}

/* 11. Stale, duplicate, reordered, and invalid window updates are controlled. */
static void test_stale_and_reordered_updates(void) {
    setup();
    pair_t p;
    establish_pair(&p, 40011u, 8090u, 100u);
    uint8_t ten[10], ten2[10];
    memset(ten, 'u', sizeof(ten));
    memset(ten2, 'v', sizeof(ten2));
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, ten, 10u) == TCP_TX_OK);
    cap_pop();
    peer_ack(&p, seq0 + 10u, 80u);
    assert(socket_get(p.client)->tcp_peer_window == 80u);
    uint32_t snd_nxt = socket_get(p.client)->tcp_seq;

    cap_reset();
    /* Reordered old ACK with a huge window must not expand the window. */
    peer_ack(&p, seq0, 4000u);
    assert(socket_get(p.client)->tcp_peer_window == 80u);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.stale_window_updates >= 1u);

    /* Duplicate ACK with unchanged window is benign and does not count stale. */
    uint32_t stale_before = td.stale_window_updates;
    peer_ack(&p, seq0 + 10u, 80u);
    assert(socket_get(p.client)->tcp_peer_window == 80u);
    tcp_get_diagnostics(&td);
    assert(td.stale_window_updates == stale_before);

    /* Same sequence/ack contraction (new advertisement) is accepted. */
    peer_ack(&p, seq0 + 10u, 60u);
    assert(socket_get(p.client)->tcp_peer_window == 60u);

    /* Future sequence carrying a window update is rejected. */
    inject_seg(LOOP_IP, p.sport, LOOP_IP, p.cport,
               socket_get(p.server)->tcp_seq + 100u, seq0 + 10u,
               TCP_FLAG_ACK, 300u, NULL, 0);
    assert(socket_get(p.client)->tcp_peer_window == 60u);
    tcp_get_diagnostics(&td);
    assert(td.stale_window_updates >= stale_before + 1u);

    /* ACK beyond SND.NXT is invalid and rejected with a dup ACK. */
    cap_reset();
    peer_ack(&p, snd_nxt + 50u, 500u);
    assert(socket_get(p.client)->tcp_peer_window == 60u);
    assert(g_q.count == 1u);
    cap_pop();
    tcp_get_diagnostics(&td);
    assert(td.stale_window_updates >= stale_before + 2u);

    /* Fresh ACK progress with contraction is accepted. */
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, ten2, 10u) == TCP_TX_OK);
    cap_pop();
    peer_ack(&p, snd_nxt + 10u, 30u);
    assert(socket_get(p.client)->tcp_peer_window == 30u);
    assert(socket_get(p.client)->tcp_snd_una == snd_nxt + 10u);
    printf("PASS: test_stale_and_reordered_updates\n");
}

/* 12. Sequence-number wraparound across the send window boundary. */
static void test_sequence_wraparound(void) {
    setup();
    tcp_set_isn_seed(0xFFFFFFFEu);
    pair_t p;
    establish_pair(&p, 40012u, 8091u, 10u);
    assert(socket_get(p.client)->tcp_seq == 0xFFFFFFFFu);
    uint8_t six[6], four[4], eight[8];
    memset(six, 'W', sizeof(six));
    memset(four, 'X', sizeof(four));
    memset(eight, 'Y', sizeof(eight));
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, six, 6u) == TCP_TX_OK);
    assert(socket_get(p.client)->tcp_seq == 5u);
    cap_pop();
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, four, 4u) == TCP_TX_OK);
    assert(socket_get(p.client)->tcp_seq == 9u);
    assert(g_q.count == 1u);
    cap_reset();
    expect_send_rejected(&p, eight, 1u, 2u);

    /* ACK all 10 bytes across the wrap (ACK = 9). */
    peer_ack(&p, 9u, 10u);
    assert(socket_get(p.client)->tcp_snd_una == 9u);
    assert(tcp_retx_queue_count(p.client) == 0u);
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, eight, 8u) == TCP_TX_OK);
    assert(socket_get(p.client)->tcp_seq == 17u);
    printf("PASS: test_sequence_wraparound\n");
}

/* 13. Retransmission pool exhaustion is distinct from window backpressure. */
static void test_retransmission_pool_exhaustion(void) {
    setup();
    pair_t p;
    establish_pair(&p, 40013u, 8092u, 8192u);
    uint8_t one = 'p';
    for (uint32_t i = 0; i < TCP_RETX_POOL_SIZE; i++) {
        assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, &one, 1u) == TCP_TX_OK);
    }
    cap_reset();
    uint32_t seq_before = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, &one, 1u) ==
           TCP_TX_ERR_BACKPRESSURE);
    assert(socket_get(p.client)->tcp_seq == seq_before);
    assert(tcp_retx_queue_count(p.client) == TCP_RETX_POOL_SIZE);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.retx_in_use == TCP_RETX_POOL_SIZE);
    assert(td.flow_control_backpressure == 0u);

    peer_ack(&p, seq_before, 8192u);
    assert(tcp_retx_queue_count(p.client) == 0u);
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, &one, 1u) == TCP_TX_OK);
    printf("PASS: test_retransmission_pool_exhaustion\n");
}

/* 14. Closing while persist is active stops probes and telemetry. */
static void test_close_while_persist_active(void) {
    setup();
    pair_t p;
    establish_pair(&p, 40014u, 8093u, 100u);
    assert(tcp_set_retx_config(p.client, 1000u, 3u) == 0);
    assert(tcp_set_persist_config(p.client, 100u, 4u) == 0);
    uint8_t ten[10];
    memset(ten, 'K', sizeof(ten));
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, ten, 10u) == TCP_TX_OK);
    cap_pop();
    peer_ack(&p, seq0 + 10u, 0u);
    assert(socket_get(p.client)->tcp_persist_armed == 1u);

    assert(tcp_close(p.client) == 0);
    assert(tcp_get_state(p.client) == TCP_STATE_FIN_WAIT_1);
    assert(socket_get(p.client)->tcp_persist_armed == 0u);
    assert(socket_get(p.client)->tcp_persist_probes == 0u);
    assert(socket_get(p.client)->tcp_zero_window_active == 0u);
    assert(g_q.count == 1u);
    captured_seg_t fin = cap_pop();
    assert(seg_hdr(&fin)->fin == 1u);

    g_now_ms += 100u;
    assert(tcp_timer_tick() == 0);
    assert(g_q.count == 0);
    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    assert(td.persist_probes == 0u);
    printf("PASS: test_close_while_persist_active\n");
}

/* 15. Reset and retry timeout clean up persist state and timers. */
static void test_cleanup_after_reset_and_timeout(void) {
    setup();
    pair_t p;
    establish_pair(&p, 40015u, 8094u, 100u);
    assert(tcp_set_persist_config(p.client, 100u, 4u) == 0);
    uint8_t ten[10];
    memset(ten, 'T', sizeof(ten));
    uint32_t seq0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, ten, 10u) == TCP_TX_OK);
    cap_pop();
    peer_ack(&p, seq0 + 10u, 0u);
    assert(socket_get(p.client)->tcp_persist_armed == 1u);

    peer_rst(&p);
    assert(tcp_get_state(p.client) == TCP_STATE_CLOSED);
    assert(socket_get(p.client)->tcp_persist_armed == 0u);
    assert(socket_get(p.client)->tcp_persist_deadline_ms == 0u);
    assert(socket_get(p.client)->tcp_persist_probes == 0u);
    assert(tcp_retx_queue_count(p.client) == 0u);
    uint64_t deadline = 0;
    assert(tcp_next_timer_deadline(&deadline) == 0);

    /* Retry timeout while a zero-window persist timer is active. */
    setup_with_clock(3000ULL);
    establish_pair(&p, 40016u, 8095u, 100u);
    assert(tcp_set_retx_config(p.client, 100u, 1u) == 0);
    assert(tcp_set_persist_config(p.client, 50u, 8u) == 0);
    uint8_t five[5];
    memset(five, 'U', sizeof(five));
    uint32_t s0 = socket_get(p.client)->tcp_seq;
    assert(tcp_tx_ex(p.client, LOOP_IP, p.sport, five, 5u) == TCP_TX_OK);
    cap_pop();
    /* Duplicate ACK advertises zero window without advancing SND.UNA. */
    peer_ack(&p, s0, 0u);
    assert(socket_get(p.client)->tcp_peer_window == 0u);
    assert(socket_get(p.client)->tcp_persist_armed == 1u);

    uint64_t t = 3000ULL;
    int saw_zero_probe = 0;
    for (int step = 0; step < 100 && tcp_get_state(p.client) != TCP_STATE_CLOSED; step++) {
        t += 50u;
        g_now_ms = t;
        cap_reset();
        int ev = tcp_timer_tick();
        if (g_q.count == 1u) {
            captured_seg_t seg = cap_pop();
            if (seg_payload_len(&seg) == 1u && !seg_hdr(&seg)->fin) {
                saw_zero_probe++;
            }
        }
        (void)ev;
    }
    assert(tcp_get_state(p.client) == TCP_STATE_CLOSED);
    assert(socket_get(p.client)->tcp_timed_out == 1u);
    assert(socket_get(p.client)->tcp_persist_armed == 0u);
    assert(socket_get(p.client)->tcp_persist_deadline_ms == 0u);
    assert(socket_get(p.client)->tcp_persist_probes == 0u);
    assert(socket_get(p.client)->tcp_zero_window_active == 0u);
    assert(tcp_retx_queue_count(p.client) == 0u);
    assert(tcp_next_timer_deadline(&deadline) == 0);
    assert(saw_zero_probe >= 1);
    printf("PASS: test_cleanup_after_reset_and_timeout\n");
}

/* 16. Multiple independent connections keep separate windows and timers. */
static void test_multiple_independent_connections(void) {
    setup();
    pair_t a, b;
    establish_pair(&a, 40020u, 8100u, 10u);
    establish_pair(&b, 40021u, 8101u, 100u);
    assert(tcp_set_persist_config(a.client, 100u, 3u) == 0);
    assert(tcp_set_persist_config(b.client, 100u, 3u) == 0);

    uint8_t da[10], db[50], more[50];
    memset(da, 'a', sizeof(da));
    memset(db, 'b', sizeof(db));
    memset(more, 'c', sizeof(more));
    uint32_t aseq = socket_get(a.client)->tcp_seq;
    uint32_t bseq = socket_get(b.client)->tcp_seq;
    assert(tcp_tx_ex(a.client, LOOP_IP, a.sport, da, 10u) == TCP_TX_OK);
    assert(tcp_tx_ex(b.client, LOOP_IP, b.sport, db, 50u) == TCP_TX_OK);
    cap_reset();

    peer_ack(&a, aseq + 10u, 0u);
    peer_ack(&b, bseq + 50u, 100u);
    assert(socket_get(a.client)->tcp_peer_window == 0u);
    assert(socket_get(b.client)->tcp_peer_window == 100u);
    assert(socket_get(a.client)->tcp_persist_armed == 1u);
    assert(socket_get(b.client)->tcp_persist_armed == 0u);

    expect_send_rejected(&a, (const uint8_t *)"x", 1u, 0u);
    assert(tcp_tx_ex(b.client, LOOP_IP, b.sport, more, 50u) == TCP_TX_OK);
    assert(socket_get(b.client)->tcp_seq == bseq + 100u);

    /* A's persist probe does not disturb B. */
    g_now_ms += 100u;
    cap_reset();
    assert(tcp_timer_tick() >= 1);
    int saw_a_probe = 0;
    while (g_q.count > 0) {
        captured_seg_t seg = cap_pop();
        if (bnet_ntohs(seg_hdr(&seg)->source) == a.cport) {
            saw_a_probe++;
        } else {
            assert(bnet_ntohs(seg_hdr(&seg)->source) == b.cport);
        }
    }
    assert(saw_a_probe == 1);
    assert(socket_get(b.client)->tcp_persist_armed == 0u);
    printf("PASS: test_multiple_independent_connections\n");
}

/* IPC status mapping: window backpressure maps to NETSTACK_IPC_ERR_AGAIN. */
static const uint32_t ALL_RIGHTS =
    NETSTACK_RIGHT_CREATE | NETSTACK_RIGHT_BIND | NETSTACK_RIGHT_CONNECT |
    NETSTACK_RIGHT_SEND | NETSTACK_RIGHT_RECV | NETSTACK_RIGHT_CLOSE;

static void test_ipc_flow_control_backpressure(void) {
    setup();
    netstack_ipc_caller_t alice = { .caller_id = 10u, .cap_rights = ALL_RIGHTS };
    netstack_ipc_req_t req;
    netstack_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_CREATE;
    req.proto = NETSTACK_PROTO_TCP;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_OK);
    int32_t sid = resp.sock_id;
    uint32_t gen = resp.cap_generation;
    assert(sid >= 0 && gen > 0u);

    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_BIND;
    req.sock_id = sid;
    req.cap_generation = gen;
    req.addr = LOCAL_IP;
    req.port = 41000u;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_OK);

    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_CONNECT;
    req.sock_id = sid;
    req.cap_generation = gen;
    req.addr = PEER_IP;
    req.port = 1883u;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_AGAIN);
    assert(g_q.count == 1u);
    captured_seg_t syn = cap_pop();
    uint32_t client_iss = bnet_ntohl(seg_hdr(&syn)->seq);
    inject_seg(PEER_IP, 1883u, LOCAL_IP, 41000u,
               0x50000000u, client_iss + 1u,
               TCP_FLAG_SYN | TCP_FLAG_ACK, 4u, NULL, 0);
    assert(tcp_get_state(sid) == TCP_STATE_ESTABLISHED);
    assert(g_q.count == 1u);
    cap_pop();
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_OK);

    uint8_t five[5] = {'1', '2', '3', '4', '5'};
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_SEND;
    req.sock_id = sid;
    req.cap_generation = gen;
    req.addr = PEER_IP;
    req.port = 1883u;
    req.data_len = 5u;
    memcpy(req.data, five, 5u);
    uint32_t seq_before = socket_get(sid)->tcp_seq;
    cap_reset();
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_AGAIN);
    assert(resp.data_len == 0u);
    assert(socket_get(sid)->tcp_seq == seq_before);
    assert(tcp_retx_queue_count(sid) == 0u);
    assert(g_q.count == 0);

    req.data_len = 4u;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 4u);
    assert(socket_get(sid)->tcp_seq == seq_before + 4u);
    assert(tcp_retx_queue_count(sid) == 1u);
    printf("PASS: test_ipc_flow_control_backpressure\n");
}

int main(void) {
    test_normal_transmission();
    test_send_exact_window();
    test_send_exceeds_window();
    test_multiple_outstanding();
    test_partial_ack_frees_capacity();
    test_window_contraction();
    test_zero_window_backpressure();
    test_window_reopening();
    test_lost_window_update_ack();
    test_persist_timer_scheduling();
    test_stale_and_reordered_updates();
    test_sequence_wraparound();
    test_retransmission_pool_exhaustion();
    test_close_while_persist_active();
    test_cleanup_after_reset_and_timeout();
    test_multiple_independent_connections();
    test_ipc_flow_control_backpressure();
    printf("ALL test_netstack_tcp_flow_control tests PASSED\n");
    return 0;
}
