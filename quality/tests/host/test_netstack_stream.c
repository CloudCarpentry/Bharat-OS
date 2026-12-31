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

/* Host stubs for non-injected network paths. */
int arp_resolve(uint32_t ip, uint8_t *mac) { (void)ip; (void)mac; return -1; }
int ethernet_tx(netbuf_t *nb, const uint8_t *dst_mac, uint16_t proto) {
    (void)nb; (void)dst_mac; (void)proto; return -1;
}

static const uint32_t LOCAL_IP = IPV4_ADDR(10, 0, 2, 15);
static const uint32_t PEER_IP  = IPV4_ADDR(10, 0, 2, 16);
static const uint8_t TEST_SECRET[16] = {
    0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0xF6, 0x07, 0x18,
    0x29, 0x3A, 0x4B, 0x5C, 0x6D, 0x7E, 0x8F, 0x90
};

static uint64_t g_now_ms = 1000ULL;
static int g_fail_next_output = 0;

static uint64_t test_clock_ms(void *ctx) { (void)ctx; return g_now_ms; }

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

static void cap_reset(void) {
    memset(&g_q, 0, sizeof(g_q));
}

static int cap_hook(netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip, void *ctx) {
    (void)ctx;
    if (g_fail_next_output) {
        g_fail_next_output = 0;
        return -1;
    }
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

static void inject_tcp(uint32_t src_ip, uint16_t src_port,
                       uint32_t dst_ip, uint16_t dst_port,
                       uint32_t seq, uint32_t ack,
                       uint8_t flags, uint16_t wnd,
                       const uint8_t *payload, uint16_t payload_len) {
    netbuf_t nb;
    build_tcp_seg(&nb, src_ip, src_port, dst_ip, dst_port,
                  seq, ack, flags, wnd, payload, payload_len);
    assert(tcp_rx(&nb, src_ip, dst_ip) == 0);
}

static void setup(void) {
    socket_table_init();
    tcp_retx_reset_all();
    g_now_ms = 1000ULL;
    g_fail_next_output = 0;
    tcp_set_clock(test_clock_ms, NULL);
    tcp_set_isn_secret(TEST_SECRET);
    tcp_set_output_hook(cap_hook, NULL);
    netstack_ipc_init();
    ipv4_set_local_ip(LOCAL_IP);
    cap_reset();
}

static const uint32_t ALL_RIGHTS =
    NETSTACK_RIGHT_CREATE | NETSTACK_RIGHT_BIND | NETSTACK_RIGHT_CONNECT |
    NETSTACK_RIGHT_SEND | NETSTACK_RIGHT_RECV | NETSTACK_RIGHT_CLOSE;

static netstack_ipc_caller_t alice = { .caller_id = 10u, .cap_rights = ALL_RIGHTS };
static netstack_ipc_caller_t bob   = { .caller_id = 20u, .cap_rights = ALL_RIGHTS };

static void ipc_create_tcp(const netstack_ipc_caller_t *caller,
                           int32_t *sid, uint32_t *gen) {
    netstack_ipc_req_t req;
    netstack_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_CREATE;
    req.proto = NETSTACK_PROTO_TCP;
    assert(netstack_ipc_handle(caller, &req, &resp) == NETSTACK_IPC_OK);
    assert(resp.sock_id >= 0 && resp.cap_generation > 0);
    *sid = resp.sock_id;
    *gen = resp.cap_generation;
}

static void ipc_bind(const netstack_ipc_caller_t *caller, int32_t sid, uint32_t gen,
                     uint32_t addr, uint16_t port) {
    netstack_ipc_req_t req;
    netstack_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_BIND;
    req.sock_id = sid;
    req.cap_generation = gen;
    req.addr = addr;
    req.port = port;
    assert(netstack_ipc_handle(caller, &req, &resp) == NETSTACK_IPC_OK);
}

typedef struct {
    int32_t sid;
    uint32_t gen;
    uint32_t local_ip;
    uint16_t local_port;
    uint32_t peer_ip;
    uint16_t peer_port;
    uint32_t peer_seq;
} ipc_conn_t;

static ipc_conn_t establish_conn(uint16_t local_port, uint16_t peer_port,
                                 uint32_t peer_iss,
                                 const netstack_ipc_caller_t *caller) {
    ipc_conn_t c;
    memset(&c, 0, sizeof(c));
    c.local_ip = LOCAL_IP;
    c.local_port = local_port;
    c.peer_ip = PEER_IP;
    c.peer_port = peer_port;
    c.peer_seq = peer_iss + 1u;

    ipc_create_tcp(caller, &c.sid, &c.gen);
    ipc_bind(caller, c.sid, c.gen, LOCAL_IP, local_port);

    netstack_ipc_req_t req;
    netstack_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_CONNECT;
    req.sock_id = c.sid;
    req.cap_generation = c.gen;
    req.addr = PEER_IP;
    req.port = peer_port;
    assert(netstack_ipc_handle(caller, &req, &resp) == NETSTACK_IPC_ERR_AGAIN);
    assert(tcp_get_state(c.sid) == TCP_STATE_SYN_SENT);

    assert(g_q.count == 1);
    captured_seg_t syn = cap_pop();
    assert(seg_hdr(&syn)->syn == 1 && seg_hdr(&syn)->ack == 0);
    uint32_t client_iss = bnet_ntohl(seg_hdr(&syn)->seq);

    inject_tcp(PEER_IP, peer_port, LOCAL_IP, local_port,
               peer_iss, client_iss + 1u, TCP_FLAG_SYN | TCP_FLAG_ACK, 4096u,
               NULL, 0);
    assert(tcp_get_state(c.sid) == TCP_STATE_ESTABLISHED);

    assert(g_q.count == 1);
    captured_seg_t ack = cap_pop();
    assert(seg_hdr(&ack)->ack == 1 && seg_hdr(&ack)->syn == 0);

    assert(netstack_ipc_handle(caller, &req, &resp) == NETSTACK_IPC_OK);
    assert(resp.peer_addr == PEER_IP && resp.peer_port == peer_port);
    return c;
}

static void inject_peer_payload(const ipc_conn_t *c, uint32_t seq,
                                const uint8_t *data, uint16_t len,
                                uint8_t extra_flags) {
    socket_t *s = socket_get(c->sid);
    assert(s != NULL);
    inject_tcp(c->peer_ip, c->peer_port, c->local_ip, c->local_port,
               seq, s->tcp_seq, TCP_FLAG_ACK | extra_flags, 4096u, data, len);
}

static int32_t ipc_send(const netstack_ipc_caller_t *caller,
                        int32_t sid, uint32_t gen,
                        uint32_t addr, uint16_t port,
                        const uint8_t *data, uint16_t len,
                        netstack_ipc_resp_t *resp) {
    netstack_ipc_req_t req;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_SEND;
    req.sock_id = sid;
    req.cap_generation = gen;
    req.addr = addr;
    req.port = port;
    req.data_len = len;
    if (len > 0) {
        memcpy(req.data, data, len);
    }
    return netstack_ipc_handle(caller, &req, resp);
}

static int32_t ipc_recv(const netstack_ipc_caller_t *caller,
                        int32_t sid, uint32_t gen,
                        uint16_t max_len,
                        netstack_ipc_resp_t *resp) {
    netstack_ipc_req_t req;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_RECV;
    req.sock_id = sid;
    req.cap_generation = gen;
    req.data_len = max_len;
    return netstack_ipc_handle(caller, &req, resp);
}

static int32_t ipc_close(const netstack_ipc_caller_t *caller,
                         int32_t sid, uint32_t gen) {
    netstack_ipc_req_t req;
    netstack_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_CLOSE;
    req.sock_id = sid;
    req.cap_generation = gen;
    return netstack_ipc_handle(caller, &req, &resp);
}

static void fill_pattern(uint8_t *buf, uint16_t len, uint8_t tag) {
    for (uint16_t i = 0; i < len; i++) {
        buf[i] = (uint8_t)((tag * 31u) + (i * 7u) + (i >> 3));
    }
}

static void test_connect_progress(void) {
    setup();
    int32_t sid;
    uint32_t gen;
    ipc_create_tcp(&alice, &sid, &gen);
    ipc_bind(&alice, sid, gen, LOCAL_IP, 41000u);
    assert(tcp_set_retx_config(sid, 200u, 2u) == 0);

    netstack_ipc_req_t req;
    netstack_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_CONNECT;
    req.sock_id = sid;
    req.cap_generation = gen;
    req.addr = PEER_IP;
    req.port = 1883u;

    /* Initiation must report connecting, not connected. */
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_AGAIN);
    assert(tcp_get_state(sid) == TCP_STATE_SYN_SENT);
    assert(g_q.count == 1);
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_AGAIN);
    assert(g_q.count == 1); /* Poll must not start a second handshake. */

    /* A different destination on an already-initiating socket is invalid. */
    req.port = 1884u;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_INVALID);
    req.port = 1883u;

    captured_seg_t syn = cap_pop();
    uint32_t client_iss = bnet_ntohl(seg_hdr(&syn)->seq);
    inject_tcp(PEER_IP, 1883u, LOCAL_IP, 41000u,
               0x50000000u, client_iss + 1u,
               TCP_FLAG_SYN | TCP_FLAG_ACK, 4096u, NULL, 0);
    assert(tcp_get_state(sid) == TCP_STATE_ESTABLISHED);
    assert(g_q.count == 1);
    captured_seg_t ack = cap_pop();
    assert(seg_hdr(&ack)->ack == 1);

    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_OK);
    assert(resp.peer_addr == PEER_IP && resp.peer_port == 1883u);
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_OK);

    assert(ipc_close(&alice, sid, gen) == NETSTACK_IPC_OK);
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_STATE);
}

