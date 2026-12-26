#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "checksum.h"
#include "ipv4.h"
#include "netbuf.h"
#include "netstack_services.h"
#include "socket_table.h"
#include "tcp.h"
#include "udp.h"

/* Controllable monotonic clock */
static uint64_t g_now_ms = 1000ULL;
static uint64_t test_clock_ms(void *ctx) {
    (void)ctx;
    return g_now_ms;
}

/* Deterministic test-only RNG feeds */
static int test_dhcp_rng(uint32_t *out_xid, void *ctx) {
    (void)ctx;
    *out_xid = 0x51A7B001U;
    return 0;
}

static int test_dns_rng(uint16_t *out_id, void *ctx) {
    (void)ctx;
    *out_id = 0x4242U;
    return 0;
}

static const uint8_t TEST_ISN_SECRET[16] = {
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
    0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x01
};

/* Helpers for big-endian fields */
static uint32_t rd_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | ((uint32_t)p[3]);
}
static void wr_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}
static void wr_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v);
}

/* Link stubs required by ipv4.c when all traffic uses test hooks/loopback. */
int arp_resolve(uint32_t ip, uint8_t *mac) {
    (void)ip;
    (void)mac;
    return -1;
}
int ethernet_tx(netbuf_t *nb, const uint8_t *dst_mac, uint16_t proto) {
    (void)nb;
    (void)dst_mac;
    (void)proto;
    return -1;
}

/* Simulated network state */
typedef struct {
    netif_t *ni;
    uint32_t server_ip;
    uint32_t offered_ip;
    uint32_t subnet_mask;
    uint32_t gateway_ip;
    uint32_t dns_ip;
    uint32_t resolved_host_ip;

    int dhcp_discovers;
    int dhcp_requests;
    int dns_queries;

    uint8_t pending_udp[600];
    uint16_t pending_udp_len;
    uint32_t pending_src_ip;
    uint16_t pending_src_port;
    uint32_t pending_dst_ip;
    uint16_t pending_dst_port;
    int has_pending_udp;
} sim_net_t;

static void inject_udp_rx(uint32_t src_ip, uint16_t src_port,
                          uint32_t dst_ip, uint16_t dst_port,
                          const uint8_t *payload, uint16_t payload_len) {
    netbuf_t nb;
    netbuf_init(&nb);
    uint8_t *p = netbuf_put(&nb, payload_len);
    assert(p != NULL);
    memcpy(p, payload, payload_len);

    uint16_t udp_len = (uint16_t)(sizeof(udphdr_t) + payload_len);
    udphdr_t *uh = (udphdr_t *)netbuf_push(&nb, sizeof(udphdr_t));
    assert(uh != NULL);
    uh->source = bnet_htons(src_port);
    uh->dest = bnet_htons(dst_port);
    uh->len = bnet_htons(udp_len);
    uh->check = 0;
    uh->check = net_csum_udp_ipv4(uh, udp_len, src_ip, dst_ip);

    assert(udp_rx(&nb, src_ip, dst_ip) == 0);
}

