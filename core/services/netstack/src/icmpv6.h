#ifndef NETSTACK_ICMPV6_H
#define NETSTACK_ICMPV6_H

#include <stdint.h>
#include <stddef.h>
#include "netbuf.h"
#include "ipv6.h"

#define ICMPV6_ECHO_REQUEST 128
#define ICMPV6_ECHO_REPLY   129
#define ICMPV6_DEST_UNREACH 1
#define ICMPV6_PACKET_TOO_BIG 2
#define ICMPV6_TIME_EXCEEDED 3
#define ICMPV6_PARAM_PROBLEM 4

/* destination unreachable codes */
#define ICMPV6_UNREACH_NOROUTE 0
#define ICMPV6_UNREACH_ADMIN 1
#define ICMPV6_UNREACH_BEYOND_SCOPE 2
#define ICMPV6_UNREACH_ADDR 3
#define ICMPV6_UNREACH_PORT 4

#define ICMPV6_TIME_EXCEEDED_HOP 0
#define ICMPV6_TIME_EXCEEDED_FRAG 1

#define ICMPV6_PARAM_PROBLEM_HEADER 0
#define ICMPV6_PARAM_PROBLEM_NH 1
#define ICMPV6_PARAM_PROBLEM_OPTION 2

#pragma pack(push, 1)
typedef struct {
    uint8_t type;
    uint8_t code;
    uint16_t checksum;
    union {
        struct { uint16_t id; uint16_t sequence; } echo;
        uint32_t mtu;
        uint32_t pointer;
        uint32_t reserved;
    } un;
} icmpv6_hdr_t;
#pragma pack(pop)

int icmpv6_rx(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst);
int icmpv6_send_echo_reply(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst,
                           uint16_t id, uint16_t seq);
int icmpv6_send_dest_unreachable(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst,
                                 uint8_t code);
int icmpv6_send_packet_too_big(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst,
                               uint32_t mtu);
int icmpv6_send_time_exceeded(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst,
                              uint8_t code);
int icmpv6_send_parameter_problem(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst,
                                  uint32_t pointer);

int icmpv6_set_rate_limit(uint32_t limit);
uint32_t icmpv6_get_rate_limit(void);

#endif /* NETSTACK_ICMPV6_H */
