#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "checksum.h"
#include "ethernet.h"
#include "icmp.h"
#include "ipv4.h"
#include "loopback.h"
#include "netbuf.h"
#include "socket_table.h"
#include "tcp.h"

/* Host stubs for non-loopback ethernet/ARP paths (unused in these tests). */
int ethernet_tx(netbuf_t *nb, const uint8_t *dest_mac, uint16_t protocol) {
    (void)nb;
    (void)dest_mac;
    (void)protocol;
    return -1;
}
int arp_resolve(uint32_t ip, uint8_t *mac_out) {
    (void)ip;
    (void)mac_out;
    return -1;
}

typedef struct {
    netbuf_t nb;
    uint32_t src_ip;
    uint32_t dst_ip;
} captured_seg_t;

#define CAP_QUEUE_MAX 32

typedef struct {
    captured_seg_t items[CAP_QUEUE_MAX];
    int head;
    int tail;
    int count;
} cap_queue_t;

static cap_queue_t g_q;

static void cap_reset(void) {
    memset(&g_q, 0, sizeof(g_q));
}

static int cap_hook(netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip, void *ctx) {
    (void)ctx;
    assert(g_q.count < CAP_QUEUE_MAX);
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

static int cap_deliver_one(void) {
    captured_seg_t s = cap_pop();
    return tcp_rx(&s.nb, s.src_ip, s.dst_ip);
}

static void build_tcp_seg(netbuf_t *nb,
                          uint32_t src_ip, uint16_t src_port,
                          uint32_t dst_ip, uint16_t dst_port,
                          uint32_t seq, uint32_t ack,
                          uint8_t flags, uint16_t wnd,
                          const uint8_t *payload, uint16_t payload_len) {
    netbuf_init(nb);
    if (payload_len > 0) {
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

static uint8_t g_rx_buf[512];
static uint16_t g_rx_len;
static int g_rx_calls;

static void rx_record(int id, uint32_t src_ip, uint16_t src_port,
                      const uint8_t *data, uint16_t len) {
    (void)id;
    (void)src_ip;
    (void)src_port;
    g_rx_calls++;
    assert(g_rx_len + len <= sizeof(g_rx_buf));
    memcpy(g_rx_buf + g_rx_len, data, len);
    g_rx_len += len;
}

static void rx_reset(void) {
    memset(g_rx_buf, 0, sizeof(g_rx_buf));
    g_rx_len = 0;
    g_rx_calls = 0;
}

static void test_setup(void) {
    socket_table_init();
    cap_reset();
    rx_reset();
    ipv4_set_local_ip(IPV4_ADDR(10, 0, 0, 1));
    tcp_set_isn_seed(0x20000000u);
    tcp_set_output_hook(cap_hook, NULL);
}

static void establish_pair(int *client_out, int *server_out) {
    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);

    int server = socket_create();
    int client = socket_create();
    assert(server >= 0 && client >= 0);
    assert(socket_bind(server, lo, 8080) == 0);
    assert(socket_bind(client, lo, 40000) == 0);
    socket_set_rx_callback(server, rx_record);
    socket_set_rx_callback(client, rx_record);

    assert(tcp_listen(server) == 0);
    assert(tcp_get_state(server) == TCP_STATE_LISTEN);

    assert(tcp_connect(client, lo, 8080) == 0);
    assert(tcp_get_state(client) == TCP_STATE_SYN_SENT);
    assert(g_q.count == 1);

    /* SYN: client -> listener spawns child in SYN_RECEIVED */
    captured_seg_t syn = cap_pop();
    assert(seg_hdr(&syn)->syn == 1 && seg_hdr(&syn)->ack == 0);
    assert(tcp_rx(&syn.nb, syn.src_ip, syn.dst_ip) == 0);
    assert(tcp_get_state(server) == TCP_STATE_LISTEN);
    assert(tcp_accept_pending(server) == 1);
    int child = socket_get(server)->tcp_accept_queue[0];
    assert(tcp_get_state(child) == TCP_STATE_SYN_RECEIVED);
    assert(g_q.count == 1);

    /* SYN|ACK: child -> client */
    captured_seg_t synack = cap_pop();
    assert(seg_hdr(&synack)->syn == 1 && seg_hdr(&synack)->ack == 1);
    assert(tcp_rx(&synack.nb, synack.src_ip, synack.dst_ip) == 0);
    assert(tcp_get_state(client) == TCP_STATE_ESTABLISHED);
    assert(g_q.count == 1);

    /* ACK: client -> child transitions child to ESTABLISHED */
    captured_seg_t ack = cap_pop();
    assert(seg_hdr(&ack)->syn == 0 && seg_hdr(&ack)->ack == 1);
    assert(tcp_rx(&ack.nb, ack.src_ip, ack.dst_ip) == 0);
    assert(tcp_accept(server) == child);
    assert(tcp_get_state(child) == TCP_STATE_ESTABLISHED);
    assert(tcp_get_state(server) == TCP_STATE_LISTEN);
    assert(g_q.count == 0);

    *client_out = client;
    *server_out = child;
}

static void test_tcp_state_names(void) {
    assert(strcmp(tcp_state_name(TCP_STATE_CLOSED), "CLOSED") == 0);
    assert(strcmp(tcp_state_name(TCP_STATE_LISTEN), "LISTEN") == 0);
    assert(strcmp(tcp_state_name(TCP_STATE_SYN_SENT), "SYN_SENT") == 0);
    assert(strcmp(tcp_state_name(TCP_STATE_SYN_RECEIVED), "SYN_RECEIVED") == 0);
    assert(strcmp(tcp_state_name(TCP_STATE_ESTABLISHED), "ESTABLISHED") == 0);
    assert(strcmp(tcp_state_name(TCP_STATE_FIN_WAIT_1), "FIN_WAIT_1") == 0);
    assert(strcmp(tcp_state_name(TCP_STATE_FIN_WAIT_2), "FIN_WAIT_2") == 0);
    assert(strcmp(tcp_state_name(TCP_STATE_CLOSE_WAIT), "CLOSE_WAIT") == 0);
    assert(strcmp(tcp_state_name(TCP_STATE_CLOSING), "CLOSING") == 0);
    assert(strcmp(tcp_state_name(TCP_STATE_LAST_ACK), "LAST_ACK") == 0);
    assert(strcmp(tcp_state_name(TCP_STATE_TIME_WAIT), "TIME_WAIT") == 0);
    assert(tcp_get_state(-1) == TCP_STATE_CLOSED);
    printf("PASS: test_tcp_state_names\n");
}

static void test_tcp_malformed_packets(void) {
    test_setup();
    uint32_t src = IPV4_ADDR(127, 0, 0, 1);
    uint32_t dst = IPV4_ADDR(127, 0, 0, 1);

    /* NULL netbuf */
    assert(tcp_rx(NULL, src, dst) == -1);

    /* Runt packet */
    netbuf_t nb;
    netbuf_init(&nb);
    netbuf_put(&nb, 19);
    assert(tcp_rx(&nb, src, dst) == -1);

    /* doff < 5 */
    netbuf_init(&nb);
    tcphdr_t *h = (tcphdr_t *)netbuf_put(&nb, sizeof(tcphdr_t));
    h->doff = 4;
    assert(tcp_rx(&nb, src, dst) == -1);

    /* doff exceeds buffer */
    netbuf_init(&nb);
    h = (tcphdr_t *)netbuf_put(&nb, sizeof(tcphdr_t));
    h->doff = 6;
    assert(tcp_rx(&nb, src, dst) == -1);

    /* Bad checksum */
    build_tcp_seg(&nb, src, 1234, dst, 80, 1, 0, TCP_FLAG_SYN, 4096, NULL, 0);
    ((tcphdr_t *)netbuf_data(&nb))->check ^= 0x00FF;
    assert(tcp_rx(&nb, src, dst) == -1);

    /* Hardware bad checksum flag */
    build_tcp_seg(&nb, src, 1234, dst, 80, 1, 0, TCP_FLAG_SYN, 4096, NULL, 0);
    nb.flags |= NETBUF_F_RX_L4_CSUM_BAD;
    assert(tcp_rx(&nb, src, dst) == -1);

    /* Illegal control flag combinations */
    const uint8_t bad_flags[] = {
        TCP_FLAG_SYN | TCP_FLAG_RST,
        TCP_FLAG_SYN | TCP_FLAG_FIN,
        TCP_FLAG_FIN | TCP_FLAG_RST
    };
    for (size_t i = 0; i < sizeof(bad_flags); i++) {
        build_tcp_seg(&nb, src, 1234, dst, 80, 1, 0, bad_flags[i], 4096, NULL, 0);
        assert(tcp_rx(&nb, src, dst) == -1);
    }
    assert(g_q.count == 0);

    /* Valid TCP options header (doff = 6, 24 bytes) accepted by LISTEN socket */
    int srv = socket_create();
    assert(socket_bind(srv, dst, 9090) == 0);
    assert(tcp_listen(srv) == 0);

    netbuf_init(&nb);
    h = (tcphdr_t *)netbuf_put(&nb, 24);
    memset(h, 0, 24);
    h->source = bnet_htons(5000);
    h->dest = bnet_htons(9090);
    h->seq = bnet_htonl(100);
    h->doff = 6;
    h->syn = 1;
    h->window = bnet_htons(4096);
    h->check = net_csum_tcp_ipv4(h, 24, src, dst);
    assert(tcp_rx(&nb, src, dst) == 0);
    assert(tcp_get_state(srv) == TCP_STATE_LISTEN);
    assert(tcp_accept_pending(srv) == 1);
    int child = socket_get(srv)->tcp_accept_queue[0];
    assert(tcp_get_state(child) == TCP_STATE_SYN_RECEIVED);

    printf("PASS: test_tcp_malformed_packets\n");
}

static void test_tcp_closed_and_unbound_rst(void) {
    test_setup();
    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);
    netbuf_t nb;

    /* SYN to unbound port -> RST|ACK with ack = seq + 1 */
    build_tcp_seg(&nb, lo, 5000, lo, 9999, 42, 0, TCP_FLAG_SYN, 4096, NULL, 0);
    assert(tcp_rx(&nb, lo, lo) == -1);
    assert(g_q.count == 1);
    captured_seg_t rst = cap_pop();
    assert(seg_hdr(&rst)->rst == 1 && seg_hdr(&rst)->ack == 1);
    assert(bnet_ntohl(seg_hdr(&rst)->seq) == 0);
    assert(bnet_ntohl(seg_hdr(&rst)->ack_seq) == 43);

    /* ACK to unbound port -> RST (no ACK) with seq = seg_ack */
    build_tcp_seg(&nb, lo, 5000, lo, 9999, 42, 777, TCP_FLAG_ACK, 4096, NULL, 0);
    assert(tcp_rx(&nb, lo, lo) == -1);
    assert(g_q.count == 1);
    rst = cap_pop();
    assert(seg_hdr(&rst)->rst == 1 && seg_hdr(&rst)->ack == 0);
    assert(bnet_ntohl(seg_hdr(&rst)->seq) == 777);

    /* RST to unbound port -> no RST emitted */
    build_tcp_seg(&nb, lo, 5000, lo, 9999, 42, 0, TCP_FLAG_RST, 0, NULL, 0);
    assert(tcp_rx(&nb, lo, lo) == -1);
    assert(g_q.count == 0);

    /* Bound CLOSED socket -> RST for non-RST, silence for RST */
    int s = socket_create();
    assert(socket_bind(s, lo, 9999) == 0);
    build_tcp_seg(&nb, lo, 5000, lo, 9999, 10, 0, TCP_FLAG_SYN, 4096, NULL, 0);
    assert(tcp_rx(&nb, lo, lo) == -1);
    assert(g_q.count == 1);
    cap_pop();

    build_tcp_seg(&nb, lo, 5000, lo, 9999, 10, 0, TCP_FLAG_RST, 0, NULL, 0);
    assert(tcp_rx(&nb, lo, lo) == -1);
    assert(g_q.count == 0);

    printf("PASS: test_tcp_closed_and_unbound_rst\n");
}

static void test_tcp_listen_invalid_segments(void) {
    test_setup();
    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);
    int srv = socket_create();
    assert(socket_bind(srv, lo, 8080) == 0);
    assert(tcp_listen(srv) == 0);

    netbuf_t nb;
    /* RST ignored */
    build_tcp_seg(&nb, lo, 5000, lo, 8080, 1, 0, TCP_FLAG_RST, 0, NULL, 0);
    assert(tcp_rx(&nb, lo, lo) == 0);
    assert(tcp_get_state(srv) == TCP_STATE_LISTEN);
    assert(g_q.count == 0);

    /* ACK triggers RST with seq = seg_ack */
    build_tcp_seg(&nb, lo, 5000, lo, 8080, 1, 555, TCP_FLAG_ACK, 4096, NULL, 0);
    assert(tcp_rx(&nb, lo, lo) == 0);
    assert(tcp_get_state(srv) == TCP_STATE_LISTEN);
    assert(g_q.count == 1);
    captured_seg_t rst = cap_pop();
    assert(seg_hdr(&rst)->rst == 1 && seg_hdr(&rst)->ack == 0);
    assert(bnet_ntohl(seg_hdr(&rst)->seq) == 555);

    /* Bare FIN ignored */
    build_tcp_seg(&nb, lo, 5000, lo, 8080, 1, 0, TCP_FLAG_FIN, 4096, NULL, 0);
    assert(tcp_rx(&nb, lo, lo) == 0);
    assert(tcp_get_state(srv) == TCP_STATE_LISTEN);
    assert(g_q.count == 0);

    printf("PASS: test_tcp_listen_invalid_segments\n");
}