static void test_connect_refused_timeout_reset(void) {
    /* Refused before establishment (RST in SYN_SENT). */
    setup();
    int32_t sid;
    uint32_t gen;
    ipc_create_tcp(&alice, &sid, &gen);
    ipc_bind(&alice, sid, gen, LOCAL_IP, 41001u);
    assert(tcp_set_retx_config(sid, 200u, 1u) == 0);
    netstack_ipc_req_t req;
    netstack_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_CONNECT;
    req.sock_id = sid;
    req.cap_generation = gen;
    req.addr = PEER_IP;
    req.port = 9999u;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_AGAIN);
    captured_seg_t syn = cap_pop();
    uint32_t client_iss = bnet_ntohl(seg_hdr(&syn)->seq);
    inject_tcp(PEER_IP, 9999u, LOCAL_IP, 41001u,
               0u, client_iss + 1u, TCP_FLAG_RST | TCP_FLAG_ACK, 0u, NULL, 0);
    assert(tcp_get_state(sid) == TCP_STATE_CLOSED);
    assert(socket_get(sid)->tcp_rst_received == 1);
    assert(socket_get(sid)->tcp_was_established == 0);
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_REFUSED);
    uint8_t b = 'x';
    assert(ipc_send(&alice, sid, gen, PEER_IP, 9999u, &b, 1u, &resp) == NETSTACK_IPC_ERR_REFUSED);
    assert(ipc_recv(&alice, sid, gen, 8u, &resp) == NETSTACK_IPC_ERR_REFUSED);

    /* Connection timeout after bounded retransmissions. */
    setup();
    ipc_create_tcp(&alice, &sid, &gen);
    ipc_bind(&alice, sid, gen, LOCAL_IP, 41002u);
    assert(tcp_set_retx_config(sid, 200u, 1u) == 0);
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_CONNECT;
    req.sock_id = sid;
    req.cap_generation = gen;
    req.addr = PEER_IP;
    req.port = 1883u;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_AGAIN);
    assert(g_q.count == 1);
    cap_pop();
    g_now_ms += 200u;
    assert(tcp_timer_tick() >= 1);
    assert(tcp_get_state(sid) == TCP_STATE_SYN_SENT);
    g_now_ms += 400u;
    assert(tcp_timer_tick() >= 1);
    assert(tcp_get_state(sid) == TCP_STATE_CLOSED);
    assert(socket_get(sid)->tcp_timed_out == 1);
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_TIMEOUT);
    assert(ipc_send(&alice, sid, gen, PEER_IP, 1883u, &b, 1u, &resp) == NETSTACK_IPC_ERR_TIMEOUT);
    assert(ipc_recv(&alice, sid, gen, 8u, &resp) == NETSTACK_IPC_ERR_TIMEOUT);

    /* Peer reset after establishment. */
    setup();
    ipc_conn_t c = establish_conn(41003u, 1883u, 0x60000000u, &alice);
    socket_t *s = socket_get(c.sid);
    inject_tcp(c.peer_ip, c.peer_port, c.local_ip, c.local_port,
               s->tcp_ack, s->tcp_seq, TCP_FLAG_RST | TCP_FLAG_ACK, 4096u, NULL, 0);
    assert(tcp_get_state(c.sid) == TCP_STATE_CLOSED);
    assert(socket_get(c.sid)->tcp_rst_received == 1);
    assert(socket_get(c.sid)->tcp_was_established == 1);
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_CONNECT;
    req.sock_id = c.sid;
    req.cap_generation = c.gen;
    req.addr = PEER_IP;
    req.port = 1883u;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_RESET);
    assert(ipc_send(&alice, c.sid, c.gen, PEER_IP, 1883u, &b, 1u, &resp) == NETSTACK_IPC_ERR_RESET);
    assert(ipc_recv(&alice, c.sid, c.gen, 8u, &resp) == NETSTACK_IPC_ERR_RESET);
}

