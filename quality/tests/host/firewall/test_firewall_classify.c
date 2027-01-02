/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "bh_firewall.h"
#include "fw_test_util.h"

static const uint8_t S4[4] = {10, 10, 0, 1};
static const uint8_t D4[4] = {10, 20, 0, 2};
static const uint8_t S6[16] = {0xfd, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
static const uint8_t D6[16] = {0xfd, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2};

static void test_ipv4_udp_vlan(void) {
    uint8_t f[256];
    const uint8_t payload[4] = {1, 2, 3, 4};
    size_t len = fw_build_ipv4_udp(f, sizeof(f), 10, S4, D4, 1234, 53, payload, 4);
    assert(len > 0);
    bh_fw_packet_t p;
    assert(bh_firewall_classify_frame(f, len, 7, BH_FW_DIR_FORWARD, &p) == BH_FW_OK);
    assert(p.family == BH_FW_FAMILY_IPV4);
    assert(p.iface_id == 7);
    assert(p.direction == BH_FW_DIR_FORWARD);
    assert(memcmp(p.src, S4, 4) == 0);
    assert(memcmp(p.dst, D4, 4) == 0);
    assert(p.protocol == BH_FIREWALL_PROTO_UDP);
    assert(p.sport == 1234 && p.dport == 53);
    assert(p.has_ports && !p.has_tcp && !p.has_icmp_type);
    assert(p.vlan_id == 10 && p.vlan_tagged);
    assert(p.length == len);
    assert(!p.is_fragment);
    printf("PASS: classify ipv4 udp vlan\n");
}

static void test_ipv4_tcp_icmp(void) {
    uint8_t f[256];
    size_t len = fw_build_ipv4_tcp(f, sizeof(f), 0, S4, D4, 40000, 443,
                                   BH_FW_TCP_SYN | BH_FW_TCP_ACK, 0x11223344u, 0x55667788u);
    assert(len > 0);
    bh_fw_packet_t p;
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_INBOUND, &p) == BH_FW_OK);
    assert(p.family == BH_FW_FAMILY_IPV4);
    assert(p.protocol == BH_FIREWALL_PROTO_TCP);
    assert(p.sport == 40000 && p.dport == 443);
    assert(p.has_ports && p.has_tcp);
    assert(p.tcp_seq == 0x11223344u && p.tcp_ack == 0x55667788u);
    assert(p.tcp_flags == (BH_FW_TCP_SYN | BH_FW_TCP_ACK));
    assert(p.vlan_id == 0 && !p.vlan_tagged);

    len = fw_build_ipv4_icmp(f, sizeof(f), 10, S4, D4, 8, 0);
    assert(len > 0);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_INBOUND, &p) == BH_FW_OK);
    assert(p.protocol == BH_FIREWALL_PROTO_ICMP);
    assert(p.icmp_type == 8 && p.icmp_code == 0);
    assert(p.has_icmp_type && !p.has_ports);
    printf("PASS: classify ipv4 tcp and icmp\n");
}

static void test_ipv6_udp_and_ext(void) {
    uint8_t f[256];
    size_t len = fw_build_ipv6_udp(f, sizeof(f), 20, S6, D6, 5000, 443);
    assert(len > 0);
    bh_fw_packet_t p;
    assert(bh_firewall_classify_frame(f, len, 2, BH_FW_DIR_FORWARD, &p) == BH_FW_OK);
    assert(p.family == BH_FW_FAMILY_IPV6);
    assert(memcmp(p.src, S6, 16) == 0);
    assert(memcmp(p.dst, D6, 16) == 0);
    assert(p.protocol == BH_FIREWALL_PROTO_UDP);
    assert(p.sport == 5000 && p.dport == 443);
    assert(p.vlan_id == 20 && p.vlan_tagged);
    assert(!p.is_fragment);

    uint8_t exts[2] = {0, 60}; /* hop-by-hop then destination options */
    len = fw_build_ipv6_ext_udp(f, sizeof(f), 20, S6, D6, exts, 2, 6000, 53);
    assert(len > 0);
    assert(bh_firewall_classify_frame(f, len, 2, BH_FW_DIR_FORWARD, &p) == BH_FW_OK);
    assert(p.family == BH_FW_FAMILY_IPV6);
    assert(p.protocol == BH_FIREWALL_PROTO_UDP);
    assert(p.sport == 6000 && p.dport == 53);

    len = fw_build_ipv6_icmpv6(f, sizeof(f), 0, S6, D6, 128, 0);
    assert(len > 0);
    assert(bh_firewall_classify_frame(f, len, 2, BH_FW_DIR_FORWARD, &p) == BH_FW_OK);
    assert(p.protocol == BH_FIREWALL_PROTO_ICMPV6);
    assert(p.icmp_type == 128 && p.has_icmp_type);
    printf("PASS: classify ipv6 udp, extension headers and icmpv6\n");
}