static void test_tcp_handshake_and_data_flow(void) {
    test_setup();
    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);
    int client, server;
    establish_pair(&client, &server);

    const uint8_t msg[] = "ping-bharat";
    assert(tcp_tx(client, lo, 8080, msg, sizeof(msg) - 1) == 0);
    assert(g_q.count == 1);

    /* Capture and deliver in order */
    captured_seg_t data_seg = cap_pop();
    uint32_t data_seq = bnet_ntohl(seg_hdr(&data_seg)->seq);
    assert(tcp_rx(&data_seg.nb, data_seg.src_ip, data_seg.dst_ip) == 0);
    assert(g_rx_calls == 1);
    assert(g_rx_len == sizeof(msg) - 1);
    assert(memcmp(g_rx_buf, msg, sizeof(msg) - 1) == 0);
    assert(g_q.count == 1);

    /* Deliver ACK back to client -> advances SND.UNA */
    assert(cap_deliver_one() == 0);
    assert(socket_get(client)->tcp_snd_una == socket_get(client)->tcp_seq);

    /* Out-of-order future segment must NOT be delivered, emits dup ACK */
    netbuf_t ooo;
    const uint8_t future[] = "OOO";
    build_tcp_seg(&ooo, lo, 40000, lo, 8080,
                  socket_get(server)->tcp_ack + 4,
                  socket_get(server)->tcp_seq,
                  TCP_FLAG_ACK | TCP_FLAG_PSH, 4096, future, 3);
    rx_reset();
    assert(tcp_rx(&ooo, lo, lo) == 0);
    assert(g_rx_calls == 0);
    assert(g_q.count == 1);
    captured_seg_t dup = cap_pop();
    assert(bnet_ntohl(seg_hdr(&dup)->ack_seq) == socket_get(server)->tcp_ack);

    /* Partially overlapping retransmission delivers ONLY new tail bytes */
    netbuf_t overlap;
    const uint8_t mixed[] = "XXXXNEW";
    build_tcp_seg(&overlap, lo, 40000, lo, 8080,
                  socket_get(server)->tcp_ack - 4,
                  socket_get(server)->tcp_seq,
                  TCP_FLAG_ACK | TCP_FLAG_PSH, 4096, mixed, 7);
    assert(tcp_rx(&overlap, lo, lo) == 0);
    assert(g_rx_calls == 1);
    assert(g_rx_len == 3);
    assert(memcmp(g_rx_buf, "NEW", 3) == 0);
    (void)data_seq;

    printf("PASS: test_tcp_handshake_and_data_flow\n");
}

