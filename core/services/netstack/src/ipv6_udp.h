#ifndef NETSTACK_IPV6_UDP_H
#define NETSTACK_IPV6_UDP_H

#include "ipv6.h"
#include "netbuf.h"
#include "udp.h"

/* Bounded IPv6 UDP transport with isolated endpoint state.
 * Datagrams are bounded to the IPv6 minimum-MTU payload so callers need no
 * fragment reassembly. Endpoint and pool state are instance based so the
 * simulated network can keep independent per-device endpoint tables. */

#define IPV6_UDP_MAX_ENDPOINTS 16u
#define IPV6_UDP_QUEUE_DEPTH 4u
#define IPV6_UDP_POOL_SIZE 16u
#define IPV6_UDP_MAX_PAYLOAD 1472u

typedef struct {
    uint32_t max_endpoints;
    uint32_t queue_depth;
    uint32_t pool_size;
} ipv6_udp_config_t;

typedef struct {
    uint8_t in_use;
    ipv6_addr_t local_addr; /* unspecified means wildcard */
    uint16_t local_port;
    uint32_t if_scope;      /* 0 means any interface */
    uint16_t q_head;
    uint16_t q_tail;
    uint16_t q_count;
    uint16_t q_slots[IPV6_UDP_QUEUE_DEPTH];
    uint32_t rx_delivered;
    uint32_t rx_dropped;
} ipv6_udp_endpoint_t;

typedef struct {
    uint8_t in_use;
    uint16_t len;
    uint16_t src_port;
    uint16_t dst_port;
    ipv6_addr_t src_addr;
    ipv6_addr_t dst_addr;
    uint8_t data[IPV6_UDP_MAX_PAYLOAD];
} ipv6_udp_datagram_t;

typedef struct {
    uint32_t max_endpoints;
    uint32_t queue_depth;
    uint32_t pool_size;
    ipv6_udp_endpoint_t endpoints[IPV6_UDP_MAX_ENDPOINTS];
    ipv6_udp_datagram_t pool[IPV6_UDP_POOL_SIZE];
} ipv6_udp_table_t;

typedef struct {
    ipv6_addr_t src_addr;
    ipv6_addr_t dst_addr;
    uint16_t src_port;
    uint16_t dst_port;
    uint16_t len;       /* original datagram payload length */
    uint16_t copied;    /* bytes copied into the caller buffer */
    uint8_t truncated;
} ipv6_udp_rx_info_t;

typedef int (*ipv6_udp_tx_fn)(netbuf_t *nb,
                              const ipv6_addr_t *src,
                              const ipv6_addr_t *dst,
                              void *ctx);

int  ipv6_udp_table_init(ipv6_udp_table_t *t, const ipv6_udp_config_t *cfg);
void ipv6_udp_table_reset(ipv6_udp_table_t *t);
int  ipv6_udp_table_bind(ipv6_udp_table_t *t, const ipv6_addr_t *local_addr,
                         uint16_t local_port, uint32_t if_scope);
int  ipv6_udp_table_unbind(ipv6_udp_table_t *t, int endpoint);
int  ipv6_udp_table_lookup(const ipv6_udp_table_t *t, const ipv6_addr_t *dst,
                           uint16_t port, uint32_t if_scope);
int  ipv6_udp_table_rx(ipv6_udp_table_t *t, netbuf_t *nb,
                       const ipv6_addr_t *src, const ipv6_addr_t *dst,
                       uint32_t if_scope);
int  ipv6_udp_table_recv(ipv6_udp_table_t *t, int endpoint, uint8_t *buf,
                         uint16_t cap, ipv6_udp_rx_info_t *info);
int  ipv6_udp_table_endpoint_count(const ipv6_udp_table_t *t);
int  ipv6_udp_table_queue_count(const ipv6_udp_table_t *t, int endpoint);
int  ipv6_udp_table_pool_used(const ipv6_udp_table_t *t);
uint32_t ipv6_udp_table_rx_drops(const ipv6_udp_table_t *t);

/* Shared datagram build/checksum path used by sends and fixtures. */
int ipv6_udp_build_datagram(netbuf_t *nb, const ipv6_addr_t *src,
                            const ipv6_addr_t *dst, uint16_t src_port,
                            uint16_t dst_port, const uint8_t *payload,
                            uint16_t len);
int ipv6_udp_send(const ipv6_addr_t *src, const ipv6_addr_t *dst,
                  uint16_t src_port, uint16_t dst_port,
                  const uint8_t *payload, uint16_t len,
                  ipv6_udp_tx_fn tx, void *ctx);

/* Default table wrappers used by the integrated netstack path. */
ipv6_udp_table_t *ipv6_udp_default_table(void);
void ipv6_udp_reset(void);
int  ipv6_udp_bind(const ipv6_addr_t *local_addr, uint16_t local_port,
                   uint32_t if_scope);
int  ipv6_udp_unbind(int endpoint);
int  ipv6_udp_lookup(const ipv6_addr_t *dst, uint16_t port, uint32_t if_scope);
int  ipv6_udp_rx(netbuf_t *nb, const ipv6_addr_t *src,
                 const ipv6_addr_t *dst);
int  ipv6_udp_recv(int endpoint, uint8_t *buf, uint16_t cap,
                   ipv6_udp_rx_info_t *info);

#endif /* NETSTACK_IPV6_UDP_H */