static int sim_udp_output_hook(netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip, void *ctx) {
    sim_net_t *sim = (sim_net_t *)ctx;
    assert(netbuf_len(nb) >= sizeof(udphdr_t));
    udphdr_t *uh = (udphdr_t *)netbuf_data(nb);
    uint16_t src_port = bnet_ntohs(uh->source);
    uint16_t dst_port = bnet_ntohs(uh->dest);
    uint16_t udp_len = bnet_ntohs(uh->len);
    assert(udp_len == netbuf_len(nb));

    const uint8_t *payload = netbuf_data(nb) + sizeof(udphdr_t);
    uint16_t payload_len = (uint16_t)(udp_len - sizeof(udphdr_t));

    /* Verify checksum computed by netstack UDP */
    uint16_t orig = uh->check;
    uh->check = 0;
    assert(orig == net_csum_udp_ipv4(uh, udp_len, src_ip, dst_ip));
    uh->check = orig;

    if (dst_port == DHCP_SERVER_PORT) {
        /* Must be broadcast from 0.0.0.0 before lease is bound */
        assert(src_ip == 0U);
        assert(dst_ip == IPV4_ADDR(255, 255, 255, 255));
        assert(src_port == DHCP_CLIENT_PORT);
        assert(payload_len >= DHCP_MIN_PACKET_LEN);
        assert(rd_be32(payload + 236) == DHCP_MAGIC_COOKIE);

        uint8_t msg_type = 0;
        for (uint16_t i = 240; i < payload_len && payload[i] != 255;) {
            uint8_t opt = payload[i++];
            if (opt == 0) continue;
            uint8_t olen = payload[i++];
            if (opt == 53 && olen == 1) msg_type = payload[i];
            i = (uint16_t)(i + olen);
        }

        uint8_t reply[300];
        memset(reply, 0, sizeof(reply));
        reply[0] = 2; /* BOOTREPLY */
        reply[1] = 1;
        reply[2] = 6;
        memcpy(reply + 4, payload + 4, 4); /* echo xid */
        memcpy(reply + 16, &sim->offered_ip, 4); /* yiaddr */
        memcpy(reply + 20, &sim->server_ip, 4);  /* siaddr */
        memcpy(reply + 28, sim->ni->mac.addr, 6);
        wr_be32(reply + 236, DHCP_MAGIC_COOKIE);

        uint16_t pos = 240;
        reply[pos++] = 53; reply[pos++] = 1;
        if (msg_type == DHCP_MSG_DISCOVER) {
            sim->dhcp_discovers++;
            reply[pos++] = DHCP_MSG_OFFER;
        } else if (msg_type == DHCP_MSG_REQUEST) {
            sim->dhcp_requests++;
            reply[pos++] = DHCP_MSG_ACK;
        } else {
            return -1;
        }
        reply[pos++] = 54; reply[pos++] = 4; memcpy(reply + pos, &sim->server_ip, 4); pos += 4;
        reply[pos++] = 1;  reply[pos++] = 4; memcpy(reply + pos, &sim->subnet_mask, 4); pos += 4;
        reply[pos++] = 3;  reply[pos++] = 4; memcpy(reply + pos, &sim->gateway_ip, 4); pos += 4;
        reply[pos++] = 6;  reply[pos++] = 4; memcpy(reply + pos, &sim->dns_ip, 4); pos += 4;
        reply[pos++] = 51; reply[pos++] = 4; wr_be32(reply + pos, 3600u); pos += 4;
        reply[pos++] = 255;

        sim->pending_src_ip = sim->server_ip;
        sim->pending_src_port = DHCP_SERVER_PORT;
        sim->pending_dst_ip = IPV4_ADDR(255, 255, 255, 255);
        sim->pending_dst_port = DHCP_CLIENT_PORT;
        memcpy(sim->pending_udp, reply, pos);
        sim->pending_udp_len = pos;
        sim->has_pending_udp = 1;
        return 0;
    }

    if (dst_port == DNS_SERVER_PORT) {
        assert(src_ip == sim->offered_ip);
        assert(dst_ip == sim->dns_ip);
        assert(payload_len >= 12);
        sim->dns_queries++;

        /* Build DNS A-record response echoing the question */
        uint8_t resp[DNS_MAX_PACKET_LEN];
        memset(resp, 0, sizeof(resp));
        memcpy(resp, payload, 2); /* ID */
        wr_be16(resp + 2, 0x8180u); /* QR=1, RD=1, RA=1, NOERROR */
        wr_be16(resp + 4, 1u);      /* QDCOUNT=1 */
        wr_be16(resp + 6, 1u);      /* ANCOUNT=1 */

        /* Copy question section */
        uint16_t qend = 12;
        while (qend < payload_len && payload[qend] != 0) {
            qend = (uint16_t)(qend + 1u + payload[qend]);
        }
        qend = (uint16_t)(qend + 5u); /* null + qtype + qclass */
        assert(qend <= payload_len);
        memcpy(resp + 12, payload + 12, (size_t)(qend - 12));

        uint16_t pos = qend;
        resp[pos++] = 0xC0; resp[pos++] = 0x0C; /* pointer to question name */
        wr_be16(resp + pos, 1u); pos += 2;      /* TYPE A */
        wr_be16(resp + pos, 1u); pos += 2;      /* CLASS IN */
        wr_be32(resp + pos, 60u); pos += 4;     /* TTL */
        wr_be16(resp + pos, 4u); pos += 2;      /* RDLENGTH */
        memcpy(resp + pos, &sim->resolved_host_ip, 4); pos += 4;

        sim->pending_src_ip = sim->dns_ip;
        sim->pending_src_port = DNS_SERVER_PORT;
        sim->pending_dst_ip = sim->offered_ip;
        sim->pending_dst_port = src_port;
        memcpy(sim->pending_udp, resp, pos);
        sim->pending_udp_len = pos;
        sim->has_pending_udp = 1;
        return 0;
    }

    return -1;
}