static void test_tcp_simultaneous_open(void) {
    test_setup();
    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);

    int a = socket_create();
    int b = socket_create();
    assert(socket_bind(a, lo, 30001) == 0);
    assert(socket_bind(b, lo, 30002) == 0);

    assert(tcp_connect(a, lo, 30002) == 0);
    assert(tcp_connect(b, lo, 30001) == 0);
    assert(tcp_get_state(a) == TCP_STATE_SYN_SENT);
    assert(tcp_get_state(b) == TCP_STATE_SYN_SENT);

    /* Cross both bare SYNs */
    assert(cap_deliver_one() == 0);
    assert(cap_deliver_one() == 0);
    assert(tcp_get_state(a) == TCP_STATE_SYN_RECEIVED);
    assert(tcp_get_state(b) == TCP_STATE_SYN_RECEIVED);

    /* Cross both SYN|ACKs */
    assert(cap_deliver_one() == 0);
    assert(cap_deliver_one() == 0);
    assert(tcp_get_state(a) == TCP_STATE_ESTABLISHED);
    assert(tcp_get_state(b) == TCP_STATE_ESTABLISHED);

    printf("PASS: test_tcp_simultaneous_open\n");
}

static void test_tcp_active_and_passive_close(void) {
    test_setup();
    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);
    int client, server;
    establish_pair(&client, &server);

    /* Active close on client: ESTABLISHED -> FIN_WAIT_1 */
    assert(tcp_close(client) == 0);
    assert(tcp_get_state(client) == TCP_STATE_FIN_WAIT_1);
    /* TX rejected after local FIN */
    assert(tcp_tx(client, lo, 8080, (const uint8_t *)"no", 2) == -1);
    /* Double close rejected */
    assert(tcp_close(client) == -1);

    /* Server receives FIN: ESTABLISHED -> CLOSE_WAIT, sends ACK */
    assert(cap_deliver_one() == 0);
    assert(tcp_get_state(server) == TCP_STATE_CLOSE_WAIT);

    /* Client receives ACK of FIN: FIN_WAIT_1 -> FIN_WAIT_2 */
    assert(cap_deliver_one() == 0);
    assert(tcp_get_state(client) == TCP_STATE_FIN_WAIT_2);

    /* Half-close: server can still transmit data in CLOSE_WAIT */
    const uint8_t bye[] = "goodbye";
    rx_reset();
    assert(tcp_tx(server, lo, 40000, bye, 7) == 0);
    assert(cap_deliver_one() == 0);
    assert(g_rx_len == 7 && memcmp(g_rx_buf, bye, 7) == 0);
    assert(cap_deliver_one() == 0); /* ACK to server */

    /* Passive close on server: CLOSE_WAIT -> LAST_ACK */
    assert(tcp_close(server) == 0);
    assert(tcp_get_state(server) == TCP_STATE_LAST_ACK);

    /* Client receives FIN: FIN_WAIT_2 -> TIME_WAIT, sends ACK */
    captured_seg_t srv_fin = cap_pop();
    captured_seg_t srv_fin_dup = srv_fin;
    assert(tcp_rx(&srv_fin.nb, srv_fin.src_ip, srv_fin.dst_ip) == 0);
    assert(tcp_get_state(client) == TCP_STATE_TIME_WAIT);

    /* Server receives ACK of FIN: LAST_ACK -> CLOSED */
    assert(cap_deliver_one() == 0);
    assert(tcp_get_state(server) == TCP_STATE_CLOSED);

    /* Retransmitted FIN in TIME_WAIT is re-ACKed and stays in TIME_WAIT */
    assert(g_q.count == 0);
    assert(tcp_rx(&srv_fin_dup.nb, srv_fin_dup.src_ip, srv_fin_dup.dst_ip) == 0);
    assert(tcp_get_state(client) == TCP_STATE_TIME_WAIT);
    assert(g_q.count == 1);
    captured_seg_t reack = cap_pop();
    assert(seg_hdr(&reack)->ack == 1);

    printf("PASS: test_tcp_active_and_passive_close\n");
}

