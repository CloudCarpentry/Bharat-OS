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
    (void)nb; (void)dst_mac; (void)proto; return -1;
}

static const uint32_t LOCAL_IP = IPV4_ADDR(10, 0, 2, 15);
static const uint32_t PEER_IP  = IPV4_ADDR(10, 0, 2, 16);
static const uint8_t TEST_SECRET[16] = {
    0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0xF6, 0x07, 0x18,
    0x29, 0x3A, 0x4B, 0x5C, 0x6D, 0x7E, 0x8F, 0x90
};

static uint64_t g_now_ms = 1000ULL;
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

static void cap_reset(void) { memset(&g_q, 0, sizeof(g_q)); }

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

static void build_tcp_seg(netbuf_t *nb, uint32_t src_ip, uint16_t src_port,
                          uint32_t dst_ip, uint16_t dst_port,
                          uint32_t seq, uint32_t ack, uint8_t flags, uint16_t wnd) {
    netbuf_init(nb);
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
    h->ack = (flags & TCP_FLAG_ACK) ? 1u : 0u;
    h->window = bnet_htons(wnd);
    h->check = 0;
    h->check = net_csum_tcp_ipv4(h, netbuf_len(nb), src_ip, dst_ip);
}

static void inject_tcp(uint32_t src_ip, uint16_t src_port,
                       uint32_t dst_ip, uint16_t dst_port,
                       uint32_t seq, uint32_t ack, uint8_t flags, uint16_t wnd) {
    netbuf_t nb;
    build_tcp_seg(&nb, src_ip, src_port, dst_ip, dst_port, seq, ack, flags, wnd);
    assert(tcp_rx(&nb, src_ip, dst_ip) == 0);
}

static void setup(void) {
    socket_table_init();
    tcp_retx_reset_all();
    g_now_ms = 1000ULL;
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
static netstack_ipc_caller_t eve   = { .caller_id = 30u, .cap_rights = ALL_RIGHTS };

static void ipc_create_tcp(const netstack_ipc_caller_t *caller, int32_t *sid, uint32_t *gen) {
    netstack_ipc_req_t req; netstack_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_CREATE;
    req.proto = NETSTACK_PROTO_TCP;
    assert(netstack_ipc_handle(caller, &req, &resp) == NETSTACK_IPC_OK);
    *sid = resp.sock_id;
    *gen = resp.cap_generation;
}

static void ipc_bind(const netstack_ipc_caller_t *caller, int32_t sid, uint32_t gen, uint16_t port) {
    netstack_ipc_req_t req; netstack_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_BIND;
    req.sock_id = sid;
    req.cap_generation = gen;
    req.addr = LOCAL_IP;
    req.port = port;
    assert(netstack_ipc_handle(caller, &req, &resp) == NETSTACK_IPC_OK);
}

static int32_t ipc_close(const netstack_ipc_caller_t *caller, int32_t sid, uint32_t gen) {
    netstack_ipc_req_t req; netstack_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_CLOSE;
    req.sock_id = sid;
    req.cap_generation = gen;
    return netstack_ipc_handle(caller, &req, &resp);
}

/* Establish a single IPC TCP connection (client side only; server is a raw socket). */
static int32_t establish_one(uint16_t cport, uint16_t sport, uint32_t *gen_out) {
    int32_t sid; uint32_t gen;
    ipc_create_tcp(&alice, &sid, &gen);
    ipc_bind(&alice, sid, gen, cport);
    netstack_ipc_req_t req; netstack_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_CONNECT;
    req.sock_id = sid;
    req.cap_generation = gen;
    req.addr = PEER_IP;
    req.port = sport;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_AGAIN);
    assert(g_q.count == 1);
    captured_seg_t syn = cap_pop();
    uint32_t client_iss = bnet_ntohl(seg_hdr(&syn)->seq);
    /* Server SYN-ACK */
    inject_tcp(PEER_IP, sport, LOCAL_IP, cport, 0x50000000u, client_iss + 1u,
               TCP_FLAG_SYN | TCP_FLAG_ACK, 4096u);
    assert(tcp_get_state(sid) == TCP_STATE_ESTABLISHED);
    assert(g_q.count == 1);
    cap_pop(); /* ACK */
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_OK);
    *gen_out = gen;
    return sid;
}