static void pump_udp(sim_net_t *sim) {
    while (sim->has_pending_udp) {
        uint8_t copy[600];
        uint16_t len = sim->pending_udp_len;
        uint32_t sip = sim->pending_src_ip;
        uint16_t sport = sim->pending_src_port;
        uint32_t dip = sim->pending_dst_ip;
        uint16_t dport = sim->pending_dst_port;
        memcpy(copy, sim->pending_udp, len);
        sim->has_pending_udp = 0;
        inject_udp_rx(sip, sport, dip, dport, copy, len);
    }
}

/* DNS resolution capture */
static int g_dns_cb_called = 0;
static uint32_t g_dns_resolved_ip = 0;
static void on_dns_resolved(const char *name, ipv4_addr_t *ip, void *arg) {
    (void)arg;
    assert(strcmp(name, "telemetry.bharat.local") == 0);
    assert(ip != NULL);
    g_dns_cb_called = 1;
    g_dns_resolved_ip = ip->addr;
}

/* Simulated TCP capture with single-packet drop for retransmission proof */
typedef struct {
    int drop_next_data;
    int dropped_data_count;
    int data_deliveries;
    uint8_t last_rx[128];
    uint16_t last_rx_len;
    int deliver_to_tcp;
    uint8_t saved_pkt[1500];
    uint16_t saved_len;
    uint32_t saved_src_ip;
    uint32_t saved_dst_ip;
    int has_saved;
} sim_tcp_t;

static int sim_tcp_output_hook(netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip, void *ctx) {
    sim_tcp_t *st = (sim_tcp_t *)ctx;
    uint16_t len = (uint16_t)netbuf_len(nb);
    assert(len >= sizeof(tcphdr_t));
    const tcphdr_t *th = (const tcphdr_t *)netbuf_data(nb);
    uint16_t hdr_len = (uint16_t)(th->doff * 4u);
    uint16_t payload_len = (uint16_t)(len - hdr_len);

    if (payload_len > 0 && st->drop_next_data) {
        st->drop_next_data = 0;
        st->dropped_data_count++;
        return 0; /* Drop packet! */
    }
    if (payload_len > 0) {
        st->data_deliveries++;
        st->last_rx_len = payload_len;
        memcpy(st->last_rx, netbuf_data(nb) + hdr_len, payload_len);
    }

    if (st->deliver_to_tcp) {
        memcpy(st->saved_pkt, netbuf_data(nb), len);
        st->saved_len = len;
        st->saved_src_ip = src_ip;
        st->saved_dst_ip = dst_ip;
        st->has_saved = 1;
    }
    return 0;
}

static void pump_tcp(sim_tcp_t *st) {
    while (st->has_saved) {
        netbuf_t nb;
        netbuf_init(&nb);
        uint8_t *p = netbuf_put(&nb, st->saved_len);
        assert(p != NULL);
        memcpy(p, st->saved_pkt, st->saved_len);
        uint32_t sip = st->saved_src_ip;
        uint32_t dip = st->saved_dst_ip;
        st->has_saved = 0;
        assert(tcp_rx(&nb, sip, dip) == 0);
    }
}