static void test_tcp_simultaneous_close(void) {
    test_setup();
    int client, server;
    establish_pair(&client, &server);

    assert(tcp_close(client) == 0);
    assert(tcp_close(server) == 0);
    assert(tcp_get_state(client) == TCP_STATE_FIN_WAIT_1);
    assert(tcp_get_state(server) == TCP_STATE_FIN_WAIT_1);

    /* Both receive each other's FIN before ACK -> CLOSING */
    assert(cap_deliver_one() == 0);
    assert(cap_deliver_one() == 0);
    assert(tcp_get_state(client) == TCP_STATE_CLOSING);
    assert(tcp_get_state(server) == TCP_STATE_CLOSING);

    /* Both receive ACKs for their FINs -> TIME_WAIT */
    assert(cap_deliver_one() == 0);
    assert(cap_deliver_one() == 0);
    assert(tcp_get_state(client) == TCP_STATE_TIME_WAIT);
    assert(tcp_get_state(server) == TCP_STATE_TIME_WAIT);

    printf("PASS: test_tcp_simultaneous_close\n");
}

static void test_tcp_fin_wait_1_combined_fin_ack(void) {
    test_setup();
    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);
    int client, server;
    establish_pair(&client, &server);

    assert(tcp_close(client) == 0);
    assert(tcp_get_state(client) == TCP_STATE_FIN_WAIT_1);
    cap_pop(); /* drop client FIN */

    netbuf_t finack;
    build_tcp_seg(&finack, lo, 8080, lo, 40000,
                  socket_get(server)->tcp_seq,
                  socket_get(client)->tcp_seq,
                  TCP_FLAG_FIN | TCP_FLAG_ACK, 4096, NULL, 0);
    assert(tcp_rx(&finack, lo, lo) == 0);
    assert(tcp_get_state(client) == TCP_STATE_TIME_WAIT);
    assert(g_q.count == 1);
    assert(seg_hdr(&g_q.items[g_q.head])->ack == 1);

    printf("PASS: test_tcp_fin_wait_1_combined_fin_ack\n");
}

static void test_tcp_rst_and_abort(void) {
    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);
    netbuf_t nb;

    /* SYN_SENT: bare RST ignored, bad ACK+RST rejected, valid ACK+RST closes */
    test_setup();
    int c = socket_create();
    assert(socket_bind(c, lo, 40001) == 0);
    assert(tcp_connect(c, lo, 8080) == 0);
    cap_pop();

    build_tcp_seg(&nb, lo, 8080, lo, 40001, 0, 0, TCP_FLAG_RST, 0, NULL, 0);
    assert(tcp_rx(&nb, lo, lo) == 0);
    assert(tcp_get_state(c) == TCP_STATE_SYN_SENT);

    build_tcp_seg(&nb, lo, 8080, lo, 40001, 0, socket_get(c)->tcp_seq + 99,
                  TCP_FLAG_RST | TCP_FLAG_ACK, 0, NULL, 0);
    assert(tcp_rx(&nb, lo, lo) == 0);
    assert(tcp_get_state(c) == TCP_STATE_SYN_SENT);

    build_tcp_seg(&nb, lo, 8080, lo, 40001, 0, socket_get(c)->tcp_seq,
                  TCP_FLAG_RST | TCP_FLAG_ACK, 0, NULL, 0);
    assert(tcp_rx(&nb, lo, lo) == 0);
    assert(tcp_get_state(c) == TCP_STATE_CLOSED);
    assert(socket_get(c)->tcp_rst_received == 1);

    /* SYN_RECEIVED: bad ACK emits RST and stays SYN_RECEIVED */
    test_setup();
    int srv = socket_create();
    assert(socket_bind(srv, lo, 8080) == 0);
    assert(tcp_listen(srv) == 0);
    build_tcp_seg(&nb, lo, 40002, lo, 8080, 500, 0, TCP_FLAG_SYN, 4096, NULL, 0);
    assert(tcp_rx(&nb, lo, lo) == 0);
    assert(tcp_get_state(srv) == TCP_STATE_LISTEN);
    int child = socket_get(srv)->tcp_accept_queue[0];
    assert(tcp_get_state(child) == TCP_STATE_SYN_RECEIVED);
    cap_pop(); /* SYN|ACK */

    build_tcp_seg(&nb, lo, 40002, lo, 8080, 501, socket_get(child)->tcp_seq + 50,
                  TCP_FLAG_ACK, 4096, NULL, 0);
    assert(tcp_rx(&nb, lo, lo) == 0);
    assert(tcp_get_state(child) == TCP_STATE_SYN_RECEIVED);
    assert(g_q.count == 1);
    assert(seg_hdr(&g_q.items[g_q.head])->rst == 1);
    cap_pop();

    /* Valid RST closes SYN_RECEIVED child and detaches from listener queue */
    build_tcp_seg(&nb, lo, 40002, lo, 8080, 501, 0, TCP_FLAG_RST, 0, NULL, 0);
    assert(tcp_rx(&nb, lo, lo) == 0);
    assert(tcp_get_state(child) == TCP_STATE_CLOSED);
    assert(socket_get(child)->tcp_rst_received == 1);
    assert(tcp_accept_pending(srv) == 0);
    assert(tcp_get_state(srv) == TCP_STATE_LISTEN);

    /* ESTABLISHED: out-of-window RST ignored, in-window RST closes */
    test_setup();
    int client, server;
    establish_pair(&client, &server);
    build_tcp_seg(&nb, lo, 40000, lo, 8080,
                  socket_get(server)->tcp_ack + socket_get(server)->tcp_window + 100,
                  0, TCP_FLAG_RST, 0, NULL, 0);
    assert(tcp_rx(&nb, lo, lo) == 0);
    assert(tcp_get_state(server) == TCP_STATE_ESTABLISHED);

    /* Unexpected SYN in ESTABLISHED emits RST and closes */
    build_tcp_seg(&nb, lo, 40000, lo, 8080,
                  socket_get(server)->tcp_ack, 0, TCP_FLAG_SYN, 4096, NULL, 0);
    assert(tcp_rx(&nb, lo, lo) == 0);
    assert(tcp_get_state(server) == TCP_STATE_CLOSED);
    assert(g_q.count == 1 && seg_hdr(&g_q.items[g_q.head])->rst == 1);
    cap_pop();

    /* tcp_abort on client emits RST and closes */
    assert(tcp_abort(client) == 0);
    assert(tcp_get_state(client) == TCP_STATE_CLOSED);
    assert(g_q.count == 1 && seg_hdr(&g_q.items[g_q.head])->rst == 1);

    /* TX rejected on CLOSED */
    assert(tcp_tx(client, lo, 8080, (const uint8_t *)"x", 1) == -1);

    printf("PASS: test_tcp_rst_and_abort\n");
}

