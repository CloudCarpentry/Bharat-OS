#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "net/dhcp_client.h"
#include "net/dns_client.h"

static uint8_t g_last_tx[600];
static uint16_t g_last_tx_len = 0;
static int g_tx_count = 0;

static int capture_dhcp_tx(const uint8_t *pkt, uint16_t len, void *ctx) {
    (void)ctx;
    assert(len <= sizeof(g_last_tx));
    memcpy(g_last_tx, pkt, len);
    g_last_tx_len = len;
    g_tx_count++;
    return 0;
}

static uint32_t g_dhcp_xid_val = 0x91A2B3C4u;
static int fake_dhcp_rng(uint32_t *out_xid, void *ctx) {
    (void)ctx;
    *out_xid = g_dhcp_xid_val++;
    return 0;
}

static int capture_dns_tx(const uint8_t *pkt, uint16_t len, ipv4_addr_t server_ip, void *ctx) {
    (void)server_ip;
    (void)ctx;
    assert(len <= sizeof(g_last_tx));
    memcpy(g_last_tx, pkt, len);
    g_last_tx_len = len;
    g_tx_count++;
    return 0;
}

static uint16_t g_dns_id_val = 0x4321u;
static int fake_dns_rng(uint16_t *out_id, void *ctx) {
    (void)ctx;
    *out_id = g_dns_id_val++;
    return 0;
}

static int g_dns_cb_called = 0;
static uint32_t g_dns_cb_ip = 0;
static int g_dns_cb_had_ip = 0;

static void record_dns_cb(const char *name, ipv4_addr_t *ip, void *arg) {
    (void)name;
    (void)arg;
    g_dns_cb_called++;
    if (ip) {
        g_dns_cb_had_ip = 1;
        g_dns_cb_ip = ip->addr;
    } else {
        g_dns_cb_had_ip = 0;
        g_dns_cb_ip = 0;
    }
}

static void write_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xffu);
    p[1] = (uint8_t)((v >> 16) & 0xffu);
    p[2] = (uint8_t)((v >> 8) & 0xffu);
    p[3] = (uint8_t)(v & 0xffu);
}

static uint16_t build_dhcp_reply(uint8_t *out, uint32_t xid, const uint8_t mac[6],
                                 uint8_t msg_type, uint32_t yiaddr_be, uint32_t server_be,
                                 uint32_t mask_be, uint32_t gw_be, uint32_t lease_s) {
    memset(out, 0, 300);
    out[0] = 2u; /* BOOTREPLY */
    out[1] = 1u; /* Ethernet */
    out[2] = 6u; /* HLEN */
    write_be32(out + 4, xid);
    memcpy(out + 16, &yiaddr_be, 4);
    memcpy(out + 28, mac, 6);
    write_be32(out + 236, DHCP_MAGIC_COOKIE);

    uint16_t pos = 240u;
    out[pos++] = 53u; out[pos++] = 1u; out[pos++] = msg_type;
    out[pos++] = 54u; out[pos++] = 4u; memcpy(out + pos, &server_be, 4); pos += 4u;
    out[pos++] = 1u;  out[pos++] = 4u; memcpy(out + pos, &mask_be, 4); pos += 4u;
    out[pos++] = 3u;  out[pos++] = 4u; memcpy(out + pos, &gw_be, 4); pos += 4u;
    out[pos++] = 51u; out[pos++] = 4u; write_be32(out + pos, lease_s); pos += 4u;
    out[pos++] = 255u;
    return pos;
}

