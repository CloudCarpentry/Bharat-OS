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

int main(void) {
    bh_fw_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.max_rules = 8;
    cfg.max_flows = 16;
    cfg.enable_conntrack = true;
    cfg.default_policy = BH_FW_ACTION_ACCEPT; /* prove malformed still drops */
    bh_firewall_t *fw = bh_firewall_create(&cfg);
    assert(fw);

    bh_fw_rule_t rules[2];
    memset(rules, 0, sizeof(rules));
    rules[0].priority = 1;
    rules[0].action = BH_FW_ACTION_DROP;
    rules[0].match_proto = true;
    rules[0].protocol = BH_FIREWALL_PROTO_TCP;
    rules[1].priority = 2;
    rules[1].action = BH_FW_ACTION_ACCEPT;
    assert(bh_firewall_load_rules(fw, rules, 2) == BH_FW_OK);

    uint32_t seed = 0xC0FFEE01u;
    uint8_t frame[320];
    const uint8_t S4[4] = {10, 0, 0, 1};
    const uint8_t D4[4] = {10, 0, 0, 2};

    uint64_t malformed = 0, unsupported = 0, ok = 0;
    for (int iter = 0; iter < 100000; iter++) {
        size_t len = lcg(&seed) % (sizeof(frame) + 1);
        for (size_t i = 0; i < len; i++) frame[i] = (uint8_t)(lcg(&seed) & 0xFF);
        /* Mix in structured malformed/valid frames. */
        if ((iter % 4) == 1 && len >= 18) {
            /* valid IPv4 UDP header with random tail */
            fw_build_ipv4_udp(frame, sizeof(frame), 0, S4, D4, (uint16_t)(lcg(&seed) & 0xFFFF),
                              (uint16_t)(lcg(&seed) & 0xFFFF), NULL, 0);
            len = 14 + 20 + 8;
        } else if ((iter % 4) == 2 && len >= 14) {
            /* random truncation of a valid IPv4 TCP frame */
            size_t full = fw_build_ipv4_tcp(frame, sizeof(frame), 0, S4, D4, 1000, 80,
                                            (uint8_t)(lcg(&seed) & 0xFF), lcg(&seed), lcg(&seed));
            len = (size_t)(lcg(&seed) % (full + 1));
        } else if ((iter % 4) == 3 && len >= 14) {
            /* VLAN tag mutation */
            size_t full = fw_build_ipv4_udp(frame, sizeof(frame), 10, S4, D4, 1, 2, NULL, 0);
            if ((lcg(&seed) & 1) && full > 18) {
                frame[14 + (lcg(&seed) % 4)] ^= (uint8_t)(lcg(&seed) & 0xFF);
            }
            len = (size_t)(lcg(&seed) % (full + 1));
        }
        uint32_t iface = lcg(&seed) % 4u;
        bh_fw_direction_t dir = (bh_fw_direction_t)(lcg(&seed) % 3u);
        bh_fw_result_t res;
        int rc = bh_firewall_process_frame(fw, frame, len, iface, dir,
                                           (uint64_t)iter, &res);
        if (rc == BH_FW_ERR_MALFORMED) {
            malformed++;
            assert(res.action == BH_FW_ACTION_DROP && res.malformed);
        } else if (rc == BH_FW_ERR_UNSUPPORTED) {
            unsupported++;
            assert(res.action == BH_FW_ACTION_DROP && res.unsupported);
        } else {
            assert(rc == BH_FW_OK);
            ok++;
            assert(res.action == BH_FW_ACTION_ACCEPT || res.action == BH_FW_ACTION_DROP);
            if (res.matched_rule) assert(res.rule_index < bh_firewall_rule_count(fw));
            else assert(res.default_policy && res.rule_index == UINT32_MAX);
        }
        assert(bh_firewall_flow_count(fw) <= cfg.max_flows);
    }
    bh_fw_stats_t st;
    bh_firewall_get_stats(fw, &st);
    assert(st.packets == 100000);
    assert(st.malformed == malformed);
    assert(st.unsupported == unsupported);
    assert(st.accepted + st.dropped == 100000);
    assert(malformed > 0);
    bh_firewall_destroy(fw);
    printf("PASS: firewall fuzz 100000 malformed/random frames (ok=%llu malformed=%llu unsupported=%llu)\n",
           (unsigned long long)ok, (unsigned long long)malformed,
           (unsigned long long)unsupported);
    return 0;
}