static void test_tcp_seq_wraparound(void) {
    test_setup();
    tcp_set_isn_seed(0xFFFFFFFEu);
    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);

    int client, server;
    establish_pair(&client, &server);

    const uint8_t data[] = "WRAPTEST";
    assert(tcp_tx(client, lo, 8080, data, 8) == 0);
    assert(cap_deliver_one() == 0);
    assert(g_rx_len == 8 && memcmp(g_rx_buf, data, 8) == 0);
    assert(cap_deliver_one() == 0);
    assert(socket_get(client)->tcp_snd_una == socket_get(client)->tcp_seq);
    assert(socket_get(client)->tcp_seq == 7u); /* 0xFFFFFFFE + 1(SYN) + 8 = 7 */

    printf("PASS: test_tcp_seq_wraparound\n");
}

static void test_tcp_loopback_direct_handshake(void) {
    socket_table_init();
    rx_reset();
    ipv4_set_local_ip(IPV4_ADDR(10, 0, 0, 1));
    tcp_set_isn_seed(0x50000000u);
    tcp_set_output_hook(NULL, NULL);

    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);
    int srv = socket_create();
    int cli = socket_create();
    assert(socket_bind(srv, lo, 7070) == 0);
    assert(socket_bind(cli, lo, 50000) == 0);
    socket_set_rx_callback(srv, rx_record);

    assert(tcp_listen(srv) == 0);
    /* Synchronous loopback completes the entire 3-way handshake end-to-end. */
    assert(tcp_connect(cli, lo, 7070) == 0);
    assert(tcp_get_state(cli) == TCP_STATE_ESTABLISHED);
    assert(tcp_get_state(srv) == TCP_STATE_LISTEN);
    int conn = tcp_accept(srv);
    assert(conn >= 0 && conn != srv);
    assert(tcp_get_state(conn) == TCP_STATE_ESTABLISHED);

    const uint8_t msg[] = "loopback-ok";
    assert(tcp_tx(cli, lo, 7070, msg, sizeof(msg) - 1) == 0);
    assert(g_rx_len == sizeof(msg) - 1);
    assert(memcmp(g_rx_buf, msg, sizeof(msg) - 1) == 0);

    assert(tcp_close(cli) == 0);
    assert(tcp_get_state(cli) == TCP_STATE_FIN_WAIT_2);
    assert(tcp_get_state(conn) == TCP_STATE_CLOSE_WAIT);

    assert(tcp_close(conn) == 0);
    assert(tcp_get_state(cli) == TCP_STATE_TIME_WAIT);
    assert(tcp_get_state(conn) == TCP_STATE_CLOSED);
    assert(tcp_get_state(srv) == TCP_STATE_LISTEN);

    printf("PASS: test_tcp_loopback_direct_handshake\n");
}

static uint64_t g_fake_now_ms = 0;

static uint64_t fake_clock_now(void *ctx) {
    return *(const uint64_t *)ctx;
}

static void test_setup_with_clock(uint64_t start_ms) {
    g_fake_now_ms = start_ms;
    tcp_set_clock(fake_clock_now, &g_fake_now_ms);
    test_setup();
}

static void test_tcp_retx_syn_recovery(void) {
    test_setup_with_clock(0);
    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);

    int srv = socket_create();
    int cli = socket_create();
    assert(socket_bind(srv, lo, 8080) == 0);
    assert(socket_bind(cli, lo, 41000) == 0);
    assert(tcp_listen(srv) == 0);

    assert(tcp_connect(cli, lo, 8080) == 0);
    assert(tcp_get_state(cli) == TCP_STATE_SYN_SENT);
    assert(tcp_retx_queue_count(cli) == 1);

    /* Drop initial SYN */
    cap_pop();
    assert(g_q.count == 0);

    /* Before deadline: no retransmission */
    g_fake_now_ms = TCP_INITIAL_RTO_MS - 1u;
    assert(tcp_timer_tick() == 0);
    assert(g_q.count == 0);
    assert(socket_get(cli)->tcp_retx_count == 0);

    /* At deadline: SYN retransmitted once */
    g_fake_now_ms = TCP_INITIAL_RTO_MS;
    assert(tcp_timer_tick() == 1);
    assert(g_q.count == 1);
    assert(socket_get(cli)->tcp_retx_count == 1);

    /* Complete handshake with retransmitted SYN */
    assert(cap_deliver_one() == 0); /* SYN -> listener spawns child */
    assert(tcp_get_state(srv) == TCP_STATE_LISTEN);
    int child = socket_get(srv)->tcp_accept_queue[0];
    assert(tcp_get_state(child) == TCP_STATE_SYN_RECEIVED);
    assert(tcp_retx_queue_count(child) == 1);
    assert(cap_deliver_one() == 0); /* SYN|ACK -> cli */
    assert(tcp_get_state(cli) == TCP_STATE_ESTABLISHED);
    assert(tcp_retx_queue_count(cli) == 0);
    assert(cap_deliver_one() == 0); /* ACK -> child */
    assert(tcp_accept(srv) == child);
    assert(tcp_get_state(child) == TCP_STATE_ESTABLISHED);
    assert(tcp_retx_queue_count(child) == 0);

    printf("PASS: test_tcp_retx_syn_recovery\n");
}

