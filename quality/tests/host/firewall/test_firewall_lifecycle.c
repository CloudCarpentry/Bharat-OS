/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "bh_firewall.h"
#include "fw_test_util.h"

static uint32_t lcg(uint32_t *s) {
    *s = *s * 1103515245u + 12345u;
    return *s;
}

static const uint8_t S4[4] = {10, 10, 0, 1};
static const uint8_t D4[4] = {10, 20, 0, 2};
static const uint8_t S6[16] = {0xfd, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
static const uint8_t D6[16] = {0xfd, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2};

int main(void) {
    bh_fw_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.max_rules = 16;
    cfg.max_flows = 32;
    cfg.max_tcp_flows = 16;
    cfg.max_udp_flows = 16;
    cfg.tcp_idle_ms = 500;
    cfg.udp_idle_ms = 200;
    cfg.enable_conntrack = true;
    cfg.default_policy = BH_FW_ACTION_DROP;
    bh_firewall_t *fw = bh_firewall_create(&cfg);
    assert(fw);

    uint32_t seed = 0xBADC0DEu;
    uint8_t f[256];
    uint64_t now = 0;
    uint64_t replacements = 0;
    uint64_t rejected_loads = 0;
    uint64_t expired_total = 0;

    for (int iter = 0; iter < 20000; iter++) {
        uint32_t op = lcg(&seed) % 10u;
        uint64_t prev_gen = 0;
        bh_fw_stats_t st0;
        bh_firewall_get_stats(fw, &st0);

        if (op == 0) {
            /* Load a random rule set that fits. */
            bh_fw_rule_t rules[16];
            memset(rules, 0, sizeof(rules));
            uint32_t n = 1 + lcg(&seed) % cfg.max_rules;
            for (uint32_t i = 0; i < n; i++) {
                rules[i].priority = lcg(&seed) % 100u;
                rules[i].action = (lcg(&seed) & 1) ? BH_FW_ACTION_ACCEPT : BH_FW_ACTION_DROP;
                rules[i].direction = (bh_fw_direction_t)(lcg(&seed) % 4u);
                rules[i].family = (lcg(&seed) % 3u == 0) ? BH_FW_FAMILY_ANY
                                  : ((lcg(&seed) & 1) ? BH_FW_FAMILY_IPV4 : BH_FW_FAMILY_IPV6);
                if (lcg(&seed) & 1) {
                    rules[i].match_proto = true;
                    rules[i].protocol = (uint8_t)(lcg(&seed) % 20u);
                }
                if (lcg(&seed) & 1) {
                    rules[i].match_dport = true;
                    uint16_t a = (uint16_t)(lcg(&seed) % 1024u);
                    uint16_t b = (uint16_t)(lcg(&seed) % 1024u);
                    rules[i].dport_min = a < b ? a : b;
                    rules[i].dport_max = a < b ? b : a;
                }
                if (lcg(&seed) & 1) {
                    rules[i].match_vlan = true;
                    rules[i].vlan_id = (uint16_t)(lcg(&seed) % 16u);
                }
                if (lcg(&seed) & 1) {
                    rules[i].match_iface = true;
                    rules[i].iface_id = lcg(&seed) % 4u;
                }
            }
            prev_gen = st0.rule_generation;
            assert(bh_firewall_load_rules(fw, rules, n) == BH_FW_OK);
            bh_firewall_get_stats(fw, &st0);
            assert(st0.rule_generation == prev_gen + 1);
            replacements++;
        } else if (op == 1) {
            /* Attempt an over-limit or invalid load; old table must survive. */
            bh_fw_rule_t rules[2];
            memset(rules, 0, sizeof(rules));
            rules[0].action = BH_FW_ACTION_ACCEPT;
            rules[1].action = (bh_fw_action_t)77;
            int rc = bh_firewall_load_rules(fw, rules, 2);
            assert(rc == BH_FW_ERR_RULE);
            rejected_loads++;
            bh_fw_stats_t st1;
            bh_firewall_get_stats(fw, &st1);
            assert(st1.rule_generation == st0.rule_generation);
        } else if (op == 2) {
            assert(bh_firewall_set_default_policy(fw,
                       (lcg(&seed) & 1) ? BH_FW_ACTION_ACCEPT : BH_FW_ACTION_DROP) == BH_FW_OK);
        } else if (op == 3 || op == 4 || op == 5) {
            /* Generate valid IPv4/IPv6 TCP/UDP frame. */
            uint16_t vlan = (lcg(&seed) % 4u == 0) ? (uint16_t)(1 + lcg(&seed) % 8u) : 0;
            uint16_t sp = (uint16_t)(lcg(&seed) % 65535u + 1u);
            uint16_t dp = (uint16_t)(lcg(&seed) % 65535u + 1u);
            size_t len;
            if (lcg(&seed) & 1) {
                if (lcg(&seed) & 1) {
                    len = fw_build_ipv4_udp(f, sizeof(f), vlan, S4, D4, sp, dp, NULL, 0);
                } else {
                    len = fw_build_ipv4_tcp(f, sizeof(f), vlan, S4, D4, sp, dp,
                                            (uint8_t)(lcg(&seed) & 0x3F), lcg(&seed), lcg(&seed));
                }
            } else {
                if (lcg(&seed) & 1) {
                    len = fw_build_ipv6_udp(f, sizeof(f), vlan, S6, D6, sp, dp);
                } else {
                    len = fw_build_ipv6_tcp(f, sizeof(f), vlan, S6, D6, sp, dp,
                                            (uint8_t)(lcg(&seed) & 0x3F), lcg(&seed), lcg(&seed));
                }
            }
            assert(len > 0);
            bh_fw_result_t res;
            assert(bh_firewall_process_frame(fw, f, len, lcg(&seed) % 4u,
                                             (bh_fw_direction_t)(lcg(&seed) % 3u),
                                             now, &res) == BH_FW_OK);
            assert(res.action == BH_FW_ACTION_ACCEPT || res.action == BH_FW_ACTION_DROP);
            assert(bh_firewall_flow_count(fw) <= cfg.max_flows);
            if (res.matched_rule) assert(res.rule_index < bh_firewall_rule_count(fw));
            now += (uint64_t)(lcg(&seed) % 50u);
        } else if (op == 6) {
            /* Malformed frame must fail closed. */
            size_t len = lcg(&seed) % 32u;
            for (size_t i = 0; i < len; i++) f[i] = (uint8_t)(lcg(&seed) & 0xFF);
            bh_fw_result_t res;
            int rc = bh_firewall_process_frame(fw, f, len, 1, BH_FW_DIR_FORWARD, now, &res);
            assert(rc == BH_FW_ERR_MALFORMED || rc == BH_FW_ERR_UNSUPPORTED);
            assert(res.action == BH_FW_ACTION_DROP);
        } else if (op == 7) {
            now += (uint64_t)(lcg(&seed) % 300u);
            int removed = bh_firewall_flow_age(fw, now);
            assert(removed >= 0);
            expired_total += (uint64_t)removed;
            assert(bh_firewall_flow_count(fw) <= cfg.max_flows);
        } else if (op == 8) {
            /* Flow lookup with a valid or bogus packet. */
            size_t len = fw_build_ipv4_udp(f, sizeof(f), 0, S4, D4, 1234, 53, NULL, 0);
            bh_fw_packet_t pkt;
            assert(bh_firewall_classify_frame(f, len, 1, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
            bh_fw_flow_info_t info;
            int rc = bh_firewall_flow_lookup(fw, &pkt, now, &info);
            assert(rc == BH_FW_OK || rc == BH_FW_ERR_NOT_FOUND);
        } else {
            bh_fw_stats_t st1;
            bh_firewall_get_stats(fw, &st1);
            assert(st1.rule_count <= cfg.max_rules);
            assert(st1.flow_count <= cfg.max_flows);
            assert(st1.packets == st1.accepted + st1.dropped);
        }
    }

    bh_fw_stats_t st;
    bh_firewall_get_stats(fw, &st);
    assert(st.rule_count <= cfg.max_rules);
    assert(st.flow_count <= cfg.max_flows);
    assert(st.packets == st.accepted + st.dropped);
    assert(replacements > 0 && rejected_loads > 0);
    (void)expired_total;
    bh_firewall_destroy(fw);
    printf("PASS: firewall lifecycle 20000 randomized ops (replacements=%llu rejected=%llu)\n",
           (unsigned long long)replacements, (unsigned long long)rejected_loads);
    return 0;
}
