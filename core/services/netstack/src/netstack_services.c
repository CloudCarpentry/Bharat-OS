#include "netstack_services.h"
#include "socket_table.h"
#include "ipv4.h"
#include "udp.h"

static dhcp_client_t g_dhcp_client;
static int g_dhcp_sock = -1;
static int g_dns_sock = -1;
static int g_services_ready = 0;

static int dhcp_udp_tx(const uint8_t *pkt, uint16_t len, void *ctx) {
    (void)ctx;
    if (g_dhcp_sock < 0 || !pkt || len == 0) {
        return -1;
    }

    uint32_t dst_ip = IPV4_ADDR(255, 255, 255, 255);
    uint32_t src_ip = 0U;

    if (g_dhcp_client.state == DHCP_STATE_RENEWING &&
        g_dhcp_client.server_ip.addr != 0U &&
        ipv4_get_local_ip() != 0U) {
        src_ip = ipv4_get_local_ip();
        dst_ip = g_dhcp_client.server_ip.addr;
    }

    return udp_tx_from(g_dhcp_sock, src_ip, dst_ip, DHCP_SERVER_PORT, pkt, len);
}

static void dhcp_udp_rx_cb(int id, uint32_t src_ip, uint16_t src_port,
                           const uint8_t *data, uint16_t len) {
    (void)id;
    (void)src_ip;
    if (src_port != DHCP_SERVER_PORT || !g_services_ready) {
        return;
    }

    dhcp_state_t prev = g_dhcp_client.state;
    if (dhcp_client_input(&g_dhcp_client, data, len) == 0 &&
        prev != DHCP_STATE_BOUND &&
        g_dhcp_client.state == DHCP_STATE_BOUND &&
        g_dhcp_client.ni != NULL) {
        ipv4_set_local_ip(g_dhcp_client.ni->ip_addr.addr);
        if (g_dhcp_client.dns_server.addr != 0U) {
            (void)dns_client_init(g_dhcp_client.dns_server);
        }
    }
}

static int dns_udp_tx(const uint8_t *pkt, uint16_t len, ipv4_addr_t server_ip, void *ctx) {
    (void)ctx;
    if (g_dns_sock < 0 || !pkt || len == 0 || server_ip.addr == 0U) {
        return -1;
    }
    return udp_tx(g_dns_sock, server_ip.addr, DNS_SERVER_PORT, pkt, len);
}

static void dns_udp_rx_cb(int id, uint32_t src_ip, uint16_t src_port,
                          const uint8_t *data, uint16_t len) {
    (void)id;
    (void)src_ip;
    if (src_port != DNS_SERVER_PORT || !g_services_ready) {
        return;
    }
    (void)dns_client_input(data, len);
}

int netstack_services_init(netif_t *ni,
                           dhcp_rng_fn_t dhcp_rng, void *dhcp_rng_ctx,
                           dns_rng_fn_t dns_rng, void *dns_rng_ctx) {
    if (!ni) {
        return -1;
    }
    netstack_services_shutdown();

    g_dhcp_sock = socket_create();
    if (g_dhcp_sock < 0) {
        return -1;
    }
    if (socket_bind(g_dhcp_sock, SOCK_ANY_IP, DHCP_CLIENT_PORT) != 0) {
        netstack_services_shutdown();
        return -1;
    }
    (void)socket_set_rx_callback(g_dhcp_sock, dhcp_udp_rx_cb);

    g_dns_sock = socket_create();
    if (g_dns_sock < 0) {
        netstack_services_shutdown();
        return -1;
    }
    if (socket_bind(g_dns_sock, SOCK_ANY_IP, NETSTACK_DNS_LOCAL_PORT) != 0) {
        netstack_services_shutdown();
        return -1;
    }
    (void)socket_set_rx_callback(g_dns_sock, dns_udp_rx_cb);

    dhcp_client_init(&g_dhcp_client, ni);
    dhcp_client_set_tx(&g_dhcp_client, dhcp_udp_tx, NULL);
    dhcp_client_set_rng(&g_dhcp_client, dhcp_rng, dhcp_rng_ctx);

    dns_client_set_tx(dns_udp_tx, NULL);
    dns_client_set_rng(dns_rng, dns_rng_ctx);

    g_services_ready = 1;
    return 0;
}

int netstack_services_start_dhcp(void) {
    if (!g_services_ready) {
        return -1;
    }
    return dhcp_client_start(&g_dhcp_client);
}

int netstack_services_resolve(const char *hostname, dns_callback_t cb, void *arg) {
    if (!g_services_ready) {
        return -1;
    }
    return dns_resolve(hostname, cb, arg);
}

void netstack_services_tick(void) {
    if (!g_services_ready) {
        return;
    }
    dhcp_client_tick(&g_dhcp_client);
    dns_client_tick();
}

dhcp_client_t *netstack_services_dhcp(void) {
    if (!g_services_ready) {
        return NULL;
    }
    return &g_dhcp_client;
}

void netstack_services_shutdown(void) {
    g_services_ready = 0;
    if (g_dhcp_sock >= 0) {
        (void)socket_close(g_dhcp_sock);
        g_dhcp_sock = -1;
    }
    if (g_dns_sock >= 0) {
        (void)socket_close(g_dns_sock);
        g_dns_sock = -1;
    }
    dhcp_client_set_tx(&g_dhcp_client, NULL, NULL);
    dns_client_set_tx(NULL, NULL);
}