static void test_tcp_retx_backoff_and_retry_limit(void) {
    test_setup_with_clock(1000);
    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);

    int cli = socket_create();
    assert(socket_bind(cli, lo, 41001) == 0);
    assert(tcp_set_retx_config(cli, 200u, 3u) == 0);
    assert(tcp_connect(cli, lo, 8080) == 0);
    cap_pop(); /* drop SYN */

    /* Retry 1 at 1000 + 200 = 1200 (next RTO 400 -> 1600) */
    g_fake_now_ms = 1199;
    assert(tcp_timer_tick() == 0);
    g_fake_now_ms = 1200;
    assert(tcp_timer_tick() == 1);
    assert(socket_get(cli)->tcp_retx_count == 1);
    cap_pop();

    /* Retry 2 at 1200 + 400 = 1600 (next RTO 800 -> 2400) */
    g_fake_now_ms = 1599;
    assert(tcp_timer_tick() == 0);
    g_fake_now_ms = 1600;
    assert(tcp_timer_tick() == 1);
    assert(socket_get(cli)->tcp_retx_count == 2);
    cap_pop();

    /* Retry 3 at 1600 + 800 = 2400 (next RTO 1600 -> 4000) */
    g_fake_now_ms = 2399;
    assert(tcp_timer_tick() == 0);
    g_fake_now_ms = 2400;
    assert(tcp_timer_tick() == 1);
    assert(socket_get(cli)->tcp_retx_count == 3);
    cap_pop();

    /* Still waiting before exhaustion deadline */
    g_fake_now_ms = 3999;
    assert(tcp_timer_tick() == 0);
    assert(tcp_get_state(cli) == TCP_STATE_SYN_SENT);
    assert(socket_get(cli)->tcp_timed_out == 0);

    /* At 4000: retry limit exhausted -> CLOSED with tcp_timed_out set */
    g_fake_now_ms = 4000;
    assert(tcp_timer_tick() == 1);
    assert(tcp_get_state(cli) == TCP_STATE_CLOSED);
    assert(socket_get(cli)->tcp_timed_out == 1);
    assert(tcp_retx_queue_count(cli) == 0);
    assert(g_q.count == 0);

    printf("PASS: test_tcp_retx_backoff_and_retry_limit\n");
}

static void test_tcp_retx_rto_cap(void) {
    test_setup_with_clock(0);
    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);

    int cli = socket_create();
    assert(socket_bind(cli, lo, 41002) == 0);
    assert(tcp_set_retx_config(cli, 2500u, 3u) == 0);
    assert(tcp_connect(cli, lo, 8080) == 0);
    cap_pop();

    /* Retry 1 at 2500 -> RTO doubles to 5000, capped at TCP_MAX_RTO_MS (4000) -> 6500 */
    g_fake_now_ms = 2500;
    assert(tcp_timer_tick() == 1);
    cap_pop();

    g_fake_now_ms = 6499;
    assert(tcp_timer_tick() == 0);
    g_fake_now_ms = 6500;
    assert(tcp_timer_tick() == 1);
    assert(socket_get(cli)->tcp_retx_count == 2);

    printf("PASS: test_tcp_retx_rto_cap\n");
}

static void test_tcp_retx_data_and_cumulative_ack(void) {
    test_setup_with_clock(0);
    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);
    int client, server;
    establish_pair(&client, &server);

    const uint8_t p1[] = "first";
    const uint8_t p2[] = "second";
    assert(tcp_tx(client, lo, 8080, p1, 5) == 0);
    assert(tcp_tx(client, lo, 8080, p2, 6) == 0);
    assert(tcp_retx_queue_count(client) == 2);

    /* Drop p1; deliver p2 (out-of-order -> dup ACK) */
    cap_pop();
    rx_reset();
    assert(cap_deliver_one() == 0);
    assert(g_rx_calls == 0);
    assert(cap_deliver_one() == 0); /* dup ACK does not clear retx queue */
    assert(tcp_retx_queue_count(client) == 2);

    /* Retransmit both unacked segments at RTO; deliver both in order */
    g_fake_now_ms = TCP_INITIAL_RTO_MS;
    assert(tcp_timer_tick() == 2);
    assert(g_q.count == 2);
    assert(cap_deliver_one() == 0); /* p1 -> srv */
    assert(cap_deliver_one() == 0); /* p2 -> srv */
    assert(g_rx_len == 11);
    assert(memcmp(g_rx_buf, "firstsecond", 11) == 0);

    /* Deliver ACKs back to client -> queue drains completely */
    assert(cap_deliver_one() == 0);
    assert(cap_deliver_one() == 0);
    assert(tcp_retx_queue_count(client) == 0);

    printf("PASS: test_tcp_retx_data_and_cumulative_ack\n");
}

