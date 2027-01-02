/* SPDX-License-Identifier: MIT */
#ifndef FW_TEST_UTIL_H
#define FW_TEST_UTIL_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

static inline void fw_put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFF);
}

static inline void fw_put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v & 0xFF);
}

static inline size_t fw_eth_hdr(uint8_t *f, uint16_t ethertype, uint16_t vlan) {
    for (int i = 0; i < 6; i++) f[i] = (uint8_t)(0x10 + i);
    for (int i = 0; i < 6; i++) f[6 + i] = (uint8_t)(0x20 + i);
    size_t off = 12;
    if (vlan != 0) {
        f[off++] = 0x81;
        f[off++] = 0x00;
        fw_put16(f + off, vlan & 0x0FFFu);
        off += 2;
    }
    fw_put16(f + off, ethertype);
    off += 2;
    return off;
}

static inline size_t fw_build_ipv4(uint8_t *f, size_t cap, uint16_t vlan,
                                   const uint8_t src[4], const uint8_t dst[4],
                                   uint8_t proto, uint16_t frag_field,
                                   const uint8_t *l4, size_t l4_len) {
    size_t off = fw_eth_hdr(f, 0x0800, vlan);
    if (off + 20 + l4_len > cap) return 0;
    uint8_t *h = f + off;
    h[0] = 0x45;
    h[1] = 0;
    fw_put16(h + 2, (uint16_t)(20 + l4_len));
    fw_put16(h + 4, 0x1234);
    fw_put16(h + 6, frag_field);
    h[8] = 64;
    h[9] = proto;
    fw_put16(h + 10, 0);
    memcpy(h + 12, src, 4);
    memcpy(h + 16, dst, 4);
    if (l4_len) memcpy(f + off + 20, l4, l4_len);
    return off + 20 + l4_len;
}

static inline size_t fw_build_ipv4_udp(uint8_t *f, size_t cap, uint16_t vlan,
                                       const uint8_t src[4], const uint8_t dst[4],
                                       uint16_t sport, uint16_t dport,
                                       const uint8_t *payload, size_t plen) {
    uint8_t l4[128];
    if (8 + plen > sizeof(l4)) return 0;
    fw_put16(l4, sport);
    fw_put16(l4 + 2, dport);
    fw_put16(l4 + 4, (uint16_t)(8 + plen));
    fw_put16(l4 + 6, 0);
    if (plen) memcpy(l4 + 8, payload, plen);
    return fw_build_ipv4(f, cap, vlan, src, dst, 17, 0, l4, 8 + plen);
}

static inline size_t fw_build_ipv4_tcp(uint8_t *f, size_t cap, uint16_t vlan,
                                       const uint8_t src[4], const uint8_t dst[4],
                                       uint16_t sport, uint16_t dport,
                                       uint8_t flags, uint32_t seq, uint32_t ack) {
    uint8_t l4[20];
    memset(l4, 0, sizeof(l4));
    fw_put16(l4, sport);
    fw_put16(l4 + 2, dport);
    fw_put32(l4 + 4, seq);
    fw_put32(l4 + 8, ack);
    l4[12] = 0x50;
    l4[13] = flags;
    fw_put16(l4 + 14, 65535);
    return fw_build_ipv4(f, cap, vlan, src, dst, 6, 0, l4, sizeof(l4));
}

static inline size_t fw_build_ipv4_icmp(uint8_t *f, size_t cap, uint16_t vlan,
                                        const uint8_t src[4], const uint8_t dst[4],
                                        uint8_t type, uint8_t code) {
    uint8_t l4[8] = {0};
    l4[0] = type;
    l4[1] = code;
    return fw_build_ipv4(f, cap, vlan, src, dst, 1, 0, l4, sizeof(l4));
}

static inline size_t fw_build_ipv6_hdr(uint8_t *f, size_t cap, uint16_t vlan,
                                       const uint8_t src[16], const uint8_t dst[16],
                                       uint8_t next_header, size_t payload_len) {
    size_t off = fw_eth_hdr(f, 0x86DD, vlan);
    if (off + 40 + payload_len > cap) return 0;
    uint8_t *h = f + off;
    memset(h, 0, 40);
    h[0] = 0x60;
    fw_put16(h + 4, (uint16_t)payload_len);
    h[6] = next_header;
    h[7] = 64;
    memcpy(h + 8, src, 16);
    memcpy(h + 24, dst, 16);
    return off + 40;
}