static void test_fragments(void) {
    uint8_t f[256];
    bh_fw_packet_t p;

    /* IPv4 non-first fragment: no ports extracted. */
    uint8_t l4[16] = {0};
    fw_put16(l4, 1111);
    fw_put16(l4 + 2, 2222);
    size_t len = fw_build_ipv4(f, sizeof(f), 0, S4, D4, 17, (uint16_t)0x2000u, l4, sizeof(l4));
    assert(len > 0);
    /* frag field 0x2000 = MF only, offset 0 -> first fragment */
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &p) == BH_FW_OK);
    assert(p.is_fragment && p.first_fragment && p.has_ports);
    assert(p.sport == 1111 && p.dport == 2222);

    /* Non-first IPv4 fragment: offset 8 bytes (field = 1) plus MF. */
    len = fw_build_ipv4(f, sizeof(f), 0, S4, D4, 17, (uint16_t)(0x2001u), l4, sizeof(l4));
    assert(len > 0);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &p) == BH_FW_OK);
    assert(p.is_fragment && !p.first_fragment && !p.has_ports);
    assert(p.protocol == BH_FIREWALL_PROTO_UDP);

    /* IPv6 first fragment with UDP header. */
    len = fw_build_ipv6_fragment_udp(f, sizeof(f), 0, S6, D6, 0, 1, 7000, 80);
    assert(len > 0);
    assert(bh_firewall_classify_frame(f, len, 2, BH_FW_DIR_FORWARD, &p) == BH_FW_OK);
    assert(p.is_fragment && p.first_fragment && p.has_ports);
    assert(p.sport == 7000 && p.dport == 80);

    /* IPv6 non-first fragment. */
    len = fw_build_ipv6_fragment_udp(f, sizeof(f), 0, S6, D6, 8, 0, 7000, 80);
    assert(len > 0);
    assert(bh_firewall_classify_frame(f, len, 2, BH_FW_DIR_FORWARD, &p) == BH_FW_OK);
    assert(p.is_fragment && !p.first_fragment && !p.has_ports);
    assert(p.protocol == BH_FIREWALL_PROTO_UDP);
    printf("PASS: classify fragments\n");
}

static void test_unsupported_and_malformed(void) {
    uint8_t f[256];
    bh_fw_packet_t p;

    /* IPv6 ESP (50) extension is rejected. */
    size_t len = fw_build_ipv6_hdr(f, sizeof(f), 0, S6, D6, 50, 16);
    assert(len > 0);
    memset(f + len, 0, 16);
    len += 16;
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &p) == BH_FW_ERR_UNSUPPORTED);
    assert(p.unsupported_ext);

    /* Too short Ethernet. */
    uint8_t small[10] = {0};
    assert(bh_firewall_classify_frame(small, sizeof(small), 1, BH_FW_DIR_INBOUND, &p) == BH_FW_ERR_MALFORMED);

    /* Nested VLAN tag. */
    len = fw_build_ipv4_udp(f, sizeof(f), 10, S4, D4, 1, 2, NULL, 0);
    assert(len > 0);
    fw_put16(f + 16, 0x8100);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_INBOUND, &p) == BH_FW_ERR_MALFORMED);

    /* Bad VLAN VID 0. */
    len = fw_build_ipv4_udp(f, sizeof(f), 10, S4, D4, 1, 2, NULL, 0);
    assert(len > 0);
    fw_put16(f + 14, 0);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_INBOUND, &p) == BH_FW_ERR_MALFORMED);

    /* IPv4 bad version. */
    len = fw_build_ipv4_udp(f, sizeof(f), 0, S4, D4, 1, 2, NULL, 0);
    assert(len > 0);
    f[14] = 0x65;
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_INBOUND, &p) == BH_FW_ERR_MALFORMED);

    /* IPv4 IHL too small. */
    len = fw_build_ipv4_udp(f, sizeof(f), 0, S4, D4, 1, 2, NULL, 0);
    assert(len > 0);
    f[14] = 0x44;
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_INBOUND, &p) == BH_FW_ERR_MALFORMED);

    /* IPv4 total length longer than frame. */
    len = fw_build_ipv4_udp(f, sizeof(f), 0, S4, D4, 1, 2, NULL, 0);
    assert(len > 0);
    fw_put16(f + 16, 1500);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_INBOUND, &p) == BH_FW_ERR_MALFORMED);

    /* IPv4 TCP truncated below 20 bytes. */
    uint8_t short_tcp[8] = {0};
    len = fw_build_ipv4(f, sizeof(f), 0, S4, D4, 6, 0, short_tcp, sizeof(short_tcp));
    assert(len > 0);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_INBOUND, &p) == BH_FW_ERR_MALFORMED);

    /* Truncated IPv6 header. */
    uint8_t short6[30] = {0};
    short6[12] = 0x86; short6[13] = 0xDD;
    short6[14] = 0x60;
    assert(bh_firewall_classify_frame(short6, sizeof(short6), 1, BH_FW_DIR_INBOUND, &p) == BH_FW_ERR_MALFORMED);

    /* IPv6 payload length beyond frame. */
    len = fw_build_ipv6_udp(f, sizeof(f), 0, S6, D6, 1, 2);
    assert(len > 0);
    fw_put16(f + 18, 1000);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_INBOUND, &p) == BH_FW_ERR_MALFORMED);

    /* Non-IP ethertype is unsupported. */
    size_t off = fw_eth_hdr(f, 0x0806, 0);
    memset(f + off, 0, 20);
    assert(bh_firewall_classify_frame(f, off + 20, 1, BH_FW_DIR_INBOUND, &p) == BH_FW_ERR_UNSUPPORTED);

    /* Null arguments. */
    assert(bh_firewall_classify_frame(NULL, 20, 1, BH_FW_DIR_INBOUND, &p) == BH_FW_ERR_INVALID);
    assert(bh_firewall_classify_frame(f, 20, 1, BH_FW_DIR_INBOUND, NULL) == BH_FW_ERR_INVALID);
    assert(bh_firewall_classify_frame(f, 20, 1, (bh_fw_direction_t)99, &p) == BH_FW_ERR_INVALID);
    printf("PASS: reject malformed and unsupported packets\n");
}

int main(void) {
    test_ipv4_udp_vlan();
    test_ipv4_tcp_icmp();
    test_ipv6_udp_and_ext();
    test_fragments();
    test_unsupported_and_malformed();
    printf("PASS: test_firewall_classify (all)\n");
    return 0;
}