/* Test 1: IPC close then FIN/ACK handshake completes; slot freed only after TIME_WAIT. */
static void test_ipc_close_fin_ack(void) {
    setup();
    uint32_t gen;
    int32_t sid = establish_one(41001u, 1883u, &gen);

    /* Close via IPC initiates graceful close but does not destroy immediately. */
    assert(ipc_close(&alice, sid, gen) == NETSTACK_IPC_OK);
    /* Old handle rejected immediately. */
    netstack_ipc_req_t req; netstack_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_SEND;
    req.sock_id = sid; req.cap_generation = gen;
    req.addr = PEER_IP; req.port = 1883u;
    req.data_len = 1u;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_STATE);
    assert(tcp_get_state(sid) == TCP_STATE_FIN_WAIT_1);

    /* Client FIN delivered to peer -> TIME_WAIT after ACK. */
    assert(g_q.count == 1);
    captured_seg_t fin = cap_pop();
    assert(seg_hdr(&fin)->fin == 1);
    /* Peer ACKs the FIN. */
    uint32_t cseq = socket_get(sid)->tcp_seq;
    inject_tcp(PEER_IP, 1883u, LOCAL_IP, 41001u, 0x50000001u, cseq,
               TCP_FLAG_ACK, 4096u);
    assert(tcp_get_state(sid) == TCP_STATE_FIN_WAIT_2);

    /* Peer sends FIN; client ACKs and enters TIME_WAIT. */
    inject_tcp(PEER_IP, 1883u, LOCAL_IP, 41001u,
               0x50000001u, cseq, TCP_FLAG_FIN | TCP_FLAG_ACK, 4096u);
    assert(tcp_get_state(sid) == TCP_STATE_TIME_WAIT);

    /* Slot still retained while TIME_WAIT. */
    assert(socket_get(sid) != NULL);
    {
        tcp_diagnostics_t td;
        netstack_ipc_diagnostics_t id;
        tcp_get_diagnostics(&td);
        netstack_ipc_get_diagnostics(&id);
        assert(td.app_closed_closing >= 1u);
        assert(td.time_wait >= 1u);
        assert(id.close_deferred >= 1u);
        assert(id.close_ok >= 1u);
        assert(id.sockets_closing >= 1u);
    }

    /* Expire TIME_WAIT. */
    g_now_ms = 1000ULL + TCP_TIME_WAIT_MS;
    assert(tcp_timer_tick() == 1);
    assert(tcp_get_state(sid) == TCP_STATE_CLOSED);
    /* Slot freed. */
    assert(socket_get(sid) == NULL);
    {
        tcp_diagnostics_t td;
        tcp_get_diagnostics(&td);
        assert(td.app_closed_closing == 0u);
        assert(td.deferred_frees >= 1u);
    }

    printf("PASS: test_ipc_close_fin_ack\n");
}

/* Test 2: FIN retransmission after drop. */
static void test_fin_retransmission(void) {
    setup();
    uint32_t gen;
    int32_t sid = establish_one(41002u, 1883u, &gen);

    assert(ipc_close(&alice, sid, gen) == NETSTACK_IPC_OK);
    assert(tcp_retx_queue_count(sid) == 1);
    /* Drop the FIN. */
    assert(g_q.count == 1);
    cap_pop();
    assert(g_q.count == 0);

    /* Before RTO: no retransmission. */
    g_now_ms = 1000ULL + TCP_INITIAL_RTO_MS - 1u;
    assert(tcp_timer_tick() == 0);
    assert(g_q.count == 0);

    /* At RTO: FIN retransmitted. */
    g_now_ms = 1000ULL + TCP_INITIAL_RTO_MS;
    assert(tcp_timer_tick() == 1);
    assert(g_q.count == 1);
    captured_seg_t fin = cap_pop();
    assert(seg_hdr(&fin)->fin == 1);

    printf("PASS: test_fin_retransmission\n");
}