static void test_dhcp_flow_and_validation(void) {
    netif_t ni;
    memset(&ni, 0, sizeof(ni));
    mac_addr_t mac = {{0x02, 0x11, 0x22, 0x33, 0x44, 0x55}};
    netif_set_mac(&ni, &mac);

    dhcp_client_t c;
    dhcp_client_init(&c, &ni);

    /* Fail closed without TX and RNG hooks */
    assert(dhcp_client_start(&c) == -1);
    dhcp_client_set_tx(&c, capture_dhcp_tx, NULL);
    assert(dhcp_client_start(&c) == -1);
    dhcp_client_set_rng(&c, fake_dhcp_rng, NULL);

    g_tx_count = 0;
    assert(dhcp_client_start(&c) == 0);
    assert(c.state == DHCP_STATE_SELECTING);
    assert(g_tx_count == 1);
    assert(g_last_tx[0] == 1u); /* BOOTREQUEST */

    uint32_t ip_be = 0x0f02000au;     /* 10.0.2.15 */
    uint32_t srv_be = 0x0202000au;    /* 10.0.2.2 */
    uint32_t mask_be = 0x00ffffffu;   /* 255.255.255.0 */
    uint32_t gw_be = 0x0202000au;     /* 10.0.2.2 */

    /* Reject truncated reply and mismatched XID */
    uint8_t pkt[320];
    uint16_t len = build_dhcp_reply(pkt, c.xid + 1u, mac.addr, DHCP_MSG_OFFER,
                                    ip_be, srv_be, mask_be, gw_be, 600u);
    assert(dhcp_client_input(&c, pkt, 100u) == -1);
    assert(dhcp_client_input(&c, pkt, len) == -1);
    assert(c.state == DHCP_STATE_SELECTING);

    /* Reject truncated option extending past end of packet */
    len = build_dhcp_reply(pkt, c.xid, mac.addr, DHCP_MSG_OFFER,
                           ip_be, srv_be, mask_be, gw_be, 600u);
    pkt[240] = 53u;
    pkt[241] = 200u; /* exceeds remaining buffer */
    assert(dhcp_client_input(&c, pkt, len) == -1);

    /* Valid OFFER -> REQUESTING and sends REQUEST */
    len = build_dhcp_reply(pkt, c.xid, mac.addr, DHCP_MSG_OFFER,
                           ip_be, srv_be, mask_be, gw_be, 600u);
    assert(dhcp_client_input(&c, pkt, len) == 0);
    assert(c.state == DHCP_STATE_REQUESTING);
    assert(g_tx_count == 2);

    /* Valid ACK -> BOUND and configures netif */
    len = build_dhcp_reply(pkt, c.xid, mac.addr, DHCP_MSG_ACK,
                           ip_be, srv_be, mask_be, gw_be, 600u);
    assert(dhcp_client_input(&c, pkt, len) == 0);
    assert(c.state == DHCP_STATE_BOUND);
    assert(ni.ip_addr.addr == ip_be);
    assert(ni.netmask.addr == mask_be);
    assert(ni.gateway.addr == gw_be);
    assert(c.t1 == 300u);

    /* NAK in REQUESTING resets to INIT */
    assert(dhcp_client_start(&c) == 0);
    len = build_dhcp_reply(pkt, c.xid, mac.addr, DHCP_MSG_OFFER,
                           ip_be, srv_be, mask_be, gw_be, 600u);
    assert(dhcp_client_input(&c, pkt, len) == 0);
    assert(c.state == DHCP_STATE_REQUESTING);
    len = build_dhcp_reply(pkt, c.xid, mac.addr, DHCP_MSG_NAK,
                           0u, srv_be, 0u, 0u, 0u);
    assert(dhcp_client_input(&c, pkt, len) == 0);
    assert(c.state == DHCP_STATE_INIT);

    /* Retry timeout returns to INIT after exhausting retries */
    assert(dhcp_client_start(&c) == 0);
    c.max_retries = 2;
    for (int i = 0; i < 60; i++) {
        dhcp_client_tick(&c);
    }
    assert(c.state == DHCP_STATE_INIT);

    printf("PASS: test_dhcp_flow_and_validation\n");
}

