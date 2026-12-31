#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "checksum.h"
#include "ipv4.h"
#include "netbuf.h"
#include "net/dns_client.h"
#include "netstack_ipc.h"
#include "netstack_services.h"
#include "socket_table.h"
#include "tcp.h"
#include "udp.h"

/* Link stubs for non-loopback transmit paths. */
int arp_resolve(uint32_t ip, uint8_t *mac) { (void)ip; (void)mac; return -1; }
int ethernet_tx(netbuf_t *nb, const uint8_t *dst_mac, uint16_t proto) {
    (void)nb; (void)dst_mac; (void)proto; return -1;
}

static uint64_t g_now_ms = 1000ULL;
static uint64_t test_clock_ms(void *ctx) { (void)ctx; return g_now_ms; }

static const uint8_t TEST_SECRET[16] = {
    0x91, 0x82, 0x73, 0x64, 0x55, 0x46, 0x37, 0x28,
    0x19, 0x0A, 0xFB, 0xEC, 0xDD, 0xCE, 0xBF, 0xA0
};

#define ALL_RIGHTS (NETSTACK_RIGHT_CREATE | NETSTACK_RIGHT_BIND | NETSTACK_RIGHT_CONNECT | \
                    NETSTACK_RIGHT_SEND | NETSTACK_RIGHT_RECV | NETSTACK_RIGHT_CLOSE)

static void put_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)((v >> 8) & 0xffu);
    p[1] = (uint8_t)(v & 0xffu);
}

static uint16_t read_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static int inject_udp_payload(uint32_t src_ip, uint16_t src_port,
                              uint32_t dst_ip, uint16_t dst_port,
                              const uint8_t *payload, uint16_t len) {
    netbuf_t nb;
    netbuf_init(&nb);
    if (len > 0u) {
        uint8_t *p = netbuf_put(&nb, len);
        assert(p != NULL);
        memcpy(p, payload, len);
    }
    uint16_t udp_len = (uint16_t)(sizeof(udphdr_t) + len);
    udphdr_t *uh = (udphdr_t *)netbuf_push(&nb, sizeof(udphdr_t));
    assert(uh != NULL);
    uh->source = bnet_htons(src_port);
    uh->dest = bnet_htons(dst_port);
    uh->len = bnet_htons(udp_len);
    uh->check = 0;
    uh->check = net_csum_udp_ipv4(uh, udp_len, src_ip, dst_ip);
    return udp_rx(&nb, src_ip, dst_ip);
}

static int32_t ipc_udp_recv(const netstack_ipc_caller_t *caller, int32_t sid,
                            uint32_t gen, uint16_t max_len,
                            netstack_ipc_resp_t *resp) {
    netstack_ipc_req_t req;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_RECV;
    req.sock_id = sid;
    req.cap_generation = gen;
    req.data_len = max_len;
    return netstack_ipc_handle(caller, &req, resp);
}

static void open_udp_socket(const netstack_ipc_caller_t *caller, uint32_t ip,
                            uint16_t port, int32_t *sid_out, uint32_t *gen_out) {
    netstack_ipc_req_t req;
    netstack_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_CREATE;
    req.proto = NETSTACK_PROTO_UDP;
    assert(netstack_ipc_handle(caller, &req, &resp) == NETSTACK_IPC_OK);
    *sid_out = resp.sock_id;
    *gen_out = resp.cap_generation;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_BIND;
    req.sock_id = *sid_out;
    req.cap_generation = *gen_out;
    req.addr = ip;
    req.port = port;
    assert(netstack_ipc_handle(caller, &req, &resp) == NETSTACK_IPC_OK);
}

