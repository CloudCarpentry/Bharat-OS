/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "bh_firewall.h"
#include "fw_test_util.h"

/* Independent, deliberately simple rule-matching oracle. */

static uint32_t lcg(uint32_t *s) {
    *s = *s * 1103515245u + 12345u;
    return *s;
}

static int oracle_prefix(const uint8_t *addr, const uint8_t *rule, int bits) {
    for (int i = 0; i < bits; i++) {
        int byte = i / 8;
        uint8_t mask = (uint8_t)(0x80u >> (i % 8));
        if ((addr[byte] & mask) != (rule[byte] & mask)) return 0;
    }
    return 1;
}

static int oracle_match(const bh_fw_rule_t *r, const bh_fw_packet_t *p) {
    if (r->direction != BH_FW_DIR_ANY && r->direction != p->direction) return 0;
    if (r->match_iface && r->iface_id != p->iface_id) return 0;
    if (r->match_vlan && r->vlan_id != p->vlan_id) return 0;
    if (r->family != BH_FW_FAMILY_ANY && r->family != p->family) return 0;
    if (r->match_src) {
        int bits = (int)r->src_prefix_len;
        if (!oracle_prefix(p->src, r->src, bits)) return 0;
    }
    if (r->match_dst) {
        int bits = (int)r->dst_prefix_len;
        if (!oracle_prefix(p->dst, r->dst, bits)) return 0;
    }
    if (r->match_proto && r->protocol != p->protocol) return 0;
    if (r->match_sport) {
        if (!p->has_ports || p->sport < r->sport_min || p->sport > r->sport_max) return 0;
    }
    if (r->match_dport) {
        if (!p->has_ports || p->dport < r->dport_min || p->dport > r->dport_max) return 0;
    }
    if (r->match_icmp_type) {
        if (!p->has_icmp_type || p->icmp_type != r->icmp_type) return 0;
    }
    if (r->match_length) {
        if (p->length < r->length_min || p->length > r->length_max) return 0;
    }
    if (r->fragment_mode == BH_FW_FRAG_NON_FRAGMENT && p->is_fragment) return 0;
    if (r->fragment_mode == BH_FW_FRAG_FRAGMENT && !p->is_fragment) return 0;
    return 1;
}

static void oracle_eval(const bh_fw_rule_t *rules, uint32_t n,
                        bh_fw_action_t default_policy, const bh_fw_packet_t *p,
                        bh_fw_action_t *action, int *matched, uint32_t *idx,
                        uint32_t *prio) {
    /* Evaluation order: repeated pick of lowest priority, load order on ties. */
    uint32_t used[128];
    memset(used, 0, sizeof(used));
    *matched = 0;
    *idx = UINT32_MAX;
    *prio = 0;
    *action = default_policy;
    for (uint32_t step = 0; step < n; step++) {
        uint32_t best = UINT32_MAX;
        for (uint32_t i = 0; i < n; i++) {
            if (used[i]) continue;
            if (best == UINT32_MAX || rules[i].priority < rules[best].priority) {
                best = i; /* strict less preserves load order on ties */
            }
        }
        if (best == UINT32_MAX) break;
        used[best] = 1;
        if (oracle_match(&rules[best], p)) {
            *matched = 1;
            *action = rules[best].action;
            *idx = step;
            *prio = rules[best].priority;
            return;
        }
    }
}