static void test_dns_flow_and_malformed(void) {
    ipv4_addr_t srv = { .addr = 0x08080808u };
    dns_client_init(srv);

    /* Fail closed without TX and RNG hooks */
    assert(dns_resolve("example.com", record_dns_cb, NULL) == -1);
    dns_client_set_tx(capture_dns_tx, NULL);
    assert(dns_resolve("example.com", record_dns_cb, NULL) == -1);
    dns_client_set_rng(fake_dns_rng, NULL);

    /* Reject invalid domain names */
    assert(dns_resolve("", record_dns_cb, NULL) == -1);
    assert(dns_resolve(".bad.com", record_dns_cb, NULL) == -1);
    assert(dns_resolve("bad..com", record_dns_cb, NULL) == -1);
    assert(dns_resolve("bad space.com", record_dns_cb, NULL) == -1);

    /* Valid query */
    g_tx_count = 0;
    g_dns_cb_called = 0;
    assert(dns_resolve("example.com", record_dns_cb, NULL) == 0);
    assert(g_tx_count == 1);
    assert(dns_client_pending_count() == 1);
    uint16_t tx_id = (uint16_t)(((uint16_t)g_last_tx[0] << 8) | g_last_tx[1]);

    /* Malformed compression-pointer self-loop must be rejected safely */
    uint8_t bad_loop[16] = {
        (uint8_t)(tx_id >> 8), (uint8_t)(tx_id & 0xffu),
        0x81, 0x80, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
        0xC0, 0x0C, /* points to offset 12 (itself) */
        0x00, 0x01
    };
    assert(dns_client_input(bad_loop, sizeof(bad_loop)) == -1);
    assert(g_dns_cb_called == 0);
    assert(dns_client_pending_count() == 1);

    /* Valid response using compression pointer 0xC00C for answer name */
    uint8_t resp[64];
    memset(resp, 0, sizeof(resp));
    memcpy(resp, g_last_tx, g_last_tx_len);
    resp[2] = 0x81; resp[3] = 0x80; /* QR=1, RD=1, RA=1, NOERROR */
    resp[6] = 0x00; resp[7] = 0x01; /* ANCOUNT = 1 */
    uint16_t pos = g_last_tx_len;
    resp[pos++] = 0xC0; resp[pos++] = 0x0C; /* pointer to QNAME */
    resp[pos++] = 0x00; resp[pos++] = 0x01; /* TYPE A */
    resp[pos++] = 0x00; resp[pos++] = 0x01; /* CLASS IN */
    resp[pos++] = 0x00; resp[pos++] = 0x00; resp[pos++] = 0x00; resp[pos++] = 0x3C; /* TTL 60 */
    resp[pos++] = 0x00; resp[pos++] = 0x04; /* RDLENGTH 4 */
    resp[pos++] = 93; resp[pos++] = 184; resp[pos++] = 216; resp[pos++] = 34;

    assert(dns_client_input(resp, pos) == 0);
    assert(g_dns_cb_called == 1);
    assert(g_dns_cb_had_ip == 1);
    uint8_t expected_ip[4] = {93, 184, 216, 34};
    assert(memcmp(&g_dns_cb_ip, expected_ip, 4) == 0);
    assert(dns_client_pending_count() == 0);

    /* NXDOMAIN returns NULL IP to callback */
    g_dns_cb_called = 0;
    assert(dns_resolve("missing.local", record_dns_cb, NULL) == 0);
    memcpy(resp, g_last_tx, g_last_tx_len);
    resp[2] = 0x81; resp[3] = 0x83; /* RCODE = NXDOMAIN (3) */
    assert(dns_client_input(resp, g_last_tx_len) == 0);
    assert(g_dns_cb_called == 1 && g_dns_cb_had_ip == 0);
    assert(dns_client_pending_count() == 0);

    /* Timeout invokes callback with NULL IP after retries */
    g_dns_cb_called = 0;
    assert(dns_resolve("timeout.local", record_dns_cb, NULL) == 0);
    for (int i = 0; i < 100; i++) {
        dns_client_tick();
    }
    assert(g_dns_cb_called == 1 && g_dns_cb_had_ip == 0);
    assert(dns_client_pending_count() == 0);

    printf("PASS: test_dns_flow_and_malformed\n");
}

int main(void) {
    test_dhcp_flow_and_validation();
    test_dns_flow_and_malformed();
    printf("All DHCP and DNS client tests passed!\n");
    return 0;
}