static void test_tcp_retx_fin_and_time_wait_expiry(void) {
    test_setup_with_clock(0);
    int client, server;
    establish_pair(&client, &server);

    /* Drop client FIN -> retransmit recovers */
    assert(tcp_close(client) == 0);
    assert(tcp_retx_queue_count(client) == 1);
    cap_pop();

    g_fake_now_ms = TCP_INITIAL_RTO_MS;
    assert(tcp_timer_tick() == 1);
    assert(cap_deliver_one() == 0); /* FIN -> srv (CLOSE_WAIT) */
    assert(tcp_get_state(server) == TCP_STATE_CLOSE_WAIT);
    assert(cap_deliver_one() == 0); /* ACK -> cli (FIN_WAIT_2) */
    assert(tcp_get_state(client) == TCP_STATE_FIN_WAIT_2);
    assert(tcp_retx_queue_count(client) == 0);

    /* Server FIN -> client enters TIME_WAIT at t = 500 */
    g_fake_now_ms = 500;
    assert(tcp_close(server) == 0);
    captured_seg_t srv_fin = cap_pop();
    captured_seg_t srv_fin_dup = srv_fin;
    assert(tcp_rx(&srv_fin.nb, srv_fin.src_ip, srv_fin.dst_ip) == 0);
    assert(tcp_get_state(client) == TCP_STATE_TIME_WAIT);
    assert(cap_deliver_one() == 0); /* ACK -> srv (CLOSED) */
    assert(tcp_get_state(server) == TCP_STATE_CLOSED);

    /* Still TIME_WAIT 1ms before expiry */
    g_fake_now_ms = 500 + TCP_TIME_WAIT_MS - 1u;
    assert(tcp_timer_tick() == 0);
    assert(tcp_get_state(client) == TCP_STATE_TIME_WAIT);

    /* Duplicate FIN refreshes TIME_WAIT deadline to g_fake_now_ms + TCP_TIME_WAIT_MS */
    uint64_t refresh_time = g_fake_now_ms;
    assert(tcp_rx(&srv_fin_dup.nb, srv_fin_dup.src_ip, srv_fin_dup.dst_ip) == 0);
    assert(tcp_get_state(client) == TCP_STATE_TIME_WAIT);
    cap_pop();

    g_fake_now_ms = 500 + TCP_TIME_WAIT_MS;
    assert(tcp_timer_tick() == 0);
    assert(tcp_get_state(client) == TCP_STATE_TIME_WAIT);

    g_fake_now_ms = refresh_time + TCP_TIME_WAIT_MS;
    assert(tcp_timer_tick() == 1);
    assert(tcp_get_state(client) == TCP_STATE_CLOSED);

    printf("PASS: test_tcp_retx_fin_and_time_wait_expiry\n");
}

static void test_tcp_retx_limits_and_no_clock(void) {
    test_setup_with_clock(0);
    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);
    int client, server;
    establish_pair(&client, &server);

    /* Invalid RTO config rejected */
    assert(tcp_set_retx_config(client, 0, 3) == -1);
    assert(tcp_set_retx_config(client, TCP_MAX_RTO_MS + 1u, 3) == -1);

    /* Oversized payload (> TCP_RETX_MAX_PAYLOAD) fails closed */
    uint8_t big[TCP_RETX_MAX_PAYLOAD + 1u];
    memset(big, 0x42, sizeof(big));
    uint32_t seq_before = socket_get(client)->tcp_seq;
    assert(tcp_tx(client, lo, 8080, big, sizeof(big)) == -1);
    assert(socket_get(client)->tcp_seq == seq_before);

    /* Fill entire retx pool, verify next TX fails closed without advancing seq */
    uint8_t one = 'a';
    for (uint32_t i = 0; i < TCP_RETX_POOL_SIZE; i++) {
        assert(tcp_tx(client, lo, 8080, &one, 1) == 0);
        cap_pop();
    }
    assert(tcp_retx_queue_count(client) == TCP_RETX_POOL_SIZE);
    seq_before = socket_get(client)->tcp_seq;
    assert(tcp_tx(client, lo, 8080, &one, 1) == -1);
    assert(socket_get(client)->tcp_seq == seq_before);

    /* Without clock registered, tcp_timer_tick is a safe no-op */
    tcp_set_clock(NULL, NULL);
    assert(tcp_timer_tick() == 0);
    assert(tcp_retx_queue_count(client) == TCP_RETX_POOL_SIZE);

    /* Closing socket clears all queued retx entries */
    assert(socket_close(client) == 0);
    assert(tcp_retx_queue_count(client) == 0);

    printf("PASS: test_tcp_retx_limits_and_no_clock\n");
}

static void test_tcp_multi_connection_backlog(void) {
    test_setup();
    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);

    int listener = socket_create();
    assert(socket_bind(listener, lo, 8080) == 0);
    assert(tcp_listen_backlog(listener, 2) == 0);
    assert(tcp_get_state(listener) == TCP_STATE_LISTEN);

    int c1 = socket_create();
    int c2 = socket_create();
    int c3 = socket_create();
    assert(socket_bind(c1, lo, 42001) == 0);
    assert(socket_bind(c2, lo, 42002) == 0);
    assert(socket_bind(c3, lo, 42003) == 0);
    socket_set_rx_callback(listener, rx_record);

    /* Both c1 and c2 fill backlog = 2 */
    assert(tcp_connect(c1, lo, 8080) == 0);
    assert(cap_deliver_one() == 0); /* c1 SYN -> listener */
    assert(tcp_connect(c2, lo, 8080) == 0);
    /* Queue currently holds: [c1 SYN|ACK, c2 SYN] */
    captured_seg_t c1_synack = cap_pop();
    assert(cap_deliver_one() == 0); /* c2 SYN -> listener */
    captured_seg_t c2_synack = cap_pop();
    assert(tcp_accept_pending(listener) == 2);
    assert(tcp_get_state(listener) == TCP_STATE_LISTEN);

    /* Third SYN while backlog is full must be refused with RST without hurting c1/c2 */
    assert(tcp_connect(c3, lo, 8080) == 0);
    assert(cap_deliver_one() == -1);
    assert(g_q.count == 1);
    captured_seg_t rst = cap_pop();
    assert(seg_hdr(&rst)->rst == 1);
    assert(tcp_accept_pending(listener) == 2);

    /* Finish handshakes for c1 and c2 and accept both */
    assert(tcp_rx(&c1_synack.nb, c1_synack.src_ip, c1_synack.dst_ip) == 0);
    assert(cap_deliver_one() == 0); /* c1 ACK -> child1 */
    assert(tcp_rx(&c2_synack.nb, c2_synack.src_ip, c2_synack.dst_ip) == 0);
    assert(cap_deliver_one() == 0); /* c2 ACK -> child2 */

    int s1 = tcp_accept(listener);
    int s2 = tcp_accept(listener);
    assert(s1 >= 0 && s2 >= 0 && s1 != s2 && s1 != listener && s2 != listener);
    assert(tcp_accept(listener) == -1);
    assert(tcp_get_state(s1) == TCP_STATE_ESTABLISHED);
    assert(tcp_get_state(s2) == TCP_STATE_ESTABLISHED);

    /* Independent payloads routed by 4-tuple */
    rx_reset();
    assert(tcp_tx(c1, lo, 8080, (const uint8_t *)"one", 3) == 0);
    assert(cap_deliver_one() == 0);
    assert(g_rx_len == 3 && memcmp(g_rx_buf, "one", 3) == 0);
    cap_pop();

    rx_reset();
    assert(tcp_tx(c2, lo, 8080, (const uint8_t *)"two", 3) == 0);
    assert(cap_deliver_one() == 0);
    assert(g_rx_len == 3 && memcmp(g_rx_buf, "two", 3) == 0);
    cap_pop();

    /* Closing listener cleans up any remaining unaccepted child */
    assert(socket_bind(c3, lo, 42004) == 0);
    assert(tcp_close(c3) == 0);
    assert(socket_close(listener) == 0);
    assert(tcp_get_state(s1) == TCP_STATE_ESTABLISHED);
    assert(tcp_get_state(s2) == TCP_STATE_ESTABLISHED);

    printf("PASS: test_tcp_multi_connection_backlog\n");
}