static void test_udp_datagrams_senders_and_limits(void) {
    socket_table_init();
    tcp_retx_reset_all();
    tcp_set_clock(test_clock_ms, NULL);
    tcp_set_isn_secret(TEST_SECRET);
    netstack_ipc_init();
    ipv4_set_local_ip(IPV4_ADDR(127, 0, 0, 1));
    udp_set_output_hook(NULL, NULL);

    netstack_ipc_caller_t alice = { .caller_id = 10u, .cap_rights = ALL_RIGHTS };
    int32_t sid;
    uint32_t gen;
    open_udp_socket(&alice, IPV4_ADDR(127, 0, 0, 1), 5000u, &sid, &gen);
    netstack_ipc_resp_t resp;

    /* Empty queue is explicit backpressure (AGAIN). */
    assert(ipc_udp_recv(&alice, sid, gen, 64u, &resp) == NETSTACK_IPC_ERR_AGAIN);

    /* Two senders: boundaries and sender IP/port stay with each datagram. */
    const uint8_t a_data[] = "alpha";
    const uint8_t b_data[] = "beta!!!";
    assert(inject_udp_payload(IPV4_ADDR(10, 0, 0, 1), 1111u,
                              IPV4_ADDR(127, 0, 0, 1), 5000u, a_data, 5u) == 0);
    assert(inject_udp_payload(IPV4_ADDR(10, 0, 0, 2), 2222u,
                              IPV4_ADDR(127, 0, 0, 1), 5000u, b_data, 7u) == 0);

    assert(ipc_udp_recv(&alice, sid, gen, 64u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 5u && memcmp(resp.data, a_data, 5u) == 0);
    assert(resp.peer_addr == IPV4_ADDR(10, 0, 0, 1) && resp.peer_port == 1111u);

    assert(ipc_udp_recv(&alice, sid, gen, 64u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 7u && memcmp(resp.data, b_data, 7u) == 0);
    assert(resp.peer_addr == IPV4_ADDR(10, 0, 0, 2) && resp.peer_port == 2222u);
    assert(ipc_udp_recv(&alice, sid, gen, 64u, &resp) == NETSTACK_IPC_ERR_AGAIN);

    /* Zero-length datagram is preserved, including its sender. */
    assert(inject_udp_payload(IPV4_ADDR(10, 0, 0, 3), 3333u,
                              IPV4_ADDR(127, 0, 0, 1), 5000u, NULL, 0u) == 0);
    assert(ipc_udp_recv(&alice, sid, gen, 16u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 0u);
    assert(resp.peer_addr == IPV4_ADDR(10, 0, 0, 3) && resp.peer_port == 3333u);

    /* Short receive buffer truncates and discards the rest of that datagram. */
    const uint8_t long_data[] = "0123456789";
    assert(inject_udp_payload(IPV4_ADDR(10, 0, 0, 4), 4444u,
                              IPV4_ADDR(127, 0, 0, 1), 5000u, long_data, 10u) == 0);
    assert(ipc_udp_recv(&alice, sid, gen, 4u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 4u && memcmp(resp.data, "0123", 4u) == 0);
    assert(resp.peer_port == 4444u);
    assert(ipc_udp_recv(&alice, sid, gen, 64u, &resp) == NETSTACK_IPC_ERR_AGAIN);
    assert(inject_udp_payload(IPV4_ADDR(10, 0, 0, 5), 5555u,
                              IPV4_ADDR(127, 0, 0, 1), 5000u, (const uint8_t *)"next", 4u) == 0);
    assert(ipc_udp_recv(&alice, sid, gen, 64u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 4u && memcmp(resp.data, "next", 4u) == 0);

    /* Oversized datagram is dropped whole, never partially copied. */
    uint8_t oversized[NETSTACK_IPC_MAX_PAYLOAD + 1u];
    memset(oversized, 0xAB, sizeof(oversized));
    assert(inject_udp_payload(IPV4_ADDR(10, 0, 0, 6), 6666u,
                              IPV4_ADDR(127, 0, 0, 1), 5000u,
                              oversized, (uint16_t)sizeof(oversized)) == 0);
    assert(ipc_udp_recv(&alice, sid, gen, 300u, &resp) == NETSTACK_IPC_ERR_AGAIN);
    assert(inject_udp_payload(IPV4_ADDR(10, 0, 0, 6), 6667u,
                              IPV4_ADDR(127, 0, 0, 1), 5000u, (const uint8_t *)"ok", 2u) == 0);
    assert(ipc_udp_recv(&alice, sid, gen, 64u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 2u && memcmp(resp.data, "ok", 2u) == 0);
    assert(resp.peer_port == 6667u);

    /* Queue saturation: bounded depth, deterministic tail drop, FIFO order. */
    for (uint32_t i = 0; i < NETSTACK_IPC_UDP_QUEUE_DEPTH; i++) {
        uint8_t payload[2] = { (uint8_t)('A' + i), 0u };
        assert(inject_udp_payload(IPV4_ADDR(10, 0, 1, (uint8_t)(i + 1u)),
                                 (uint16_t)(7000u + i),
                                 IPV4_ADDR(127, 0, 0, 1), 5000u,
                                 payload, 2u) == 0);
    }
    assert(inject_udp_payload(IPV4_ADDR(10, 0, 1, 99), 7999u,
                              IPV4_ADDR(127, 0, 0, 1), 5000u,
                              (const uint8_t *)"XX", 2u) == 0);
    for (uint32_t i = 0; i < NETSTACK_IPC_UDP_QUEUE_DEPTH; i++) {
        assert(ipc_udp_recv(&alice, sid, gen, 64u, &resp) == NETSTACK_IPC_OK);
        assert(resp.data_len == 2u);
        assert(resp.data[0] == (uint8_t)('A' + i));
        assert(resp.peer_port == (uint16_t)(7000u + i));
    }
    assert(ipc_udp_recv(&alice, sid, gen, 64u, &resp) == NETSTACK_IPC_ERR_AGAIN);
    assert(inject_udp_payload(IPV4_ADDR(10, 0, 1, 20), 7010u,
                              IPV4_ADDR(127, 0, 0, 1), 5000u,
                              (const uint8_t *)"after", 5u) == 0);
    assert(ipc_udp_recv(&alice, sid, gen, 64u, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 5u && memcmp(resp.data, "after", 5u) == 0);

    /* Malformed/truncated UDP packets are rejected before queueing. */
    netbuf_t bad;
    netbuf_init(&bad);
    udphdr_t *uh = (udphdr_t *)netbuf_put(&bad, sizeof(udphdr_t));
    uh->source = bnet_htons(9999u);
    uh->dest = bnet_htons(5000u);
    uh->len = bnet_htons(7u);
    uh->check = 0;
    assert(udp_rx(&bad, IPV4_ADDR(10, 0, 0, 9), IPV4_ADDR(127, 0, 0, 1)) == -1);

    netbuf_init(&bad);
    uh = (udphdr_t *)netbuf_put(&bad, sizeof(udphdr_t));
    uh->source = bnet_htons(9999u);
    uh->dest = bnet_htons(5000u);
    uh->len = bnet_htons(20u);
    uh->check = 0;
    assert(udp_rx(&bad, IPV4_ADDR(10, 0, 0, 9), IPV4_ADDR(127, 0, 0, 1)) == -1);

    netbuf_init(&bad);
    uh = (udphdr_t *)netbuf_put(&bad, sizeof(udphdr_t) + 4u);
    uh->source = bnet_htons(9999u);
    uh->dest = bnet_htons(5000u);
    uh->len = bnet_htons(12u);
    uh->check = 0x1234u;
    assert(udp_rx(&bad, IPV4_ADDR(10, 0, 0, 9), IPV4_ADDR(127, 0, 0, 1)) == -1);
    assert(ipc_udp_recv(&alice, sid, gen, 64u, &resp) == NETSTACK_IPC_ERR_AGAIN);

    printf("PASS: test_udp_datagrams_senders_and_limits\n");
}

/* ---------------- DNS client validation ---------------- */

static uint8_t g_tx[700];
static uint16_t g_tx_len;
static int g_tx_count;
static uint16_t g_rng_next = 0x2000u;
static int g_rng_fail = 0;

static int capture_dns_tx(const uint8_t *pkt, uint16_t len, ipv4_addr_t server_ip, void *ctx) {
    (void)server_ip;
    (void)ctx;
    assert(len <= sizeof(g_tx));
    memcpy(g_tx, pkt, len);
    g_tx_len = len;
    g_tx_count++;
    return 0;
}

static int seq_dns_rng(uint16_t *out_id, void *ctx) {
    (void)ctx;
    if (g_rng_fail) {
        return -1;
    }
    *out_id = g_rng_next++;
    return 0;
}

static int const_dns_rng(uint16_t *out_id, void *ctx) {
    (void)ctx;
    if (g_rng_fail) {
        return -1;
    }
    *out_id = 0x1234u;
    return 0;
}

static int zero_dns_rng(uint16_t *out_id, void *ctx) {
    (void)ctx;
    *out_id = 0u;
    return 0;
}

static int g_cb_count;
static int g_cb_had_ip;
static uint32_t g_cb_ip;

static void record_dns(const char *name, ipv4_addr_t *ip, void *arg) {
    (void)name;
    (void)arg;
    g_cb_count++;
    if (ip) {
        g_cb_had_ip = 1;
        g_cb_ip = ip->addr;
    } else {
        g_cb_had_ip = 0;
        g_cb_ip = 0;
    }
}

static uint16_t question_end(const uint8_t *pkt, uint16_t len) {
    uint16_t pos = 12u;
    while (pos < len && pkt[pos] != 0u) {
        pos = (uint16_t)(pos + 1u + pkt[pos]);
        assert(pos < len);
    }
    pos = (uint16_t)(pos + 1u + 4u); /* root + QTYPE + QCLASS */
    assert(pos <= len);
    return pos;
}

static uint16_t build_dns_response(const uint8_t *query, uint16_t qlen,
                                   uint8_t *out, uint16_t cap,
                                   uint16_t id, uint16_t flags, uint16_t ancount,
                                   const uint8_t ip[4]) {
    assert(qlen >= 12u && cap > 64u);
    uint16_t qend = question_end(query, qlen);
    memset(out, 0, cap);
    put_be16(out + 0, id);
    put_be16(out + 2, flags);
    put_be16(out + 4, 1u);
    put_be16(out + 6, ancount);
    memcpy(out + 12, query + 12, (size_t)(qend - 12u));
    uint16_t pos = qend;
    if (ancount > 0u) {
        out[pos++] = 0xC0;
        out[pos++] = 0x0C;
        put_be16(out + pos, 1u); pos += 2u;
        put_be16(out + pos, 1u); pos += 2u;
        out[pos++] = 0; out[pos++] = 0; out[pos++] = 0; out[pos++] = 60;
        put_be16(out + pos, 4u); pos += 2u;
        memcpy(out + pos, ip, 4u); pos += 4u;
    }
    return pos;
}

static void reset_dns_test_state(void) {
    ipv4_addr_t srv = { .addr = IPV4_ADDR(10, 0, 2, 3) };
    dns_client_init(srv);
    dns_client_set_tx(capture_dns_tx, NULL);
    g_rng_fail = 0;
    g_rng_next = 0x2000u;
    dns_client_set_rng(seq_dns_rng, NULL);
    g_cb_count = 0;
    g_cb_had_ip = 0;
    g_cb_ip = 0;
    g_tx_count = 0;
}

static void test_dns_validation_and_stale_responses(void) {
    reset_dns_test_state();
    ipv4_addr_t srv = { .addr = IPV4_ADDR(10, 0, 2, 3) };
    ipv4_addr_t wrong_src = { .addr = IPV4_ADDR(10, 0, 2, 99) };
    const uint8_t answer_ip[4] = { 10, 0, 2, 42 };

    assert(dns_resolve("source.test", record_dns, NULL) == 0);
    assert(g_tx_count == 1);
    assert(dns_client_pending_count() == 1);
    uint16_t tx_id = read_be16(g_tx);
    uint8_t base[700];
    uint16_t base_len = build_dns_response(g_tx, g_tx_len, base, sizeof(base),
                                           tx_id, 0x8180u, 1u, answer_ip);

    /* Wrong source IP or port and wrong transaction ID: reject, keep pending. */
    assert(dns_client_input_from(base, base_len, wrong_src, DNS_SERVER_PORT) == -1);
    assert(dns_client_input_from(base, base_len, srv, 5353u) == -1);
    assert(g_cb_count == 0 && dns_client_pending_count() == 1);

    uint8_t bad[800];
    memcpy(bad, base, base_len);
    bad[0] ^= 0x01u;
    assert(dns_client_input_from(bad, base_len, srv, DNS_SERVER_PORT) == -1);
    assert(g_cb_count == 0 && dns_client_pending_count() == 1);

    /* Wrong question name / type: reject, keep pending. */
    memcpy(bad, base, base_len);
    bad[13] = (uint8_t)('x'); /* first label char of "source.test" */
    assert(dns_client_input_from(bad, base_len, srv, DNS_SERVER_PORT) == -1);
    assert(dns_client_input_from(base, base_len, srv, DNS_SERVER_PORT) == 0);
    assert(g_cb_count == 1 && g_cb_had_ip == 1);
    assert(memcmp(&g_cb_ip, answer_ip, 4u) == 0);
    assert(dns_client_pending_count() == 0);

    /* Duplicate/late response after completion is unsolicited and ignored. */
    assert(dns_client_input_from(base, base_len, srv, DNS_SERVER_PORT) == -1);
    assert(g_cb_count == 1);

    /* Structure checks on a fresh pending transaction. */
    assert(dns_resolve("malformed.test", record_dns, NULL) == 0);
    tx_id = read_be16(g_tx);
    base_len = build_dns_response(g_tx, g_tx_len, base, sizeof(base),
                                  tx_id, 0x8180u, 1u, answer_ip);
    uint16_t qend = question_end(base, base_len);
    g_cb_count = 0;

    /* Too short, not a response, truncated flag, bad opcode, QDCOUNT != 1. */
    memcpy(bad, base, base_len);
    assert(dns_client_input_from(bad, 11u, srv, DNS_SERVER_PORT) == -1);
    memcpy(bad, base, base_len); put_be16(bad + 2, 0x0180u);
    assert(dns_client_input_from(bad, base_len, srv, DNS_SERVER_PORT) == -1);
    memcpy(bad, base, base_len); put_be16(bad + 2, 0x8380u);
    assert(dns_client_input_from(bad, base_len, srv, DNS_SERVER_PORT) == -1);
    memcpy(bad, base, base_len); put_be16(bad + 2, 0x8980u);
    assert(dns_client_input_from(bad, base_len, srv, DNS_SERVER_PORT) == -1);
    memcpy(bad, base, base_len); put_be16(bad + 4, 2u);
    assert(dns_client_input_from(bad, base_len, srv, DNS_SERVER_PORT) == -1);

    /* Wrong QTYPE, truncated answer, trailing bytes, bad RDLENGTH. */
    memcpy(bad, base, base_len); put_be16(bad + qend - 4u, 28u);
    assert(dns_client_input_from(bad, base_len, srv, DNS_SERVER_PORT) == -1);
    memcpy(bad, base, base_len);
    assert(dns_client_input_from(bad, (uint16_t)(base_len - 1u), srv, DNS_SERVER_PORT) == -1);
    memcpy(bad, base, base_len); bad[base_len] = 0u;
    assert(dns_client_input_from(bad, (uint16_t)(base_len + 1u), srv, DNS_SERVER_PORT) == -1);
    memcpy(bad, base, base_len); put_be16(bad + base_len - 6u, 5u);
    assert(dns_client_input_from(bad, base_len, srv, DNS_SERVER_PORT) == -1);
    memcpy(bad, base, base_len); put_be16(bad + 6, 2u);
    assert(dns_client_input_from(bad, base_len, srv, DNS_SERVER_PORT) == -1);
    memcpy(bad, base, base_len); put_be16(bad + 8, 1u);
    assert(dns_client_input_from(bad, base_len, srv, DNS_SERVER_PORT) == -1);

    /* Compression-loop question name is rejected. */
    memcpy(bad, base, base_len);
    bad[12] = 0xC0u; bad[13] = 0x0Cu;
    assert(dns_client_input_from(bad, base_len, srv, DNS_SERVER_PORT) == -1);

    assert(g_cb_count == 0 && dns_client_pending_count() == 1);
    assert(dns_client_input_from(base, base_len, srv, DNS_SERVER_PORT) == 0);
    assert(g_cb_count == 1 && g_cb_had_ip == 1);
    assert(dns_client_pending_count() == 0);

    /* Late response after retry timeout is stale and ignored. */
    assert(dns_resolve("late.test", record_dns, NULL) == 0);
    uint16_t late_id = read_be16(g_tx);
    uint16_t late_len = build_dns_response(g_tx, g_tx_len, base, sizeof(base),
                                           late_id, 0x8180u, 1u, answer_ip);
    g_cb_count = 0;
    for (int i = 0; i < 100; i++) {
        dns_client_tick();
    }
    assert(g_cb_count == 1 && g_cb_had_ip == 0);
    assert(dns_client_pending_count() == 0);
    assert(dns_client_input_from(base, late_len, srv, DNS_SERVER_PORT) == -1);
    assert(g_cb_count == 1);

    printf("PASS: test_dns_validation_and_stale_responses\n");
}

static void test_dns_entropy_and_retired_ids(void) {
    reset_dns_test_state();
    ipv4_addr_t srv = { .addr = IPV4_ADDR(10, 0, 2, 3) };
    const uint8_t answer_ip[4] = { 10, 0, 2, 42 };
    uint8_t base[700];

    /* Missing, zero, or failing entropy fails closed. */
    dns_client_set_rng(NULL, NULL);
    assert(dns_resolve("entropy.test", record_dns, NULL) == -1);
    dns_client_set_rng(zero_dns_rng, NULL);
    assert(dns_resolve("entropy.test", record_dns, NULL) == -1);
    assert(dns_client_pending_count() == 0);
    g_rng_fail = 1;
    dns_client_set_rng(seq_dns_rng, NULL);
    assert(dns_resolve("entropy.test", record_dns, NULL) == -1);
    assert(dns_client_pending_count() == 0);
    g_rng_fail = 0;

    /* Pending transaction IDs must be unique. */
    dns_client_set_rng(const_dns_rng, NULL);
    assert(dns_resolve("one.test", record_dns, NULL) == 0);
    assert(dns_resolve("two.test", record_dns, NULL) == -1);
    assert(dns_client_pending_count() == 1);
    uint16_t len = build_dns_response(g_tx, g_tx_len, base, sizeof(base),
                                      0x1234u, 0x8180u, 1u, answer_ip);
    assert(dns_client_input_from(base, len, srv, DNS_SERVER_PORT) == 0);
    assert(dns_client_pending_count() == 0);

    /* Reusing the same ID for the same name while its retired reply could
     * still arrive is refused; a different name is distinguishable. */
    assert(dns_resolve("one.test", record_dns, NULL) == -1);
    assert(dns_resolve("two.test", record_dns, NULL) == 0);
    assert(dns_client_pending_count() == 1);

    printf("PASS: test_dns_entropy_and_retired_ids\n");
}

/* ---------------- DNS over UDP socket source association ---------------- */

static uint8_t g_service_query[700];
static uint16_t g_service_query_len;
static uint16_t g_service_src_port;
static uint32_t g_service_src_ip;
static int g_service_tx_count;

static int service_udp_hook(netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip, void *ctx) {
    (void)dst_ip;
    (void)ctx;
    assert(netbuf_len(nb) >= sizeof(udphdr_t));
    const udphdr_t *uh = (const udphdr_t *)netbuf_data(nb);
    g_service_src_ip = src_ip;
    g_service_src_port = bnet_ntohs(uh->source);
    uint16_t len = (uint16_t)netbuf_len(nb);
    assert(len <= sizeof(g_service_query));
    memcpy(g_service_query, netbuf_data(nb), len);
    g_service_query_len = len;
    g_service_tx_count++;
    return 0;
}

static int test_dhcp_rng(uint32_t *out_xid, void *ctx) {
    (void)ctx;
    *out_xid = 0x51A7B001u;
    return 0;
}

static int test_dns_rng(uint16_t *out_id, void *ctx) {
    (void)ctx;
    *out_id = 0x4242u;
    return 0;
}

static int failing_dns_rng(uint16_t *out_id, void *ctx) {
    (void)out_id;
    (void)ctx;
    return -1;
}

static void test_services_dns_source_validation(void) {
    socket_table_init();
    tcp_retx_reset_all();
    tcp_set_clock(test_clock_ms, NULL);
    tcp_set_isn_secret(TEST_SECRET);
    netstack_ipc_init();
    netstack_services_shutdown();
    udp_set_output_hook(service_udp_hook, NULL);
    ipv4_set_local_ip(IPV4_ADDR(10, 0, 2, 15));

    netif_t ni;
    memset(&ni, 0, sizeof(ni));
    /* Fail closed without DNS entropy or when entropy fails. */
    assert(netstack_services_init(&ni, test_dhcp_rng, NULL, NULL, NULL) == -1);
    assert(netstack_services_init(&ni, test_dhcp_rng, NULL, failing_dns_rng, NULL) == -1);
    assert(netstack_services_init(&ni, test_dhcp_rng, NULL, test_dns_rng, NULL) == 0);

    ipv4_addr_t dns_srv = { .addr = IPV4_ADDR(10, 0, 2, 3) };
    ipv4_addr_t wrong_srv = { .addr = IPV4_ADDR(10, 0, 2, 99) };
    dns_client_init(dns_srv); /* hooks installed by services_init are retained */
    g_cb_count = 0;
    g_cb_had_ip = 0;
    g_service_tx_count = 0;

    assert(netstack_services_resolve("service.test", record_dns, NULL) == 0);
    assert(g_service_tx_count == 1);
    assert(g_service_src_ip == IPV4_ADDR(10, 0, 2, 15));
    assert(g_service_src_port >= NETSTACK_DNS_PORT_MIN);
    assert(g_service_src_port != NETSTACK_DNS_LOCAL_PORT);

    const uint8_t *query = g_service_query + sizeof(udphdr_t);
    uint16_t qlen = (uint16_t)(g_service_query_len - sizeof(udphdr_t));
    uint8_t resp[700];
    const uint8_t answer_ip[4] = { 10, 0, 2, 42 };
    uint16_t resp_len = build_dns_response(query, qlen, resp, sizeof(resp),
                                           read_be16(query), 0x8180u, 1u, answer_ip);

    /* Wrong server IP and wrong source port are rejected by the DNS layer. */
    assert(inject_udp_payload(wrong_srv.addr, DNS_SERVER_PORT,
                              IPV4_ADDR(10, 0, 2, 15), g_service_src_port,
                              resp, resp_len) == 0);
    assert(g_cb_count == 0 && dns_client_pending_count() == 1);
    assert(inject_udp_payload(dns_srv.addr, 5353u,
                              IPV4_ADDR(10, 0, 2, 15), g_service_src_port,
                              resp, resp_len) == 0);
    assert(g_cb_count == 0 && dns_client_pending_count() == 1);

    /* Correct server IP/port completes the pending query. */
    assert(inject_udp_payload(dns_srv.addr, DNS_SERVER_PORT,
                              IPV4_ADDR(10, 0, 2, 15), g_service_src_port,
                              resp, resp_len) == 0);
    assert(g_cb_count == 1 && g_cb_had_ip == 1);
    assert(memcmp(&g_cb_ip, answer_ip, 4u) == 0);
    assert(dns_client_pending_count() == 0);

    /* A repeated response is stale. */
    assert(inject_udp_payload(dns_srv.addr, DNS_SERVER_PORT,
                              IPV4_ADDR(10, 0, 2, 15), g_service_src_port,
                              resp, resp_len) == 0);
    assert(g_cb_count == 1);

    udp_set_output_hook(NULL, NULL);
    netstack_services_shutdown();
    printf("PASS: test_services_dns_source_validation\n");
}

int main(void) {
    test_udp_datagrams_senders_and_limits();
    test_dns_validation_and_stale_responses();
    test_dns_entropy_and_retired_ids();
    test_services_dns_source_validation();
    printf("All UDP datagram and DNS validation tests passed!\n");
    return 0;
}