static inline size_t fw_build_ipv6_udp(uint8_t *f, size_t cap, uint16_t vlan,
                                       const uint8_t src[16], const uint8_t dst[16],
                                       uint16_t sport, uint16_t dport) {
    size_t l4len = 16;
    size_t off = fw_build_ipv6_hdr(f, cap, vlan, src, dst, 17, l4len);
    if (!off) return 0;
    uint8_t *l4 = f + off;
    fw_put16(l4, sport);
    fw_put16(l4 + 2, dport);
    fw_put16(l4 + 4, (uint16_t)l4len);
    fw_put16(l4 + 6, 0);
    memset(l4 + 8, 0x55, 8);
    return off + l4len;
}

static inline size_t fw_build_ipv6_tcp(uint8_t *f, size_t cap, uint16_t vlan,
                                       const uint8_t src[16], const uint8_t dst[16],
                                       uint16_t sport, uint16_t dport,
                                       uint8_t flags, uint32_t seq, uint32_t ack) {
    size_t off = fw_build_ipv6_hdr(f, cap, vlan, src, dst, 6, 20);
    if (!off) return 0;
    uint8_t *l4 = f + off;
    memset(l4, 0, 20);
    fw_put16(l4, sport);
    fw_put16(l4 + 2, dport);
    fw_put32(l4 + 4, seq);
    fw_put32(l4 + 8, ack);
    l4[12] = 0x50;
    l4[13] = flags;
    fw_put16(l4 + 14, 65535);
    return off + 20;
}

static inline size_t fw_build_ipv6_icmpv6(uint8_t *f, size_t cap, uint16_t vlan,
                                          const uint8_t src[16], const uint8_t dst[16],
                                          uint8_t type, uint8_t code) {
    size_t off = fw_build_ipv6_hdr(f, cap, vlan, src, dst, 58, 8);
    if (!off) return 0;
    uint8_t *l4 = f + off;
    memset(l4, 0, 8);
    l4[0] = type;
    l4[1] = code;
    return off + 8;
}

/* IPv6 packet with a chain of extension headers before the transport.
 * ext_types has ext_count entries; skips one 8-byte header per ext type
 * (routing/dest/hop). Fragment handling is built separately. */
static inline size_t fw_build_ipv6_ext_udp(uint8_t *f, size_t cap, uint16_t vlan,
                                           const uint8_t src[16], const uint8_t dst[16],
                                           const uint8_t *exts, size_t ext_count,
                                           uint16_t sport, uint16_t dport) {
    size_t l4len = 16;
    size_t ext_bytes = ext_count * 8;
    size_t off = fw_build_ipv6_hdr(f, cap, vlan, src, dst,
                                   ext_count ? exts[0] : 17,
                                   ext_bytes + l4len);
    if (!off) return 0;
    for (size_t i = 0; i < ext_count; i++) {
        uint8_t *e = f + off + i * 8;
        memset(e, 0, 8);
        e[0] = (i + 1 < ext_count) ? exts[i + 1] : 17;
        e[1] = 0; /* 8 bytes */
    }
    uint8_t *l4 = f + off + ext_bytes;
    fw_put16(l4, sport);
    fw_put16(l4 + 2, dport);
    fw_put16(l4 + 4, (uint16_t)l4len);
    fw_put16(l4 + 6, 0);
    memset(l4 + 8, 0x55, 8);
    return off + ext_bytes + l4len;
}

static inline size_t fw_build_ipv6_fragment_udp(uint8_t *f, size_t cap, uint16_t vlan,
                                                const uint8_t src[16], const uint8_t dst[16],
                                                uint16_t frag_off, int more_frag,
                                                uint16_t sport, uint16_t dport) {
    size_t l4len = 16;
    size_t off = fw_build_ipv6_hdr(f, cap, vlan, src, dst, 44, 8 + l4len);
    if (!off) return 0;
    uint8_t *fh = f + off;
    memset(fh, 0, 8);
    fh[0] = 17;
    uint16_t field = (uint16_t)(frag_off & 0xFFF8u);
    if (more_frag) field |= 1u;
    fw_put16(fh + 2, field);
    uint8_t *l4 = f + off + 8;
    fw_put16(l4, sport);
    fw_put16(l4 + 2, dport);
    fw_put16(l4 + 4, (uint16_t)l4len);
    fw_put16(l4 + 6, 0);
    memset(l4 + 8, 0x55, 8);
    return off + 8 + l4len;
}

#endif /* FW_TEST_UTIL_H */