/* Test 3: slot not reused while closing, and slot exhaustion recovers. */
static void test_slot_not_reused_while_closing(void) {
    setup();
    uint32_t gen;
    int32_t sid = establish_one(41003u, 1883u, &gen);
    assert(ipc_close(&alice, sid, gen) == NETSTACK_IPC_OK);
    /* tcp still closing; slot must not be free. */
    assert(socket_get(sid) != NULL);

    /* The closing slot is retained, so only MAX_SOCKETS-1 other slots are free. */
    int created = 0;
    for (int i = 0; i < MAX_SOCKETS + 5; i++) {
        int ns = socket_create();
        if (ns < 0) break;
        assert(ns != sid);
        created++;
    }
    assert(created == MAX_SOCKETS - 1);
    assert(socket_get(sid) != NULL);

    /* Drive the closing connection to completion (ACK then peer FIN then expiry). */
    uint32_t cseq = socket_get(sid)->tcp_seq;
    inject_tcp(PEER_IP, 1883u, LOCAL_IP, 41003u, 0x50000001u, cseq, TCP_FLAG_ACK, 4096u);
    inject_tcp(PEER_IP, 1883u, LOCAL_IP, 41003u, 0x50000001u, cseq,
               TCP_FLAG_FIN | TCP_FLAG_ACK, 4096u);
    assert(tcp_get_state(sid) == TCP_STATE_TIME_WAIT);
    g_now_ms = 1000ULL + TCP_TIME_WAIT_MS;
    assert(tcp_timer_tick() == 1);
    assert(socket_get(sid) == NULL);

    /* Recovery: the released slot can be allocated again. */
    assert(socket_create() >= 0);
    printf("PASS: test_slot_not_reused_while_closing\n");
}

/* Test 4: old handle rejected immediately. */
static void test_old_handle_rejected(void) {
    setup();
    uint32_t gen;
    int32_t sid = establish_one(41004u, 1883u, &gen);
    assert(ipc_close(&alice, sid, gen) == NETSTACK_IPC_OK);
    netstack_ipc_req_t req; netstack_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_RECV;
    req.sock_id = sid; req.cap_generation = gen;
    req.data_len = 4u;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_STATE);
    /* After close the handle is no longer in use. */
    req.cap_generation = gen + 1u;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_STATE);
    printf("PASS: test_old_handle_rejected\n");
}

/* Test 5: unauthorized close. */
static void test_unauthorized_close(void) {
    setup();
    uint32_t gen;
    int32_t sid = establish_one(41005u, 1883u, &gen);
    netstack_ipc_caller_t norights = { .caller_id = 10u, .cap_rights = 0u };
    assert(ipc_close(&norights, sid, gen) == NETSTACK_IPC_ERR_DENIED);
    /* eve (different owner) denied. */
    assert(ipc_close(&eve, sid, gen) == NETSTACK_IPC_ERR_DENIED);
    {
        netstack_ipc_diagnostics_t id;
        netstack_ipc_get_diagnostics(&id);
        assert(id.close_denied >= 2u);
    }
    /* socket still open. */
    assert(tcp_get_state(sid) == TCP_STATE_ESTABLISHED);
    /* alice can close. */
    assert(ipc_close(&alice, sid, gen) == NETSTACK_IPC_OK);
    printf("PASS: test_unauthorized_close\n");
}

/* Test 6: repeated close requests. */
static void test_repeated_close(void) {
    setup();
    uint32_t gen;
    int32_t sid = establish_one(41006u, 1883u, &gen);
    assert(ipc_close(&alice, sid, gen) == NETSTACK_IPC_OK);
    /* Second close rejected (handle no longer in use). */
    assert(ipc_close(&alice, sid, gen) == NETSTACK_IPC_ERR_STATE);
    printf("PASS: test_repeated_close\n");
}

/* Test 7: application isolation during deferred cleanup. */
static void test_application_isolation(void) {
    setup();
    uint32_t genA, genB;
    int32_t sidA = establish_one(41007u, 1883u, &genA);
    int32_t sidB = establish_one(41008u, 1884u, &genB);

    /* Close A. */
    assert(ipc_close(&alice, sidA, genA) == NETSTACK_IPC_OK);
    /* B still usable by alice. */
    netstack_ipc_req_t req; netstack_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_SEND;
    req.sock_id = sidB; req.cap_generation = genB;
    req.addr = PEER_IP; req.port = 1884u;
    req.data_len = 1u;
    uint8_t b = 'x';
    req.data[0] = b;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_OK);
    /* A's handle denied. */
    req.sock_id = sidA; req.cap_generation = genA;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_STATE);

    /* bob cannot operate on alice's B. */
    assert(ipc_close(&bob, sidB, genB) == NETSTACK_IPC_ERR_DENIED);
    printf("PASS: test_application_isolation\n");
}

