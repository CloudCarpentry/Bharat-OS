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

static bh_firewall_t *make_fw(uint32_t max_flows, uint32_t max_tcp, uint32_t max_udp,
                              uint64_t tcp_idle, uint64_t udp_idle) {
    bh_fw_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.max_rules = 16;
    cfg.max_flows = max_flows;
    cfg.max_tcp_flows = max_tcp;
    cfg.max_udp_flows = max_udp;
    cfg.tcp_idle_ms = tcp_idle;
    cfg.udp_idle_ms = udp_idle;
    cfg.enable_conntrack = true;
    cfg.default_policy = BH_FW_ACTION_ACCEPT;
    return bh_firewall_create(&cfg);
}

static void test_tcp_handshake_and_ack_rule(void) {
    bh_firewall_t *fw = make_fw(8, 8, 8, 1000, 1000);
    assert(fw);
    uint8_t f[256];
    bh_fw_result_t res;
    bh_fw_packet_t pkt;

    /* Forward SYN creates a flow in SYN_SEEN, not ESTABLISHED. */
    size_t len = fw_build_ipv4_tcp(f, sizeof(f), 0, S4, D4, 40000, 80, BH_FW_TCP_SYN, 5000, 0);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
    assert(bh_firewall_evaluate(fw, &pkt, 10, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_ACCEPT && res.flow_new && res.flow_generation != 0);
    uint64_t g1 = res.flow_generation;

    bh_fw_flow_info_t info;
    assert(bh_firewall_flow_lookup(fw, &pkt, 10, &info) == BH_FW_OK);
    assert(info.state == BH_FW_FLOW_STATE_SYN_SEEN);
    assert(info.generation == g1);
    assert(info.packets_forward == 1);

    /* Reverse SYN+ACK advances to SYN_ACK_SEEN. */
    len = fw_build_ipv4_tcp(f, sizeof(f), 0, D4, S4, 80, 40000, BH_FW_TCP_SYN | BH_FW_TCP_ACK, 2000, 5001);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
    assert(bh_firewall_evaluate(fw, &pkt, 20, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_ACCEPT && !res.flow_new && res.flow_generation == g1);
    assert(bh_firewall_flow_lookup(fw, &pkt, 20, &info) == BH_FW_OK);
    assert(info.state == BH_FW_FLOW_STATE_SYN_ACK_SEEN);
    assert(info.packets_reverse == 1);

    /* Forward ACK completes the handshake. */
    len = fw_build_ipv4_tcp(f, sizeof(f), 0, S4, D4, 40000, 80, BH_FW_TCP_ACK, 5001, 2001);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
    assert(bh_firewall_evaluate(fw, &pkt, 30, &res) == BH_FW_OK);
    assert(bh_firewall_flow_lookup(fw, &pkt, 30, &info) == BH_FW_OK);
    assert(info.state == BH_FW_FLOW_STATE_ESTABLISHED);

    /* A flow whose first packet is ACK alone must NOT be established. */
    len = fw_build_ipv4_tcp(f, sizeof(f), 0, S4, D4, 41000, 81, BH_FW_TCP_ACK, 5, 6);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
    assert(bh_firewall_evaluate(fw, &pkt, 40, &res) == BH_FW_OK);
    assert(res.flow_new && res.flow_generation != g1);
    assert(bh_firewall_flow_lookup(fw, &pkt, 40, &info) == BH_FW_OK);
    assert(info.state == BH_FW_FLOW_STATE_NEW);
    assert(info.state != BH_FW_FLOW_STATE_ESTABLISHED);

    /* ACK-only reverse packet does not establish either. */
    len = fw_build_ipv4_tcp(f, sizeof(f), 0, D4, S4, 81, 41000, BH_FW_TCP_ACK, 7, 6);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
    assert(bh_firewall_evaluate(fw, &pkt, 41, &res) == BH_FW_OK);
    assert(bh_firewall_flow_lookup(fw, &pkt, 41, &info) == BH_FW_OK);
    assert(info.state == BH_FW_FLOW_STATE_NEW);
    assert(info.packets_reverse == 1);

    bh_firewall_destroy(fw);
    printf("PASS: TCP handshake tracking and ACK-only rejection\n");
}

static void test_udp_reverse_and_expiry(void) {
    bh_firewall_t *fw = make_fw(8, 8, 8, 100, 50);
    assert(fw);
    uint8_t f[256];
    bh_fw_packet_t pkt;
    bh_fw_result_t res;

    size_t len = fw_build_ipv6_udp(f, sizeof(f), 0, S6, D6, 5000, 53);
    assert(bh_firewall_classify_frame(f, len, 2, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
    assert(bh_firewall_evaluate(fw, &pkt, 1000, &res) == BH_FW_OK);
    assert(res.flow_new && res.flow_generation != 0);
    uint64_t g1 = res.flow_generation;
    bh_fw_flow_info_t info;
    assert(bh_firewall_flow_lookup(fw, &pkt, 1000, &info) == BH_FW_OK);
    assert(info.state == BH_FW_FLOW_STATE_UDP);
    assert(info.family == BH_FW_FAMILY_IPV6);
    assert(info.protocol == BH_FIREWALL_PROTO_UDP);

    /* Reverse packet matches same flow and counts reverse. */
    len = fw_build_ipv6_udp(f, sizeof(f), 0, D6, S6, 53, 5000);
    assert(bh_firewall_classify_frame(f, len, 2, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
    assert(bh_firewall_evaluate(fw, &pkt, 1020, &res) == BH_FW_OK);
    assert(!res.flow_new && res.flow_generation == g1);
    assert(bh_firewall_flow_lookup(fw, &pkt, 1020, &info) == BH_FW_OK);
    assert(info.packets_forward == 1 && info.packets_reverse == 1);
    assert(info.last_ms == 1020);

    /* Not expired just before idle timeout (last=1020, timeout=50). */
    assert(bh_firewall_flow_age(fw, 1069) == 0);
    assert(bh_firewall_flow_count(fw) == 1);
    /* Expired at exactly idle timeout. */
    assert(bh_firewall_flow_age(fw, 1070) == 1);
    assert(bh_firewall_flow_count(fw) == 0);
    assert(bh_firewall_flow_lookup(fw, &pkt, 1070, &info) == BH_FW_ERR_NOT_FOUND);
    bh_fw_stats_t st;
    bh_firewall_get_stats(fw, &st);
    assert(st.flow_created == 1 && st.flow_expired == 1);

    /* New flow after expiry reuses slot with a new generation. */
    len = fw_build_ipv6_udp(f, sizeof(f), 0, S6, D6, 5000, 53);
    assert(bh_firewall_classify_frame(f, len, 2, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
    assert(bh_firewall_evaluate(fw, &pkt, 2000, &res) == BH_FW_OK);
    assert(res.flow_new && res.flow_generation != g1);

    /* TCP idle timeout uses tcp_idle_ms (100). */
    len = fw_build_ipv4_tcp(f, sizeof(f), 0, S4, D4, 1000, 80, BH_FW_TCP_SYN, 1, 0);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
    assert(bh_firewall_evaluate(fw, &pkt, 3000, &res) == BH_FW_OK);
    assert(res.flow_new);
    assert(bh_firewall_flow_age(fw, 3099) == 0);
    assert(bh_firewall_flow_age(fw, 3100) == 1);

    bh_firewall_destroy(fw);
    printf("PASS: UDP reverse association, idle expiry and generation\n");
}

static void test_quotas_and_exhaustion(void) {
    bh_firewall_t *fw = make_fw(3, 1, 2, 10000, 10000);
    assert(fw);
    uint8_t f[256];
    bh_fw_packet_t pkt;
    bh_fw_result_t res;

    /* TCP quota 1/1. */
    size_t len = fw_build_ipv4_tcp(f, sizeof(f), 0, S4, D4, 1000, 80, BH_FW_TCP_SYN, 1, 0);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
    assert(bh_firewall_evaluate(fw, &pkt, 10, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_ACCEPT && res.flow_new && !res.flow_limit);
    uint64_t g_tcp = res.flow_generation;

    len = fw_build_ipv4_tcp(f, sizeof(f), 0, S4, D4, 10001, 81, BH_FW_TCP_SYN, 2, 0);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
    assert(bh_firewall_evaluate(fw, &pkt, 11, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_ACCEPT && res.flow_limit && !res.flow_new);

    /* UDP quota 2/2. */
    for (int i = 0; i < 2; i++) {
        len = fw_build_ipv4_udp(f, sizeof(f), 0, S4, D4, (uint16_t)(5000 + i), 53, NULL, 0);
        assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
        assert(bh_firewall_evaluate(fw, &pkt, (uint64_t)(20 + i), &res) == BH_FW_OK);
        assert(res.action == BH_FW_ACTION_ACCEPT && res.flow_new && !res.flow_limit);
    }
    /* Total max_flows 3 reached: another UDP fails tracking but still accepted. */
    len = fw_build_ipv4_udp(f, sizeof(f), 0, S4, D4, 5002, 53, NULL, 0);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
    assert(bh_firewall_evaluate(fw, &pkt, 30, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_ACCEPT && res.flow_limit && !res.flow_new);
    assert(bh_firewall_flow_count(fw) == 3);
    bh_fw_stats_t st;
    bh_firewall_get_stats(fw, &st);
    assert(st.flow_exhausted == 2);

    /* Existing flow continues to match its generation after table is full. */
    len = fw_build_ipv4_tcp(f, sizeof(f), 0, S4, D4, 1000, 80, BH_FW_TCP_ACK, 2, 1);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
    assert(bh_firewall_evaluate(fw, &pkt, 40, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_ACCEPT && !res.flow_limit && res.flow_generation == g_tcp);

    /* Drop decision is still enforced when flow table is full. */
    assert(bh_firewall_set_default_policy(fw, BH_FW_ACTION_DROP) == BH_FW_OK);
    len = fw_build_ipv4_udp(f, sizeof(f), 0, S4, D4, 6000, 53, NULL, 0);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
    assert(bh_firewall_evaluate(fw, &pkt, 50, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP);

    bh_firewall_destroy(fw);
    printf("PASS: conntrack quotas and exhaustion fail safely\n");
}

static void test_rule_replacement_preserves_flows(void) {
    bh_firewall_t *fw = bh_firewall_create(NULL);
    assert(fw);
    assert(bh_firewall_set_default_policy(fw, BH_FW_ACTION_ACCEPT) == BH_FW_OK);
    uint8_t f[256];
    bh_fw_packet_t pkt;
    bh_fw_result_t res;
    size_t len = fw_build_ipv4_udp(f, sizeof(f), 0, S4, D4, 5000, 53, NULL, 0);
    assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
    assert(bh_firewall_evaluate(fw, &pkt, 100, &res) == BH_FW_OK);
    uint64_t g = res.flow_generation;
    assert(g != 0 && bh_firewall_flow_count(fw) == 1);

    bh_fw_rule_t rules[2];
    memset(rules, 0, sizeof(rules));
    rules[0].priority = 1;
    rules[0].action = BH_FW_ACTION_DROP;
    rules[0].direction = BH_FW_DIR_FORWARD;
    rules[1].priority = 2;
    rules[1].action = BH_FW_ACTION_ACCEPT;
    rules[1].direction = BH_FW_DIR_FORWARD;
    assert(bh_firewall_load_rules(fw, rules, 2) == BH_FW_OK);

    bh_fw_flow_info_t info;
    assert(bh_firewall_flow_lookup(fw, &pkt, 101, &info) == BH_FW_OK);
    assert(info.generation == g);
    assert(bh_firewall_flow_count(fw) == 1);
    assert(bh_firewall_evaluate(fw, &pkt, 102, &res) == BH_FW_OK);
    assert(res.action == BH_FW_ACTION_DROP && !res.flow_new && res.flow_generation == 0);

    bh_firewall_destroy(fw);
    printf("PASS: rule replacement preserves valid flow state\n");
}

int main(void) {
    test_tcp_handshake_and_ack_rule();
    test_udp_reverse_and_expiry();
    test_quotas_and_exhaustion();
    test_rule_replacement_preserves_flows();
    printf("PASS: test_firewall_conntrack (all)\n");
    return 0;
}