static void test_send_semantics(void) {
    setup();
    int32_t sid;
    uint32_t gen;
    ipc_create_tcp(&alice, &sid, &gen);
    ipc_bind(&alice, sid, gen, LOCAL_IP, 41010u);
    netstack_ipc_resp_t resp;
    uint8_t byte = 'q';

    /* Not established. */
    assert(ipc_send(&alice, sid, gen, PEER_IP, 1883u, &byte, 1u, &resp) == NETSTACK_IPC_ERR_STATE);
    assert(resp.data_len == 0u);
    assert(ipc_close(&alice, sid, gen) == NETSTACK_IPC_OK);

    /* Invalid destination and wrong peer. */
    setup();
    ipc_conn_t c = establish_conn(41011u, 1883u, 0x70000000u, &alice);
    assert(g_q.count == 0);
    assert(ipc_send(&alice, c.sid, c.gen, PEER_IP, 1884u, &byte, 1u, &resp) == NETSTACK_IPC_ERR_INVALID);
    assert(ipc_send(&alice, c.sid, c.gen, 0u, 1883u, &byte, 1u, &resp) == NETSTACK_IPC_ERR_INVALID);
    assert(g_q.count == 0);

    const uint8_t hello[5] = {'H', 'E', 'L', 'L', 'O'};
    assert(ipc_send(&alice, c.sid, c.gen, PEER_IP, 1883u, hello, 5u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 5u);
    assert(g_q.count == 1);
    captured_seg_t seg = cap_pop();
    assert(bnet_ntohs(seg_hdr(&seg)->dest) == 1883u);
    assert(netbuf_len(&seg.nb) == sizeof(tcphdr_t) + 5u);
    uint8_t *payload = (uint8_t *)netbuf_data(&seg.nb) + sizeof(tcphdr_t);
    assert(memcmp(payload, hello, 5u) == 0);

    /* Fill the bounded retransmission pool; next send must report backpressure. */
    for (int i = 0; i < 31; i++) {
        assert(ipc_send(&alice, c.sid, c.gen, PEER_IP, 1883u, &byte, 1u, &resp) == NETSTACK_IPC_OK);
    }
    uint32_t seq_before = socket_get(c.sid)->tcp_seq;
    assert(ipc_send(&alice, c.sid, c.gen, PEER_IP, 1883u, &byte, 1u, &resp) == NETSTACK_IPC_ERR_AGAIN);
    assert(resp.data_len == 0u);
    assert(socket_get(c.sid)->tcp_seq == seq_before);
    /* Graceful close cannot be initiated while the retransmission pool is full. */
    assert(ipc_close(&alice, c.sid, c.gen) == NETSTACK_IPC_ERR_AGAIN);
    /* Recovery: drain the pool, then close succeeds. */
    tcp_retx_reset_all();
    assert(ipc_close(&alice, c.sid, c.gen) == NETSTACK_IPC_OK);

    /* Local transmit failure must not report success. */
    setup();
    c = establish_conn(41012u, 1883u, 0x71000000u, &alice);
    uint32_t seq0 = socket_get(c.sid)->tcp_seq;
    g_fail_next_output = 1;
    assert(ipc_send(&alice, c.sid, c.gen, PEER_IP, 1883u, hello, 5u, &resp) == NETSTACK_IPC_ERR_TRANSPORT);
    assert(resp.data_len == 0u);
    assert(socket_get(c.sid)->tcp_seq == seq0);
    assert(ipc_send(&alice, c.sid, c.gen, PEER_IP, 1883u, hello, 5u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 5u);
}

static void test_partial_wrap_fragmentation(void) {
    /* Partial reads and ring wraparound. */
    setup();
    ipc_conn_t c = establish_conn(41020u, 1883u, 0x80000000u, &alice);
    uint8_t small[10];
    fill_pattern(small, sizeof(small), 1u);
    cap_reset();
    inject_peer_payload(&c, c.peer_seq, small, sizeof(small), 0u);
    c.peer_seq += sizeof(small);
    assert(g_q.count == 1);
    captured_seg_t a = cap_pop();
    assert(bnet_ntohl(seg_hdr(&a)->ack_seq) == c.peer_seq);
    assert(bnet_ntohs(seg_hdr(&a)->window) == NETSTACK_IPC_RX_CAP - sizeof(small));

    netstack_ipc_resp_t resp;
    assert(ipc_recv(&alice, c.sid, c.gen, 4u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 4u && memcmp(resp.data, small, 4u) == 0);
    assert(ipc_recv(&alice, c.sid, c.gen, 6u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 6u && memcmp(resp.data, small + 4u, 6u) == 0);
    assert(ipc_recv(&alice, c.sid, c.gen, 6u, &resp) == NETSTACK_IPC_ERR_AGAIN);

    uint8_t part1[300];
    uint8_t part2[350];
    uint8_t expected[450];
    uint8_t got[450];
    fill_pattern(part1, sizeof(part1), 2u);
    fill_pattern(part2, sizeof(part2), 3u);
    memcpy(expected, part1 + 200u, 100u);
    memcpy(expected + 100u, part2, 350u);

    inject_peer_payload(&c, c.peer_seq, part1, sizeof(part1), 0u);
    c.peer_seq += sizeof(part1);
    assert(ipc_recv(&alice, c.sid, c.gen, 200u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 200u && memcmp(resp.data, part1, 200u) == 0);
    inject_peer_payload(&c, c.peer_seq, part2, sizeof(part2), 0u);
    c.peer_seq += sizeof(part2);

    assert(ipc_recv(&alice, c.sid, c.gen, 256u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 256u);
    memcpy(got, resp.data, 256u);
    assert(ipc_recv(&alice, c.sid, c.gen, 256u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 194u);
    memcpy(got + 256u, resp.data, 194u);
    assert(memcmp(got, expected, sizeof(expected)) == 0);
    assert(ipc_recv(&alice, c.sid, c.gen, 16u, &resp) == NETSTACK_IPC_ERR_AGAIN);

    /* MQTT-sized fragmentation across multiple incoming segments and reads. */
    setup();
    c = establish_conn(41021u, 1883u, 0x81000000u, &alice);
    uint8_t mqtt[300];
    fill_pattern(mqtt, sizeof(mqtt), 4u);
    const uint16_t frags[] = {2u, 1u, 5u, 13u, 64u, 17u, 198u};
    uint16_t offset = 0;
    for (size_t i = 0; i < sizeof(frags) / sizeof(frags[0]); i++) {
        inject_peer_payload(&c, c.peer_seq, mqtt + offset, frags[i], 0u);
        c.peer_seq += frags[i];
        offset += frags[i];
    }
    assert(offset == sizeof(mqtt));
    const uint16_t reads[] = {7u, 13u, 64u, 216u};
    uint8_t assembled[300];
    uint16_t out_offset = 0;
    for (size_t i = 0; i < sizeof(reads) / sizeof(reads[0]); i++) {
        assert(ipc_recv(&alice, c.sid, c.gen, reads[i], &resp) == NETSTACK_IPC_OK);
        assert(resp.data_len == reads[i]);
        memcpy(assembled + out_offset, resp.data, reads[i]);
        out_offset += reads[i];
    }
    assert(out_offset == sizeof(mqtt));
    assert(memcmp(assembled, mqtt, sizeof(mqtt)) == 0);
    assert(ipc_recv(&alice, c.sid, c.gen, 16u, &resp) == NETSTACK_IPC_ERR_AGAIN);
}

static void test_rx_exhaustion_flow_control(void) {
    setup();
    ipc_conn_t c = establish_conn(41022u, 1883u, 0x90000000u, &alice);
    uint8_t stream[700];
    fill_pattern(stream, sizeof(stream), 5u);
    uint32_t base = c.peer_seq;

    /* A segment larger than the bounded RX ring is accepted only up to capacity. */
    cap_reset();
    inject_peer_payload(&c, base, stream, sizeof(stream), 0u);
    assert(g_q.count == 1);
    captured_seg_t a = cap_pop();
    assert(bnet_ntohl(seg_hdr(&a)->ack_seq) == base + NETSTACK_IPC_RX_CAP);
    assert(bnet_ntohs(seg_hdr(&a)->window) == 0u);

    /* While the window is zero, payload from the peer is refused, not dropped. */
    inject_peer_payload(&c, base + NETSTACK_IPC_RX_CAP,
                        stream + NETSTACK_IPC_RX_CAP,
                        (uint16_t)(sizeof(stream) - NETSTACK_IPC_RX_CAP), 0u);
    assert(g_q.count == 1);
    a = cap_pop();
    assert(bnet_ntohl(seg_hdr(&a)->ack_seq) == base + NETSTACK_IPC_RX_CAP);
    assert(bnet_ntohs(seg_hdr(&a)->window) == 0u);

    netstack_ipc_resp_t resp;
    uint8_t collected[700];
    uint16_t got = 0;
    assert(ipc_recv(&alice, c.sid, c.gen, 200u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 200u && memcmp(resp.data, stream, 200u) == 0);
    memcpy(collected + got, resp.data, 200u);
    got += 200u;

    /* Application progress reopens the advertised window. */
    assert(g_q.count == 1);
    a = cap_pop();
    assert(bnet_ntohl(seg_hdr(&a)->ack_seq) == base + NETSTACK_IPC_RX_CAP);
    assert(bnet_ntohs(seg_hdr(&a)->window) == 200u);

    /* Peer retransmits the unaccepted remainder; it now fits. */
    inject_peer_payload(&c, base + NETSTACK_IPC_RX_CAP,
                        stream + NETSTACK_IPC_RX_CAP,
                        (uint16_t)(sizeof(stream) - NETSTACK_IPC_RX_CAP), 0u);
    assert(g_q.count == 1);
    a = cap_pop();
    assert(bnet_ntohl(seg_hdr(&a)->ack_seq) == base + sizeof(stream));
    assert(bnet_ntohs(seg_hdr(&a)->window) == 12u);

    assert(ipc_recv(&alice, c.sid, c.gen, 256u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 256u);
    memcpy(collected + got, resp.data, 256u);
    got += 256u;
    assert(ipc_recv(&alice, c.sid, c.gen, 256u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 244u);
    memcpy(collected + got, resp.data, 244u);
    got += 244u;
    assert(got == sizeof(stream));
    assert(memcmp(collected, stream, sizeof(stream)) == 0);
    assert(ipc_recv(&alice, c.sid, c.gen, 16u, &resp) == NETSTACK_IPC_ERR_AGAIN);
}

static void test_buffered_data_then_eof(void) {
    setup();
    ipc_conn_t c = establish_conn(41023u, 1883u, 0xA0000000u, &alice);
    uint8_t data[100];
    fill_pattern(data, sizeof(data), 6u);
    inject_peer_payload(&c, c.peer_seq, data, sizeof(data), 0u);
    c.peer_seq += sizeof(data);
    cap_reset();
    inject_peer_payload(&c, c.peer_seq, NULL, 0u, TCP_FLAG_FIN);
    c.peer_seq += 1u;
    assert(tcp_get_state(c.sid) == TCP_STATE_CLOSE_WAIT);

    netstack_ipc_resp_t resp;
    assert(ipc_recv(&alice, c.sid, c.gen, 40u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 40u && memcmp(resp.data, data, 40u) == 0);
    assert(ipc_recv(&alice, c.sid, c.gen, 60u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 60u && memcmp(resp.data, data + 40u, 60u) == 0);
    assert(ipc_recv(&alice, c.sid, c.gen, 16u, &resp) == NETSTACK_IPC_ERR_EOF);

    /* CLOSE_WAIT still permits writing, then local close ends access. */
    uint8_t z = 'Z';
    assert(ipc_send(&alice, c.sid, c.gen, PEER_IP, 1883u, &z, 1u, &resp) == NETSTACK_IPC_OK);
    assert(ipc_close(&alice, c.sid, c.gen) == NETSTACK_IPC_OK);
    assert(ipc_recv(&alice, c.sid, c.gen, 16u, &resp) == NETSTACK_IPC_ERR_STATE);
}

static void test_multiple_sockets_and_security(void) {
    setup();
    ipc_conn_t c1 = establish_conn(42000u, 1883u, 0xB0000000u, &alice);
    ipc_conn_t c2 = establish_conn(42001u, 1884u, 0xC0000000u, &alice);
    const uint8_t one[] = {'O', 'N', 'E'};
    const uint8_t two[] = {'T', 'W', 'O'};
    inject_peer_payload(&c1, c1.peer_seq, one, sizeof(one), 0u);
    inject_peer_payload(&c2, c2.peer_seq, two, sizeof(two), 0u);

    netstack_ipc_resp_t resp;
    assert(ipc_recv(&alice, c1.sid, c1.gen, 8u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 3u && memcmp(resp.data, one, 3u) == 0);
    assert(ipc_recv(&alice, c2.sid, c2.gen, 8u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 3u && memcmp(resp.data, two, 3u) == 0);
    assert(ipc_recv(&alice, c1.sid, c1.gen, 8u, &resp) == NETSTACK_IPC_ERR_AGAIN);

    uint8_t b = 'b';
    assert(ipc_send(&bob, c1.sid, c1.gen, PEER_IP, 1883u, &b, 1u, &resp) == NETSTACK_IPC_ERR_DENIED);
    assert(ipc_recv(&bob, c1.sid, c1.gen, 8u, &resp) == NETSTACK_IPC_ERR_DENIED);

    netstack_ipc_caller_t no_send = { .caller_id = 10u, .cap_rights = ALL_RIGHTS & ~NETSTACK_RIGHT_SEND };
    netstack_ipc_caller_t no_recv = { .caller_id = 10u, .cap_rights = ALL_RIGHTS & ~NETSTACK_RIGHT_RECV };
    assert(ipc_send(&no_send, c1.sid, c1.gen, PEER_IP, 1883u, &b, 1u, &resp) == NETSTACK_IPC_ERR_DENIED);
    assert(ipc_recv(&no_recv, c1.sid, c1.gen, 8u, &resp) == NETSTACK_IPC_ERR_DENIED);
    assert(ipc_send(&alice, c1.sid, c1.gen + 7u, PEER_IP, 1883u, &b, 1u, &resp) == NETSTACK_IPC_ERR_DENIED);
    assert(ipc_close(&bob, c1.sid, c1.gen) == NETSTACK_IPC_ERR_DENIED);
    assert(ipc_close(&alice, c1.sid, c1.gen) == NETSTACK_IPC_OK);
    assert(ipc_send(&alice, c1.sid, c1.gen, PEER_IP, 1883u, &b, 1u, &resp) == NETSTACK_IPC_ERR_STATE);
    assert(ipc_recv(&alice, c1.sid, c1.gen, 8u, &resp) == NETSTACK_IPC_ERR_STATE);
    assert(ipc_close(&alice, c1.sid, c1.gen) == NETSTACK_IPC_ERR_STATE);
}

int main(void) {
    test_connect_progress();
    test_connect_refused_timeout_reset();
    test_send_semantics();
    test_partial_wrap_fragmentation();
    test_rx_exhaustion_flow_control();
    test_buffered_data_then_eof();
    test_multiple_sockets_and_security();
    printf("ALL test_netstack_stream tests PASSED\n");
    return 0;
}
