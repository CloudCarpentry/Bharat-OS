#ifndef NETSTACK_SERVICES_H
#define NETSTACK_SERVICES_H

#include <stdint.h>
#include "net/dhcp_client.h"
#include "net/dns_client.h"

#define NETSTACK_DNS_LOCAL_PORT 53053u
/* Entropy-derived ephemeral DNS UDP source port range (RFC 6335 dynamic). */
#define NETSTACK_DNS_PORT_MIN 49152u
#define NETSTACK_DNS_PORT_RANGE 16384u
#define NETSTACK_DNS_PORT_ATTEMPTS 8u

/*
 * Connects the freestanding DHCP (RFC 2131) and DNS (RFC 1035) clients in
 * core/lib/net/ to netstack's UDP sockets.
 */
int netstack_services_init(netif_t *ni,
                           dhcp_rng_fn_t dhcp_rng, void *dhcp_rng_ctx,
                           dns_rng_fn_t dns_rng, void *dns_rng_ctx);

/* Start DHCP discovery on the bound UDP/68 socket. */
int netstack_services_start_dhcp(void);

/* Resolve a hostname via the bound DNS UDP socket. */
int netstack_services_resolve(const char *hostname, dns_callback_t cb, void *arg);

/* Drive DHCP and DNS retransmission timers (call once per timer tick). */
void netstack_services_tick(void);

/* Query the underlying DHCP client state (NULL if not initialized). */
dhcp_client_t *netstack_services_dhcp(void);

/* Tear down bound DHCP/DNS sockets. */
void netstack_services_shutdown(void);

#endif /* NETSTACK_SERVICES_H */
