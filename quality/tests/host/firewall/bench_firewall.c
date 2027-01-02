/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>

#include "bh_firewall.h"
#include "fw_test_util.h"

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a;
    uint64_t y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static void run_bench(uint32_t n_rules) {
    bh_fw_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.max_rules = n_rules;
    cfg.max_flows = 1024;
    cfg.enable_conntrack = true;
    cfg.default_policy = BH_FW_ACTION_DROP;
    bh_firewall_t *fw = bh_firewall_create(&cfg);
    if (!fw) {
        printf("rules=%u create failed\n", n_rules);
        return;
    }

    bh_fw_rule_t *rules = (bh_fw_rule_t *)calloc(n_rules, sizeof(bh_fw_rule_t));
    if (!rules) {
        bh_firewall_destroy(fw);
        return;
    }
    const uint8_t S4[4] = {10, 10, 0, 1};
    const uint8_t D4[4] = {10, 20, 0, 2};
    for (uint32_t i = 0; i < n_rules; i++) {
        rules[i].priority = (i + 1) * 10;
        rules[i].action = (i + 1 == n_rules) ? BH_FW_ACTION_ACCEPT : BH_FW_ACTION_DROP;
        rules[i].direction = BH_FW_DIR_FORWARD;
        rules[i].match_iface = true;
        rules[i].iface_id = (i % 8) + 1;
        rules[i].match_proto = true;
        rules[i].protocol = (i % 2 == 0) ? BH_FIREWALL_PROTO_TCP : BH_FIREWALL_PROTO_UDP;
        rules[i].match_dport = true;
        rules[i].dport_min = (uint16_t)(i % 1024);
        rules[i].dport_max = rules[i].dport_min;
        rules[i].family = BH_FW_FAMILY_IPV4;
        rules[i].match_src = true;
        rules[i].src[0] = 10; rules[i].src[1] = 10;
        rules[i].src_prefix_len = 16;
    }
    /* Last rule accepts a packet that matches nothing earlier. */
    bh_fw_rule_t allow;
    memset(&allow, 0, sizeof(allow));
    allow.priority = (n_rules + 1) * 10;
    allow.action = BH_FW_ACTION_ACCEPT;
    allow.direction = BH_FW_DIR_FORWARD;
    allow.family = BH_FW_FAMILY_IPV4;
    allow.match_iface = true;
    allow.iface_id = 9;
    if (bh_firewall_load_rules(fw, rules, n_rules) != BH_FW_OK) {
        printf("rules=%u load failed\n", n_rules);
        free(rules);
        bh_firewall_destroy(fw);
        return;
    }
    (void)allow;

    uint8_t frame[128];
    size_t len = fw_build_ipv4_tcp(frame, sizeof(frame), 0, S4, D4, 40000, 80,
                                   BH_FW_TCP_SYN, 1, 0);
    bh_fw_packet_t pkt;
    if (bh_firewall_classify_frame(frame, len, 9, BH_FW_DIR_FORWARD, &pkt) != BH_FW_OK) {
        free(rules);
        bh_firewall_destroy(fw);
        return;
    }

    const uint32_t iters = 200000;
    uint64_t *lat = (uint64_t *)malloc((size_t)iters * sizeof(uint64_t));
    if (!lat) {
        free(rules);
        bh_firewall_destroy(fw);
        return;
    }
    bh_fw_result_t res;
    /* Warmup. */
    for (int i = 0; i < 1000; i++) {
        (void)bh_firewall_evaluate(fw, &pkt, 100, &res);
    }
    uint64_t t0 = now_ns();
    for (uint32_t i = 0; i < iters; i++) {
        uint64_t s = now_ns();
        (void)bh_firewall_evaluate(fw, &pkt, 100, &res);
        uint64_t e = now_ns();
        lat[i] = e - s;
    }
    uint64_t t1 = now_ns();
    qsort(lat, iters, sizeof(uint64_t), cmp_u64);
    double total_ns = (double)(t1 - t0);
    double throughput_mpps = ((double)iters / total_ns) * 1000.0;
    uint64_t p50 = lat[(uint32_t)(iters * 0.50)];
    uint64_t p95 = lat[(uint32_t)(iters * 0.95)];
    uint64_t p99 = lat[(uint32_t)(iters * 0.99)];
    printf("rules=%4u throughput=%.3f Mpps p50=%llu ns p95=%llu ns p99=%llu ns "
           "mem_rule=%zu B mem_flow=%zu B match=%s\n",
           n_rules, throughput_mpps,
           (unsigned long long)p50, (unsigned long long)p95, (unsigned long long)p99,
           bh_firewall_memory_per_rule(), bh_firewall_memory_per_flow(),
           res.matched_rule ? "rule" : "default");
    free(lat);
    free(rules);
    bh_firewall_destroy(fw);
}

int main(void) {
    printf("BH-NET-P0-013A firewall benchmark (software lookup, single thread)\n");
    printf("memory_per_rule=%zu bytes memory_per_flow=%zu bytes\n",
           bh_firewall_memory_per_rule(), bh_firewall_memory_per_flow());
    run_bench(16);
    run_bench(64);
    run_bench(256);
    run_bench(1024);
    return 0;
}