static const uint8_t S4[4] = {10, 10, 0, 1};
static const uint8_t D4[4] = {10, 20, 0, 2};
static const uint8_t S6[16] = {0xfd, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
static const uint8_t D6[16] = {0xfd, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2};

int main(void) {
    uint32_t seed = 0x13572468u;
    uint64_t comparisons = 0;

    for (int round = 0; round < 300; round++) {
        uint32_t n = 1 + lcg(&seed) % 24u;
        bh_fw_rule_t rules[24];
        memset(rules, 0, sizeof(rules));
        for (uint32_t i = 0; i < n; i++) {
            bh_fw_rule_t *r = &rules[i];
            r->priority = lcg(&seed) % 8u;
            r->action = (lcg(&seed) & 1) ? BH_FW_ACTION_ACCEPT : BH_FW_ACTION_DROP;
            r->direction = (bh_fw_direction_t)(lcg(&seed) % 4u);
            r->family = (bh_fw_family_t)(lcg(&seed) % 3u == 0 ? 0 :
                                         ((lcg(&seed) & 1) ? 4 : 6));
            if (lcg(&seed) & 1) {
                r->match_iface = true;
                r->iface_id = lcg(&seed) % 3u;
            }
            if (lcg(&seed) & 1) {
                r->match_vlan = true;
                r->vlan_id = (uint16_t)(lcg(&seed) % 4u);
            }
            if (r->family != BH_FW_FAMILY_ANY) {
                int bits = (r->family == BH_FW_FAMILY_IPV4) ? 32 : 128;
                int blen = bits / 8;
                if (lcg(&seed) & 1) {
                    r->match_src = true;
                    r->src_prefix_len = (uint8_t)(lcg(&seed) % (uint32_t)(bits + 1));
                    for (int b = 0; b < blen; b++) r->src[b] = (uint8_t)(lcg(&seed) & 0xFF);
                }
                if (lcg(&seed) & 1) {
                    r->match_dst = true;
                    r->dst_prefix_len = (uint8_t)(lcg(&seed) % (uint32_t)(bits + 1));
                    for (int b = 0; b < blen; b++) r->dst[b] = (uint8_t)(lcg(&seed) & 0xFF);
                }
            }
            if (lcg(&seed) & 1) {
                r->match_proto = true;
                uint32_t pick = lcg(&seed) % 5u;
                r->protocol = (pick == 0) ? 6 : (pick == 1) ? 17 : (pick == 2) ? 1 :
                              (pick == 3) ? 58 : (uint8_t)(lcg(&seed) & 0xFF);
            }
            if (lcg(&seed) & 1) {
                r->match_sport = true;
                uint16_t a = (uint16_t)(lcg(&seed) % 2000u);
                uint16_t b = (uint16_t)(lcg(&seed) % 2000u);
                r->sport_min = a < b ? a : b;
                r->sport_max = a < b ? b : a;
            }
            if (lcg(&seed) & 1) {
                r->match_dport = true;
                uint16_t a = (uint16_t)(lcg(&seed) % 2000u);
                uint16_t b = (uint16_t)(lcg(&seed) % 2000u);
                r->dport_min = a < b ? a : b;
                r->dport_max = a < b ? b : a;
            }
            if (r->match_proto && (r->protocol == 1 || r->protocol == 58) && (lcg(&seed) & 1)) {
                r->match_icmp_type = true;
                r->icmp_type = (uint8_t)(lcg(&seed) % 4u);
            }
            if (lcg(&seed) & 1) {
                r->match_length = true;
                uint16_t a = (uint16_t)(lcg(&seed) % 300u);
                uint16_t b = (uint16_t)(lcg(&seed) % 300u);
                r->length_min = a < b ? a : b;
                r->length_max = a < b ? b : a;
            }
            r->fragment_mode = (bh_fw_fragment_mode_t)(lcg(&seed) % 3u);
        }
        bh_fw_action_t def = (lcg(&seed) & 1) ? BH_FW_ACTION_ACCEPT : BH_FW_ACTION_DROP;
        bh_fw_config_t cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.max_rules = 32;
        cfg.enable_conntrack = false;
        cfg.default_policy = def;
        bh_firewall_t *fw = bh_firewall_create(&cfg);
        assert(fw);
        assert(bh_firewall_load_rules(fw, rules, n) == BH_FW_OK);

        for (int pi = 0; pi < 100; pi++) {
            uint8_t f[256];
            uint16_t vlan = (lcg(&seed) % 4u == 0) ? 0 : (uint16_t)(1 + lcg(&seed) % 4u);
            uint8_t iface = (uint8_t)(lcg(&seed) % 3u);
            bh_fw_direction_t dir = (bh_fw_direction_t)(lcg(&seed) % 3u);
            uint16_t sp = (uint16_t)(lcg(&seed) % 2000u);
            uint16_t dp = (uint16_t)(lcg(&seed) % 2000u);
            uint8_t fl = (uint8_t)(lcg(&seed) & 0x3F);
            int fam = lcg(&seed) & 1;
            int kind = lcg(&seed) % 4;
            size_t len = 0;
            if (fam == 0) {
                if (kind == 0) len = fw_build_ipv4_udp(f, sizeof(f), vlan, S4, D4, sp, dp, NULL, 0);
                else if (kind == 1) len = fw_build_ipv4_tcp(f, sizeof(f), vlan, S4, D4, sp, dp, fl, 1, 2);
                else if (kind == 2) len = fw_build_ipv4_icmp(f, sizeof(f), vlan, S4, D4, (uint8_t)(lcg(&seed) % 4u), 0);
                else {
                    uint8_t l4[16] = {0};
                    fw_put16(l4, sp);
                    fw_put16(l4 + 2, dp);
                    len = fw_build_ipv4(f, sizeof(f), vlan, S4, D4, 17,
                                        (uint16_t)((lcg(&seed) & 1) ? 0x2001u : 0), l4, sizeof(l4));
                }
            } else {
                if (kind == 0) len = fw_build_ipv6_udp(f, sizeof(f), vlan, S6, D6, sp, dp);
                else if (kind == 1) len = fw_build_ipv6_tcp(f, sizeof(f), vlan, S6, D6, sp, dp, fl, 1, 2);
                else if (kind == 2) len = fw_build_ipv6_icmpv6(f, sizeof(f), vlan, S6, D6, (uint8_t)(lcg(&seed) % 4u), 0);
                else len = fw_build_ipv6_fragment_udp(f, sizeof(f), vlan, S6, D6,
                                                       (lcg(&seed) & 1) ? (uint16_t)((lcg(&seed) % 8u) * 8u) : 0,
                                                       (int)(lcg(&seed) & 1), sp, dp);
            }
            assert(len > 0);
            bh_fw_packet_t pkt;
            assert(bh_firewall_classify_frame(f, len, iface, dir, &pkt) == BH_FW_OK);
            bh_fw_result_t res;
            assert(bh_firewall_evaluate(fw, &pkt, 0, &res) == BH_FW_OK);

            bh_fw_action_t oaction;
            int omatched;
            uint32_t oidx, oprio;
            oracle_eval(rules, n, def, &pkt, &oaction, &omatched, &oidx, &oprio);
            assert(res.action == oaction);
            assert(res.matched_rule == (omatched != 0));
            assert(res.default_policy == (omatched == 0));
            assert(res.rule_index == oidx);
            if (omatched) {
                assert(res.rule_priority == oprio);
            }
            comparisons++;
        }
        bh_firewall_destroy(fw);
    }
    printf("PASS: independent rule-matching oracle (%llu comparisons)\n",
           (unsigned long long)comparisons);
    return 0;
}
