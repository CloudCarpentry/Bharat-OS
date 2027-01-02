#ifndef NETSTACK_IPV6_H
#define NETSTACK_IPV6_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "netbuf.h"

/* IPv6 constants */
#define IPV6_VERSION 6
#define IPV6_HDR_LEN 40
#define IPV6_MIN_MTU 1280
#define IPV6_HOP_LIMIT_DEFAULT 64

/* Next header values */
#define IPV6_NH_HOP_BY_HOP 0
#define IPV6_NH_TCP 6
#define IPV6_NH_UDP 17
#define IPV6_NH_ICMPV6 58
#define IPV6_NH_NONE 59
#define IPV6_NH_DEST_OPTS 60
#define IPV6_NH_FRAGMENT 44
#define IPV6_NH_ROUTING 43
#define IPV6_NH_AUTH 51
#define IPV6_NH_ESP 50

/* Extension header limits */
#define IPV6_MAX_EXT_HEADERS 4
#define IPV6_MAX_OPTIONS 8

/* 128-bit address */
typedef union {
    uint8_t  bytes[16];
    uint8_t  addr[16];
    uint16_t words[8];
    uint32_t dwords[4];
    uint64_t qwords[2];
} ipv6_addr_t;

/* Well-known addresses */
extern const ipv6_addr_t IPV6_ADDR_UNSPECIFIED;
extern const ipv6_addr_t IPV6_ADDR_LOOPBACK;
extern const ipv6_addr_t IPV6_ADDR_ALL_NODES_LINK_LOCAL;
extern const ipv6_addr_t IPV6_ADDR_ALL_ROUTERS_LINK_LOCAL;

/* IPv6 header (wire format) */
#pragma pack(push, 1)
typedef struct {
    uint8_t  vtc;      /* version (4) + traffic class high nibble */
    uint8_t  tcfl;     /* traffic class low nibble + flow label high nibble */
    uint16_t flow;     /* flow label low 16 bits (network byte order) */
    uint16_t payload_len;
    uint8_t  next_header;
    uint8_t  hop_limit;
    ipv6_addr_t src;
    ipv6_addr_t dst;
} ipv6_hdr_t;
#pragma pack(pop)

/* Address helpers */
void ipv6_addr_copy(ipv6_addr_t *dst, const ipv6_addr_t *src);
int  ipv6_addr_equal(const ipv6_addr_t *a, const ipv6_addr_t *b);
int  ipv6_addr_compare(const ipv6_addr_t *a, const ipv6_addr_t *b);
int  ipv6_addr_is_unspecified(const ipv6_addr_t *a);
int  ipv6_addr_is_loopback(const ipv6_addr_t *a);
int  ipv6_addr_is_multicast(const ipv6_addr_t *a);
int  ipv6_addr_is_link_local(const ipv6_addr_t *a);
int  ipv6_addr_is_global_unicast(const ipv6_addr_t *a);
int  ipv6_addr_is_solicited_node(const ipv6_addr_t *a); /* multicast? helper for target */
ipv6_addr_t ipv6_solicited_node_multicast(const ipv6_addr_t *addr);
ipv6_addr_t ipv6_make_link_local_from_mac(const uint8_t mac[6]);

/* Header field access */
uint8_t  ipv6_get_version(const ipv6_hdr_t *h);
uint8_t  ipv6_get_traffic_class(const ipv6_hdr_t *h);
uint32_t ipv6_get_flow_label(const ipv6_hdr_t *h);
void     ipv6_set_version_tc_fl(ipv6_hdr_t *h, uint8_t tc, uint32_t flow_label);

/* Configuration */
int ipv6_set_local_addr(const ipv6_addr_t *addr);
ipv6_addr_t ipv6_get_local_addr(void);
int ipv6_is_local_address(const ipv6_addr_t *addr);

/* Parsing / building */
int ipv6_parse(netbuf_t *nb, ipv6_hdr_t **hdr_out);
int ipv6_rx(netbuf_t *nb);
int ipv6_tx(netbuf_t *nb, const ipv6_addr_t *dst, uint8_t next_header);
int ipv6_build_hdr(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst,
                   uint8_t next_header, uint16_t payload_len, uint8_t hop_limit);

/* Extension header traversal */
int ipv6_skip_ext_headers(const uint8_t *buf, size_t len, size_t *offset_out,
                          uint8_t *next_header_out);

/* Pseudo-header checksum contribution (partial) */
uint32_t ipv6_pseudo_csum_partial(const ipv6_addr_t *src, const ipv6_addr_t *dst,
                                  uint8_t next_header, uint32_t l4_len, uint32_t sum);

/* Isolated IPv6 UDP checksum verification. Returns 0 if valid. */
int ipv6_udp_verify_checksum(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst);

/* Compatibility aliases */
#define ipv6_addr_equals(a, b) ipv6_addr_equal((a), (b))
#define ipv6_addr_cmp(a, b) ipv6_addr_compare((a), (b))

/* Explicit status/error values for the bounded IPv6 transport and routing path.
 * Existing IPv6 helpers return -1 for malformed input, which equals IPV6_ERR_INVALID. */
typedef enum {
    IPV6_OK = 0,
    IPV6_ERR_INVALID = -1,
    IPV6_ERR_NOSPACE = -2,
    IPV6_ERR_NOTFOUND = -3,
    IPV6_ERR_NOROUTE = -4,
    IPV6_ERR_SCOPE = -5,
    IPV6_ERR_MTU = -6,
    IPV6_ERR_NEIGHBOR = -7,
    IPV6_ERR_CHECKSUM = -8,
    IPV6_ERR_TRUNCATED = -9,
    IPV6_ERR_TOO_LARGE = -10,
    IPV6_ERR_QUEUE_FULL = -11,
    IPV6_ERR_AGAIN = -12,
    IPV6_ERR_ADDR = -13,
    IPV6_ERR_IFACE = -14,
    IPV6_ERR_LIMIT = -15,
    IPV6_ERR_EXPIRED = -16,
    IPV6_ERR_INUSE = -17
} ipv6_status_t;

#endif /* NETSTACK_IPV6_H */
