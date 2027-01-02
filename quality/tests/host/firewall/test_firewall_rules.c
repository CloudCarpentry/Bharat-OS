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

static void test_default_deny(void) {
    bh_firewall_t *fw = bh_firewall_create(NULL);
    assert(fw);
    assert(bh_firewall_rule_count(fw) == 0);
    uint8_t f[256];
    size_t len = fw_build_ipv4_udp(f, sizeof(f), 0, S4, D4, 1000, 53, NULL, 0);
    bh_fw_result_t res;
    assert(bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_FORWARD, 100, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP);
    assert(res.default_policy && !res.matched_rule);
    assert(res.rule_index == UINT32_MAX);

    assert(bh_firewall_set_default_policy(fw, BH_FW_ACTION_ACCEPT) == BH_FW_OK);
    assert(bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_FORWARD, 100, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_ACCEPT);
    assert(res.default_policy);
    assert(bh_firewall_set_default_policy(fw, BH_FW_ACTION_DROP) == BH_FW_OK);
    assert(bh_firewall_set_default_policy(fw, (bh_fw_action_t)7) == BH_FW_ERR_INVALID);

    /* Explicit config zero-initialized is still default-deny. */
    bh_fw_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.enable_conntrack = false;
    bh_firewall_t *fw2 = bh_firewall_create(&cfg);
    assert(fw2);
    assert(bh_firewall_process_frame(fw2, f, len, 1, BH_FW_DIR_FORWARD, 100, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP);

    bh_firewall_destroy(fw2);
    bh_firewall_destroy(fw);
    printf("PASS: default deny and explicit default policy\n");
}

static void test_priority_order_and_counters(void) {
    bh_firewall_t *fw = bh_firewall_create(NULL);
    assert(fw);
    bh_fw_rule_t rules[3];
    memset(rules, 0, sizeof(rules));
    /* Rule loaded first has lower priority number, so it wins. */
    rules[0].priority = 20;
    rules[0].action = BH_FW_ACTION_ACCEPT;
    rules[0].direction = BH_FW_DIR_FORWARD;
    rules[1].priority = 10;
    rules[1].action = BH_FW_ACTION_DROP;
    rules[1].direction = BH_FW_DIR_FORWARD;
    rules[1].match_proto = true;
    rules[1].protocol = BH_FIREWALL_PROTO_UDP;
    rules[1].match_dport = true;
    rules[1].dport_min = 53;
    rules[1].dport_max = 53;
    rules[2].priority = 15;
    rules[2].action = BH_FW_ACTION_DROP;
    rules[2].direction = BH_FW_DIR_FORWARD;
    rules[2].match_proto = true;
    rules[2].protocol = BH_FIREWALL_PROTO_ICMP;
    assert(bh_firewall_load_rules(fw, rules, 3) == BH_FW_OK);
    assert(bh_firewall_rule_count(fw) == 3);

    uint8_t f[256];
    size_t len = fw_build_ipv4_udp(f, sizeof(f), 0, S4, D4, 1000, 53, NULL, 0);
    bh_fw_result_t res;
    assert(bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_FORWARD, 10, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP);
    assert(res.matched_rule && res.rule_index == 0 && res.rule_priority == 10);

    len = fw_build_ipv4_udp(f, sizeof(f), 0, S4, D4, 1000, 80, NULL, 0);
    assert(bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_FORWARD, 10, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_ACCEPT);
    assert(res.matched_rule && res.rule_priority == 20 && res.rule_index == 2);

    len = fw_build_ipv4_icmp(f, sizeof(f), 0, S4, D4, 8, 0);
    assert(bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_FORWARD, 10, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP);
    assert(res.rule_priority == 15 && res.rule_index == 1);

    /* Wrong direction falls to default policy. */
    len = fw_build_ipv4_udp(f, sizeof(f), 0, S4, D4, 1000, 80, NULL, 0);
    assert(bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_INBOUND, 10, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP && res.default_policy && !res.matched_rule);

    bh_fw_rule_stats_t rs;
    assert(bh_firewall_get_rule_stats(fw, 0, &rs) == BH_FW_OK);
    assert(rs.packets == 1 && rs.bytes == len);
    assert(bh_firewall_get_rule_stats(fw, 2, &rs) == BH_FW_OK);
    assert(rs.packets == 1);
    assert(bh_firewall_get_rule_stats(fw, 3, &rs) == BH_FW_ERR_NOT_FOUND);

    bh_fw_stats_t st;
    bh_firewall_get_stats(fw, &st);
    assert(st.packets == 4 && st.dropped == 3 && st.accepted == 1);
    assert(st.default_policy_hits == 1);
    bh_firewall_destroy(fw);
    printf("PASS: priority ordering, deterministic match and counters\n");
}

static void test_filters(void) {
    bh_firewall_t *fw = bh_firewall_create(NULL);
    assert(fw);
    bh_fw_rule_t r[8];
    memset(r, 0, sizeof(r));

    /* 0: IPv4 src prefix /16, dst /24, tcp dport 80..90, iface 3, vlan 10, forward */
    r[0].priority = 1;
    r[0].action = BH_FW_ACTION_ACCEPT;
    r[0].direction = BH_FW_DIR_FORWARD;
    r[0].match_iface = true;
    r[0].iface_id = 3;
    r[0].match_vlan = true;
    r[0].vlan_id = 10;
    r[0].family = BH_FW_FAMILY_IPV4;
    r[0].match_src = true;
    r[0].src[0] = 10; r[0].src[1] = 10;
    r[0].src_prefix_len = 16;
    r[0].match_dst = true;
    memcpy(r[0].dst, D4, 4);
    r[0].dst_prefix_len = 24;
    r[0].match_proto = true;
    r[0].protocol = BH_FIREWALL_PROTO_TCP;
    r[0].match_dport = true;
    r[0].dport_min = 80;
    r[0].dport_max = 90;

    /* 1: IPv6 udp sport 5000..6000 icmp not; vlan untagged */
    r[1].priority = 2;
    r[1].action = BH_FW_ACTION_ACCEPT;
    r[1].direction = BH_FW_DIR_FORWARD;
    r[1].match_vlan = true;
    r[1].vlan_id = 0;
    r[1].family = BH_FW_FAMILY_IPV6;
    r[1].match_src = true;
    memcpy(r[1].src, S6, 16);
    r[1].src_prefix_len = 64;
    r[1].match_proto = true;
    r[1].protocol = BH_FIREWALL_PROTO_UDP;
    r[1].match_sport = true;
    r[1].sport_min = 5000;
    r[1].sport_max = 6000;

    /* 2: ICMP echo request, length range */
    r[2].priority = 3;
    r[2].action = BH_FW_ACTION_ACCEPT;
    r[2].direction = BH_FW_DIR_FORWARD;
    r[2].match_proto = true;
    r[2].protocol = BH_FIREWALL_PROTO_ICMP;
    r[2].match_icmp_type = true;
    r[2].icmp_type = 8;
    r[2].match_length = true;
    r[2].length_min = 50;
    r[2].length_max = 200;

    /* 3: fragment-only drop for UDP */
    r[3].priority = 4;
    r[3].action = BH_FW_ACTION_DROP;
    r[3].direction = BH_FW_DIR_FORWARD;
    r[3].match_proto = true;
    r[3].protocol = BH_FIREWALL_PROTO_UDP;
    r[3].fragment_mode = BH_FW_FRAG_FRAGMENT;

    assert(bh_firewall_load_rules(fw, r, 4) == BH_FW_OK);

    uint8_t f[256];
    bh_fw_result_t res;
    size_t len = fw_build_ipv4_tcp(f, sizeof(f), 10, S4, D4, 40000, 85, BH_FW_TCP_SYN, 1, 0);
    assert(bh_firewall_process_frame(fw, f, len, 3, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_ACCEPT && res.rule_index == 0);

    /* Wrong interface, wrong VLAN, wrong prefix, wrong port range. */
    assert(bh_firewall_process_frame(fw, f, len, 4, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP && res.default_policy);
    len = fw_build_ipv4_tcp(f, sizeof(f), 11, S4, D4, 40000, 85, BH_FW_TCP_SYN, 1, 0);
    assert(bh_firewall_process_frame(fw, f, len, 3, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP);
    uint8_t other_src[4] = {10, 11, 0, 1};
    len = fw_build_ipv4_tcp(f, sizeof(f), 10, other_src, D4, 40000, 85, BH_FW_TCP_SYN, 1, 0);
    assert(bh_firewall_process_frame(fw, f, len, 3, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP);
    len = fw_build_ipv4_tcp(f, sizeof(f), 10, S4, D4, 40000, 91, BH_FW_TCP_SYN, 1, 0);
    assert(bh_firewall_process_frame(fw, f, len, 3, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP);

    /* IPv4 TCP rule must not match IPv6 TCP. */
    len = fw_build_ipv6_tcp(f, sizeof(f), 10, S6, D6, 40000, 85, BH_FW_TCP_SYN, 1, 0);
    assert(bh_firewall_process_frame(fw, f, len, 3, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP && res.default_policy);

    /* IPv6 rule matches untagged UDP sport range, not IPv4 UDP. */
    len = fw_build_ipv6_udp(f, sizeof(f), 0, S6, D6, 5500, 443);
    assert(bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_ACCEPT && res.rule_index == 1);
    len = fw_build_ipv6_udp(f, sizeof(f), 5, S6, D6, 5500, 443);
    assert(bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP);
    len = fw_build_ipv4_udp(f, sizeof(f), 0, S4, D4, 5500, 443, NULL, 0);
    assert(bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP);

    /* ICMP type and length. */
    len = fw_build_ipv4_icmp(f, sizeof(f), 0, S4, D4, 8, 0);
    uint8_t pad[40] = {0};
    uint8_t big[256];
    size_t blen = fw_build_ipv4(big, sizeof(big), 0, S4, D4, 1, 0, NULL, 0);
    /* rebuild with payload so frame length is in range */
    size_t off = blen - 20;
    (void)off;
    uint8_t icmp[40] = {8, 0};
    blen = fw_build_ipv4(big, sizeof(big), 0, S4, D4, 1, 0, icmp, sizeof(icmp));
    assert(bh_firewall_process_frame(fw, big, blen, 1, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_ACCEPT && res.rule_index == 2);
    /* Too short for rule 2, falls to default drop. */
    assert(bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP);
    (void)pad;

    /* Non-first fragment: no ports, so port rules do not match; fragment drop rule does. */
    uint8_t l4[16] = {0};
    fw_put16(l4, 1000);
    fw_put16(l4 + 2, 85);
    len = fw_build_ipv4(f, sizeof(f), 10, S4, D4, 17, (uint16_t)0x2001u, l4, sizeof(l4));
    assert(bh_firewall_process_frame(fw, f, len, 3, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP && res.rule_index == 3);

    /* First fragment with full UDP header: port rule has family IPv4/proto TCP, no match.
       Rule 3 matches any UDP fragment. */
    len = fw_build_ipv4(f, sizeof(f), 10, S4, D4, 17, (uint16_t)0x2000u, l4, sizeof(l4));
    assert(bh_firewall_process_frame(fw, f, len, 3, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP && res.rule_index == 3);

    bh_firewall_destroy(fw);
    printf("PASS: address prefixes, ports, icmp, vlan, iface, direction, length, fragments\n");
}

static void test_validation_atomic_replacement(void) {
    bh_firewall_t *fw = bh_firewall_create(NULL);
    assert(fw);
    bh_fw_rule_t good;
    memset(&good, 0, sizeof(good));
    good.priority = 5;
    good.action = BH_FW_ACTION_ACCEPT;
    good.direction = BH_FW_DIR_ANY;
    good.family = BH_FW_FAMILY_IPV4;
    good.match_src = true;
    good.src[0] = 10;
    good.src_prefix_len = 8;
    assert(bh_firewall_validate_rule(&good) == BH_FW_OK);
    assert(bh_firewall_load_rules(fw, &good, 1) == BH_FW_OK);
    uint32_t gen = 0;
    bh_fw_stats_t st;
    bh_firewall_get_stats(fw, &st);
    gen = st.rule_generation;

    /* Invalid rules are rejected individually. */
    bh_fw_rule_t bad = good;
    bad.src_prefix_len = 33;
    assert(bh_firewall_validate_rule(&bad) == BH_FW_ERR_RULE);
    bad = good;
    bad.family = BH_FW_FAMILY_ANY;
    assert(bh_firewall_validate_rule(&bad) == BH_FW_ERR_RULE);
    bad = good;
    bad.match_sport = true; bad.sport_min = 10; bad.sport_max = 5;
    assert(bh_firewall_validate_rule(&bad) == BH_FW_ERR_RULE);
    bad = good;
    bad.match_dport = true; bad.dport_min = 10; bad.dport_max = 5;
    assert(bh_firewall_validate_rule(&bad) == BH_FW_ERR_RULE);
    bad = good;
    bad.match_proto = true; bad.protocol = BH_FIREWALL_PROTO_TCP;
    bad.match_icmp_type = true;
    assert(bh_firewall_validate_rule(&bad) == BH_FW_ERR_RULE);
    bad = good;
    bad.match_icmp_type = true;
    assert(bh_firewall_validate_rule(&bad) == BH_FW_ERR_RULE);
    bad = good;
    bad.match_length = true; bad.length_min = 100; bad.length_max = 10;
    assert(bh_firewall_validate_rule(&bad) == BH_FW_ERR_RULE);
    bad = good;
    bad.match_vlan = true; bad.vlan_id = 4095;
    assert(bh_firewall_validate_rule(&bad) == BH_FW_ERR_RULE);
    bad = good;
    bad.action = (bh_fw_action_t)9;
    assert(bh_firewall_validate_rule(&bad) == BH_FW_ERR_RULE);
    bad = good;
    bad.direction = (bh_fw_direction_t)9;
    assert(bh_firewall_validate_rule(&bad) == BH_FW_ERR_RULE);
    bad = good;
    bad.fragment_mode = (bh_fw_fragment_mode_t)9;
    assert(bh_firewall_validate_rule(&bad) == BH_FW_ERR_RULE);
    assert(bh_firewall_validate_rule(NULL) == BH_FW_ERR_INVALID);

    /* Batch with one invalid rule is rejected and leaves old table intact. */
    bh_fw_rule_t batch[2] = { good, good };
    batch[1].src_prefix_len = 99;
    assert(bh_firewall_load_rules(fw, batch, 2) == BH_FW_ERR_RULE);
    assert(bh_firewall_rule_count(fw) == 1);
    bh_firewall_get_stats(fw, &st);
    assert(st.rule_generation == gen);

    uint8_t f[256];
    uint8_t src[4] = {10, 1, 2, 3};
    size_t len = fw_build_ipv4_udp(f, sizeof(f), 0, src, D4, 1, 2, NULL, 0);
    bh_fw_result_t res;
    assert(bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_ACCEPT && res.rule_priority == 5);

    /* Valid replacement is atomic and increments generation. */
    bh_fw_rule_t replacement[2];
    memset(replacement, 0, sizeof(replacement));
    replacement[0].priority = 1;
    replacement[0].action = BH_FW_ACTION_DROP;
    replacement[0].direction = BH_FW_DIR_FORWARD;
    replacement[1].priority = 2;
    replacement[1].action = BH_FW_ACTION_ACCEPT;
    replacement[1].direction = BH_FW_DIR_FORWARD;
    assert(bh_firewall_load_rules(fw, replacement, 2) == BH_FW_OK);
    bh_firewall_get_stats(fw, &st);
    assert(st.rule_count == 2 && st.rule_generation == gen + 1);
    assert(bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP && res.rule_index == 0);

    /* null rules / zero count clears table. */
    assert(bh_firewall_load_rules(fw, NULL, 1) == BH_FW_ERR_INVALID);
    assert(bh_firewall_load_rules(fw, NULL, 0) == BH_FW_OK);
    assert(bh_firewall_rule_count(fw) == 0);
    assert(bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.default_policy && res.action == BH_FW_ACTION_DROP);

    bh_firewall_destroy(fw);
    printf("PASS: rule validation and atomic replacement\n");
}

static void test_rule_exhaustion(void) {
    bh_fw_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.max_rules = 2;
    cfg.enable_conntrack = false;
    bh_firewall_t *fw = bh_firewall_create(&cfg);
    assert(fw);
    bh_fw_rule_t r[3];
    memset(r, 0, sizeof(r));
    for (int i = 0; i < 3; i++) {
        r[i].priority = (uint32_t)i;
        r[i].action = BH_FW_ACTION_ACCEPT;
    }
    assert(bh_firewall_load_rules(fw, r, 3) == BH_FW_ERR_LIMIT);
    assert(bh_firewall_rule_count(fw) == 0);
    assert(bh_firewall_load_rules(fw, r, 2) == BH_FW_OK);
    assert(bh_firewall_rule_count(fw) == 2);
    assert(bh_firewall_load_rules(fw, r, 3) == BH_FW_ERR_LIMIT);
    assert(bh_firewall_rule_count(fw) == 2);

    /* Hard configuration limits fail closed. */
    cfg.max_rules = BH_FIREWALL_HARD_MAX_RULES + 1;
    assert(bh_firewall_create(&cfg) == NULL);
    cfg.max_rules = 4;
    cfg.max_flows = BH_FIREWALL_HARD_MAX_FLOWS + 1;
    assert(bh_firewall_create(&cfg) == NULL);
    bh_firewall_destroy(fw);
    printf("PASS: rule table exhaustion fails safely\n");
}

static void test_malformed_fails_closed(void) {
    bh_firewall_t *fw = bh_firewall_create(NULL);
    assert(fw);
    assert(bh_firewall_set_default_policy(fw, BH_FW_ACTION_ACCEPT) == BH_FW_OK);
    bh_fw_rule_t r;
    memset(&r, 0, sizeof(r));
    r.action = BH_FW_ACTION_DROP;
    r.family = BH_FW_FAMILY_IPV4;
    r.match_proto = true;
    r.protocol = BH_FIREWALL_PROTO_TCP;
    assert(bh_firewall_load_rules(fw, &r, 1) == BH_FW_OK);

    uint8_t small[10] = {0xAA};
    bh_fw_result_t res;
    assert(bh_firewall_process_frame(fw, small, sizeof(small), 1, BH_FW_DIR_INBOUND, 5, &res)
           == BH_FW_ERR_MALFORMED);
    assert(res.action == BH_FW_ACTION_DROP && res.malformed);
    bh_fw_stats_t st;
    bh_firewall_get_stats(fw, &st);
    assert(st.malformed == 1 && st.dropped == 1 && st.accepted == 0);

    /* Truncated IPv4 payload hides no bypass even with default accept. */
    uint8_t f[256];
    size_t len = fw_build_ipv4_udp(f, sizeof(f), 0, S4, D4, 1, 2, NULL, 0);
    fw_put16(f + 16, 500);
    assert(bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_FORWARD, 5, &res)
           == BH_FW_ERR_MALFORMED);
    assert(res.action == BH_FW_ACTION_DROP && res.malformed);

    /* Unsupported IPv6 extension header fails closed. */
    len = fw_build_ipv6_hdr(f, sizeof(f), 0, S6, D6, 50, 8);
    assert(len > 0);
    memset(f + len, 0, 8);
    len += 8;
    assert(bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_FORWARD, 5, &res)
           == BH_FW_ERR_UNSUPPORTED);
    assert(res.action == BH_FW_ACTION_DROP && res.unsupported);

    /* packet_buf_t path. */
    packet_buf_t pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.data = NULL;
    pkt.data_len = 0;
    assert(bh_firewall_process_packet(fw, &pkt, 1, BH_FW_DIR_FORWARD, 5, &res)
           == BH_FW_ERR_MALFORMED);
    assert(res.action == BH_FW_ACTION_DROP && res.malformed);

    bh_firewall_destroy(fw);
    printf("PASS: malformed and unsupported packets fail closed\n");
}

typedef struct {
    int begin_calls;
    int add_calls;
    int commit_calls;
    int flush_calls;
    int fail_at;
    uint32_t last_gen;
} offload_state_t;

static int off_begin(void *ctx, uint32_t generation, uint32_t count) {
    offload_state_t *s = ctx;
    s->begin_calls++;
    s->last_gen = generation;
    if (s->fail_at == 0) return -1;
    (void)count;
    return 0;
}
static int off_add(void *ctx, const bh_fw_rule_t *rule, uint32_t idx) {
    offload_state_t *s = ctx;
    (void)rule; (void)idx;
    s->add_calls++;
    if (s->fail_at == 1) return -1;
    return 0;
}
static void off_commit(void *ctx, uint32_t gen) {
    offload_state_t *s = ctx;
    (void)gen;
    s->commit_calls++;
}
static void off_flush(void *ctx) {
    offload_state_t *s = ctx;
    s->flush_calls++;
}

static void test_offload_hook(void) {
    bh_firewall_t *fw = bh_firewall_create(NULL);
    assert(fw);
    offload_state_t st;
    memset(&st, 0, sizeof(st));
    st.fail_at = -1;
    bh_fw_offload_ops_t ops = { &st, off_begin, off_add, off_commit, off_flush };
    assert(bh_firewall_set_offload(fw, &ops) == BH_FW_OK);
    bh_fw_rule_t rules[2];
    memset(rules, 0, sizeof(rules));
    rules[0].priority = 2; rules[0].action = BH_FW_ACTION_DROP;
    rules[1].priority = 1; rules[1].action = BH_FW_ACTION_ACCEPT;
    assert(bh_firewall_load_rules(fw, rules, 2) == BH_FW_OK);
    assert(st.begin_calls == 1 && st.add_calls == 2 && st.commit_calls == 1);
    assert(st.last_gen == 1);
    bh_fw_stats_t fst;
    bh_firewall_get_stats(fw, &fst);
    assert(fst.offload_errors == 0);

    /* Failed offload does not widen policy; software table remains active. */
    st.fail_at = 1;
    bh_fw_rule_t drop;
    memset(&drop, 0, sizeof(drop));
    drop.priority = 1;
    drop.action = BH_FW_ACTION_DROP;
    assert(bh_firewall_load_rules(fw, &drop, 1) == BH_FW_OK);
    bh_firewall_get_stats(fw, &fst);
    assert(fst.offload_errors == 1 && fst.rule_count == 1);
    uint8_t f[256];
    size_t len = fw_build_ipv4_udp(f, sizeof(f), 0, S4, D4, 1, 2, NULL, 0);
    bh_fw_result_t res;
    assert(bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_FORWARD, 1, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP);
    assert (bh_firewall_set_offload(fw, NULL) == BH_FW_OK);
    bh_firewall_destroy(fw);
    printf("PASS: hardware offload extension hook\n");
}

int main(void) {
    test_default_deny();
    test_priority_order_and_counters();
    test_filters();
    test_validation_atomic_replacement();
    test_rule_exhaustion();
    test_malformed_fails_closed();
    test_offload_hook();
    printf("PASS: test_firewall_rules (all)\n");
    return 0;
}