static void test_tcp_isn_rfc6528(void) {
    test_setup_with_clock(1000);
    tcp_clear_isn_seed();

    const uint8_t key1[16] = {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f
    };
    const uint8_t key2[16] = {
        0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10,
        0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef
    };
    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);

    tcp_set_isn_secret(key1);
    int c1 = socket_create();
    int c2 = socket_create();
    assert(socket_bind(c1, lo, 43001) == 0);
    assert(socket_bind(c2, lo, 43002) == 0);

    assert(tcp_connect(c1, lo, 8080) == 0);
    uint32_t isn1 = socket_get(c1)->tcp_iss;
    cap_pop();
    assert(tcp_connect(c2, lo, 8080) == 0);
    uint32_t isn2 = socket_get(c2)->tcp_iss;
    cap_pop();

    /* Distinct 4-tuples must not follow the old fixed +64000 stride */
    assert(isn1 != isn2);
    assert((uint32_t)(isn2 - isn1) != 64000u);

    /* Changing the secret key changes the ISN for the same 4-tuple and timestamp */
    assert(socket_close(c1) == 0);
    c1 = socket_create();
    assert(socket_bind(c1, lo, 43001) == 0);
    tcp_set_isn_secret(key2);
    assert(tcp_connect(c1, lo, 8080) == 0);
    uint32_t isn1_key2 = socket_get(c1)->tcp_iss;
    cap_pop();
    assert(isn1_key2 != isn1);

    /* Advancing monotonic clock shifts ISN forward */
    assert(socket_close(c1) == 0);
    c1 = socket_create();
    assert(socket_bind(c1, lo, 43001) == 0);
    g_fake_now_ms += 1000u;
    assert(tcp_connect(c1, lo, 8080) == 0);
    uint32_t isn1_later = socket_get(c1)->tcp_iss;
    cap_pop();
    assert(isn1_later != isn1_key2);
    assert((uint32_t)(isn1_later - isn1_key2) >= 250000u);

    printf("PASS: test_tcp_isn_rfc6528\n");
}

static void test_tcp_isn_fail_closed(void) {
    test_setup_with_clock(2000);
    tcp_clear_isn_seed();
    tcp_clear_isn_secret();

    uint32_t lo = IPV4_ADDR(127, 0, 0, 1);
    int srv = socket_create();
    int cli = socket_create();
    assert(socket_bind(srv, lo, 8080) == 0);
    assert(socket_bind(cli, lo, 44001) == 0);
    assert(tcp_listen(srv) == 0);

    /* Without a secret, active open must fail closed with no segment or state change */
    assert(tcp_connect(cli, lo, 8080) == -1);
    assert(tcp_get_state(cli) == TCP_STATE_CLOSED);
    assert(tcp_retx_queue_count(cli) == 0);
    assert(g_q.count == 0);

    /* NULL and all-zero keys must be rejected */
    tcp_set_isn_secret(NULL);
    assert(tcp_connect(cli, lo, 8080) == -1);
    const uint8_t zero_key[16] = {0};
    tcp_set_isn_secret(zero_key);
    assert(tcp_connect(cli, lo, 8080) == -1);

    /* Without a secret, passive open must refuse SYN with RST and allocate no child */
    netbuf_t syn;
    build_tcp_seg(&syn, lo, 44002, lo, 8080, 1000u, 0u, TCP_FLAG_SYN, 4096, NULL, 0);
    assert(tcp_rx(&syn, lo, lo) == -1);
    assert(tcp_accept_pending(srv) == 0);
    assert(g_q.count == 1);
    captured_seg_t rst = cap_pop();
    assert(seg_hdr(&rst)->rst == 1u);
    assert(seg_hdr(&rst)->ack == 1u);
    assert(bnet_ntohl(seg_hdr(&rst)->seq) == 0u);
    assert(bnet_ntohl(seg_hdr(&rst)->ack_seq) == 1001u);

    /* Once a non-zero secret is set, both active and passive open succeed */
    const uint8_t key[16] = {
        0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
        0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x01
    };
    tcp_set_isn_secret(key);
    assert(tcp_connect(cli, lo, 8080) == 0);
    assert(tcp_get_state(cli) == TCP_STATE_SYN_SENT);
    assert(g_q.count == 1);
    cap_pop();

    build_tcp_seg(&syn, lo, 44002, lo, 8080, 1000u, 0u, TCP_FLAG_SYN, 4096, NULL, 0);
    assert(tcp_rx(&syn, lo, lo) == 0);
    assert(tcp_accept_pending(srv) == 1);
    assert(g_q.count == 1);
    captured_seg_t synack = cap_pop();
    assert(seg_hdr(&synack)->syn == 1u && seg_hdr(&synack)->ack == 1u);

    tcp_clear_isn_secret();
    printf("PASS: test_tcp_isn_fail_closed\n");
}

int main(void) {
    test_tcp_state_names();
    test_tcp_malformed_packets();
    test_tcp_closed_and_unbound_rst();
    test_tcp_listen_invalid_segments();
    test_tcp_handshake_and_data_flow();
    test_tcp_simultaneous_open();
    test_tcp_active_and_passive_close();
    test_tcp_simultaneous_close();
    test_tcp_fin_wait_1_combined_fin_ack();
    test_tcp_rst_and_abort();
    test_tcp_seq_wraparound();
    test_tcp_loopback_direct_handshake();
    test_tcp_retx_syn_recovery();
    test_tcp_retx_backoff_and_retry_limit();
    test_tcp_retx_rto_cap();
    test_tcp_retx_data_and_cumulative_ack();
    test_tcp_retx_fin_and_time_wait_expiry();
    test_tcp_retx_limits_and_no_clock();
    test_tcp_multi_connection_backlog();
    test_tcp_isn_rfc6528();
    test_tcp_isn_fail_closed();

    printf("All TCP state machine and retransmission tests passed!\n");
    return 0;
}