/* Test 8: pool exhaustion and recovery. */
static void test_pool_exhaustion_recovery(void) {
    setup();
    uint32_t gen;
    int32_t sid = establish_one(41009u, 1883u, &gen);

    /* Fill retx pool via sends. */
    uint8_t byte = 'a';
    netstack_ipc_req_t req; netstack_ipc_resp_t resp;
    for (int i = 0; i < (int)TCP_RETX_POOL_SIZE; i++) {
        memset(&req, 0, sizeof(req));
        req.opcode = NETSTACK_OP_SOCKET_SEND;
        req.sock_id = sid; req.cap_generation = gen;
        req.addr = PEER_IP; req.port = 1883u;
        req.data_len = 1u;
        req.data[0] = byte;
        assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_OK);
    }
    /* Next send backpressure. */
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_SEND;
    req.sock_id = sid; req.cap_generation = gen;
    req.addr = PEER_IP; req.port = 1883u;
    req.data_len = 1u;
    req.data[0] = byte;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_AGAIN);

    /* Close fails while pool full. */
    assert(ipc_close(&alice, sid, gen) == NETSTACK_IPC_ERR_AGAIN);
    {
        tcp_diagnostics_t td;
        netstack_ipc_diagnostics_t id;
        tcp_get_diagnostics(&td);
        netstack_ipc_get_diagnostics(&id);
        assert(td.retx_in_use == TCP_RETX_POOL_SIZE);
        assert(td.close_backpressure >= 1u);
        assert(id.close_backpressure >= 1u);
    }

    /* Recovery: drain pool. */
    tcp_retx_reset_all();
    assert(ipc_close(&alice, sid, gen) == NETSTACK_IPC_OK);
    printf("PASS: test_pool_exhaustion_recovery\n");
}

/* Test 9: TIME_WAIT expiration frees slot. */
static void test_time_wait_expiry_frees_slot(void) {
    setup();
    uint32_t gen;
    int32_t sid = establish_one(41010u, 1883u, &gen);
    assert(ipc_close(&alice, sid, gen) == NETSTACK_IPC_OK);

    /* Drive to TIME_WAIT: deliver ACK then peer FIN. */
    assert(g_q.count >= 1);
    /* ACK the client FIN. */
    uint32_t cseq = socket_get(sid)->tcp_seq;
    inject_tcp(PEER_IP, 1883u, LOCAL_IP, 41010u, 0x50000001u, cseq,
               TCP_FLAG_ACK, 4096u);
    /* Peer FIN. */
    inject_tcp(PEER_IP, 1883u, LOCAL_IP, 41010u, 0x50000001u, cseq,
               TCP_FLAG_FIN | TCP_FLAG_ACK, 4096u);
    assert(tcp_get_state(sid) == TCP_STATE_TIME_WAIT);

    /* Not expired yet. */
    g_now_ms = 1000ULL + TCP_TIME_WAIT_MS - 1u;
    assert(tcp_timer_tick() == 0);
    assert(socket_get(sid) != NULL);

    /* Expire. */
    g_now_ms = 1000ULL + TCP_TIME_WAIT_MS;
    assert(tcp_timer_tick() == 1);
    assert(tcp_get_state(sid) == TCP_STATE_CLOSED);
    assert(socket_get(sid) == NULL);
    printf("PASS: test_time_wait_expiry_frees_slot\n");
}

/* Test 10: 1000 deterministic cycles. */
static void test_thousand_cycles(void) {
    for (int i = 0; i < 1000; i++) {
        setup();
        uint32_t gen;
        uint16_t cport = (uint16_t)(42000u + (i % 1000));
        int32_t sid = establish_one(cport, 1883u, &gen);
        assert(ipc_close(&alice, sid, gen) == NETSTACK_IPC_OK);
        /* Drive to closed via TIME_WAIT expiry. */
        uint32_t cseq = socket_get(sid)->tcp_seq;
        inject_tcp(PEER_IP, 1883u, LOCAL_IP, cport, 0x50000001u, cseq,
                   TCP_FLAG_ACK, 4096u);
        inject_tcp(PEER_IP, 1883u, LOCAL_IP, cport, 0x50000001u, cseq,
                   TCP_FLAG_FIN | TCP_FLAG_ACK, 4096u);
        g_now_ms = 1000ULL + TCP_TIME_WAIT_MS;
        tcp_timer_tick();
        assert(socket_get(sid) == NULL);
    }
    printf("PASS: test_thousand_cycles\n");
}

int main(void) {
    test_ipc_close_fin_ack();
    test_fin_retransmission();
    test_slot_not_reused_while_closing();
    test_old_handle_rejected();
    test_unauthorized_close();
    test_repeated_close();
    test_application_isolation();
    test_pool_exhaustion_recovery();
    test_time_wait_expiry_frees_slot();
    test_thousand_cycles();
    printf("ALL test_netstack_tcp_lifecycle tests PASSED\n");
    return 0;
}