int main(void) {
    socket_table_init();
    tcp_retx_reset_all();
    tcp_set_clock(test_clock_ms, NULL);
    tcp_set_isn_secret(TEST_ISN_SECRET);
    ipv4_set_local_ip(0U);

    netif_t ni;
    memset(&ni, 0, sizeof(ni));
    ni.mac.addr[0] = 0x52; ni.mac.addr[1] = 0x54; ni.mac.addr[2] = 0x00;
    ni.mac.addr[3] = 0x12; ni.mac.addr[4] = 0x34; ni.mac.addr[5] = 0x56;

    sim_net_t sim;
    memset(&sim, 0, sizeof(sim));
    sim.ni = &ni;
    sim.server_ip = IPV4_ADDR(10, 0, 2, 2);
    sim.offered_ip = IPV4_ADDR(10, 0, 2, 15);
    sim.subnet_mask = IPV4_ADDR(255, 255, 255, 0);
    sim.gateway_ip = IPV4_ADDR(10, 0, 2, 2);
    sim.dns_ip = IPV4_ADDR(10, 0, 2, 3);
    sim.resolved_host_ip = IPV4_ADDR(10, 0, 2, 42);

    udp_set_output_hook(sim_udp_output_hook, &sim);
    assert(netstack_services_init(&ni, test_dhcp_rng, NULL, test_dns_rng, NULL) == 0);

    /* 1. Acquire IP via DHCP over netstack UDP */
    assert(netstack_services_start_dhcp() == 0);
    pump_udp(&sim); /* DISCOVER -> OFFER -> REQUEST */
    pump_udp(&sim); /* REQUEST -> ACK -> BOUND */
    assert(sim.dhcp_discovers == 1);
    assert(sim.dhcp_requests == 1);
    assert(netstack_services_dhcp()->state == DHCP_STATE_BOUND);
    assert(ipv4_get_local_ip() == sim.offered_ip);
    printf("PASS: DHCP lease acquired over netstack UDP (10.0.2.15)\n");

    /* 2. Resolve hostname via DNS over netstack UDP */
    g_dns_cb_called = 0;
    g_dns_resolved_ip = 0;
    assert(netstack_services_resolve("telemetry.bharat.local", on_dns_resolved, NULL) == 0);
    pump_udp(&sim);
    assert(sim.dns_queries == 1);
    assert(g_dns_cb_called == 1);
    assert(g_dns_resolved_ip == sim.resolved_host_ip);
    printf("PASS: DNS resolved telemetry.bharat.local over netstack UDP (10.0.2.42)\n");

    /* 3. Exchange TCP data with simulated packet loss & retransmission */
    sim_tcp_t st;
    memset(&st, 0, sizeof(st));
    st.deliver_to_tcp = 1;
    tcp_set_output_hook(sim_tcp_output_hook, &st);

    int server = socket_create();
    int client = socket_create();
    assert(server >= 0 && client >= 0);
    assert(socket_bind(server, IPV4_ADDR(127, 0, 0, 1), 8080) == 0);
    assert(socket_bind(client, IPV4_ADDR(127, 0, 0, 1), 40000) == 0);
    assert(tcp_listen(server) == 0);
    assert(tcp_connect(client, IPV4_ADDR(127, 0, 0, 1), 8080) == 0);
    pump_tcp(&st); /* SYN -> SYN+ACK -> ACK */

    assert(tcp_get_state(client) == TCP_STATE_ESTABLISHED);
    int accepted = tcp_accept(server);
    assert(accepted >= 0);
    assert(tcp_get_state(accepted) == TCP_STATE_ESTABLISHED);

    /* Drop the first DATA segment, advance monotonic clock past RTO, verify retransmission */
    const uint8_t msg[] = "BHARAT_TELEMETRY_OK";
    st.drop_next_data = 1;
    assert(tcp_tx(client, IPV4_ADDR(127, 0, 0, 1), 8080, msg, (uint16_t)(sizeof(msg) - 1)) == 0);
    assert(st.dropped_data_count == 1);
    assert(st.data_deliveries == 0);
    assert(tcp_retx_queue_count(client) == 1);

    g_now_ms += TCP_INITIAL_RTO_MS + 10ULL;
    assert(tcp_timer_tick() >= 1);
    pump_tcp(&st);
    assert(st.data_deliveries == 1);
    assert(st.last_rx_len == (uint16_t)(sizeof(msg) - 1));
    assert(memcmp(st.last_rx, msg, sizeof(msg) - 1) == 0);
    assert(tcp_retx_queue_count(client) == 0);

    /* Graceful teardown */
    assert(tcp_close(client) == 0);
    pump_tcp(&st);
    assert(tcp_close(accepted) == 0);
    pump_tcp(&st);
    assert(tcp_get_state(client) == TCP_STATE_TIME_WAIT);
    assert(tcp_get_state(accepted) == TCP_STATE_CLOSED);

    g_now_ms += TCP_TIME_WAIT_MS + 10ULL;
    (void)tcp_timer_tick();
    assert(tcp_get_state(client) == TCP_STATE_CLOSED);

    udp_set_output_hook(NULL, NULL);
    tcp_set_output_hook(NULL, NULL);
    netstack_services_shutdown();
    printf("PASS: TCP data exchange with packet loss, retransmission, and teardown\n");
    return 0;
}
