/* SPDX-License-Identifier: MIT */
/*
 * Host-only virtual firewall appliance demonstration.
 *
 * Topology:
 *   trusted segment (iface 1, access port VLAN 10)  <->  appliance  <->  untrusted segment (iface 2, access port VLAN 20)
 *
 * The appliance combines the existing VLAN library (ingress/egress checks)
 * with the bounded firewall engine. No kernel, NIC or DMA binding exists.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "vlan.h"
#include "bh_firewall.h"
#include "fw_test_util.h"

typedef struct {
    bh_vlan_port_t port;
    uint32_t port_id;
} segment_t;

typedef struct {
    bh_firewall_t *fw;
    segment_t trusted;
    segment_t untrusted;
} appliance_t;

typedef struct {
    int ingress_ok;
    int filtered;
    int forwarded;
    bh_fw_action_t action;
    bool malformed;
    size_t out_len;
    uint16_t ingress_vid;
} appliance_result_t;

static void appliance_init(appliance_t *app, bh_firewall_t *fw) {
    app->fw = fw;
    bh_vlan_port_init(&app->trusted.port, 1, BH_VLAN_PORT_ACCESS, 10);
    app->trusted.port_id = 1;
    bh_vlan_port_init(&app->untrusted.port, 2, BH_VLAN_PORT_ACCESS, 20);
    app->untrusted.port_id = 2;
}

/* Forward a frame from in_seg to out_seg through the firewall. */
static int appliance_forward(appliance_t *app, const segment_t *in_seg,
                             const segment_t *out_seg, const uint8_t *frame,
                             size_t frame_len, uint64_t now_ms,
                             uint8_t *out_frame, size_t out_cap,
                             appliance_result_t *r) {
    memset(r, 0, sizeof(*r));
    r->action = BH_FW_ACTION_DROP;

    uint16_t in_vid = 0;
    bool tagged = false;
    if (bh_vlan_classify_ingress(&in_seg->port, frame, frame_len, &in_vid, &tagged) != BH_VLAN_OK) {
        return BH_FW_ERR_MALFORMED; /* VLAN ingress isolation */
    }
    r->ingress_ok = 1;
    r->ingress_vid = in_vid;
    r->filtered = 1;

    bh_fw_result_t fres;
    bh_fw_packet_t pkt;
    int crc = bh_firewall_classify_frame(frame, frame_len, in_seg->port_id,
                                         BH_FW_DIR_FORWARD, &pkt);
    if (crc != BH_FW_OK) {
        /* Let the firewall record malformed/unsupported statistics and fail closed. */
        bh_fw_result_t mres;
        int mrc = bh_firewall_process_frame(app->fw, frame, frame_len, in_seg->port_id,
                                            BH_FW_DIR_FORWARD, now_ms, &mres);
        r->action = mres.action;
        r->malformed = mres.malformed || mres.unsupported;
        return mrc;
    }
    /* The access-port PVID supplies the logical VLAN of an untagged frame. */
    pkt.vlan_id = in_vid;
    pkt.vlan_tagged = tagged;
    int rc = bh_firewall_evaluate(app->fw, &pkt, now_ms, &fres);
    r->action = fres.action;
    r->malformed = fres.malformed || fres.unsupported;
    if (rc != BH_FW_OK) {
        return rc; /* malformed/unsupported is always dropped */
    }
    if (fres.action != BH_FW_ACTION_ACCEPT) return BH_FW_OK;

    /* Egress on the out segment must satisfy VLAN membership and transforms. */
    uint16_t out_vid = out_seg->port.pvid;
    int erc = bh_vlan_egress_transform(&out_seg->port, out_vid, frame, frame_len,
                                       out_frame, out_cap, &r->out_len);
    if (erc != BH_VLAN_OK) return erc;
    r->forwarded = 1;
    return BH_FW_OK;
}

static const uint8_t T4[4] = {10, 10, 0, 1};
static const uint8_t U4[4] = {10, 20, 0, 2};
static const uint8_t T6[16] = {0xfd, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                               0, 0, 0, 0, 0, 0, 0, 1};
static const uint8_t U6[16] = {0xfd, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                               0, 0, 0, 0, 0, 0, 0, 2};

static void load_base_policy(bh_firewall_t *fw) {
    bh_fw_rule_t rules[6];
    memset(rules, 0, sizeof(rules));
    /* 0: IPv4 HTTP from trusted VLAN 10 to untrusted subnet. */
    rules[0].priority = 10;
    rules[0].action = BH_FW_ACTION_ACCEPT;
    rules[0].direction = BH_FW_DIR_FORWARD;
    rules[0].match_iface = true;
    rules[0].iface_id = 1;
    rules[0].match_vlan = true;
    rules[0].vlan_id = 10;
    rules[0].family = BH_FW_FAMILY_IPV4;
    rules[0].match_src = true;
    rules[0].src[0] = 10; rules[0].src[1] = 10;
    rules[0].src_prefix_len = 16;
    rules[0].match_proto = true;
    rules[0].protocol = BH_FIREWALL_PROTO_TCP;
    rules[0].match_dport = true;
    rules[0].dport_min = 80;
    rules[0].dport_max = 80;

    /* 1: IPv4 return HTTP from untrusted VLAN 20 back to trusted. */
    rules[1].priority = 11;
    rules[1].action = BH_FW_ACTION_ACCEPT;
    rules[1].direction = BH_FW_DIR_FORWARD;
    rules[1].match_iface = true;
    rules[1].iface_id = 2;
    rules[1].match_vlan = true;
    rules[1].vlan_id = 20;
    rules[1].family = BH_FW_FAMILY_IPV4;
    rules[1].match_src = true;
    rules[1].src[0] = 10; rules[1].src[1] = 20;
    rules[1].src_prefix_len = 16;
    rules[1].match_proto = true;
    rules[1].protocol = BH_FIREWALL_PROTO_TCP;
    rules[1].match_sport = true;
    rules[1].sport_min = 80;
    rules[1].sport_max = 80;

    /* 2: IPv6 DNS from trusted VLAN 10. */
    rules[2].priority = 20;
    rules[2].action = BH_FW_ACTION_ACCEPT;
    rules[2].direction = BH_FW_DIR_FORWARD;
    rules[2].match_iface = true;
    rules[2].iface_id = 1;
    rules[2].match_vlan = true;
    rules[2].vlan_id = 10;
    rules[2].family = BH_FW_FAMILY_IPV6;
    rules[2].match_src = true;
    memcpy(rules[2].src, T6, 16);
    rules[2].src_prefix_len = 64;
    rules[2].match_proto = true;
    rules[2].protocol = BH_FIREWALL_PROTO_UDP;
    rules[2].match_dport = true;
    rules[2].dport_min = 53;
    rules[2].dport_max = 53;

    /* 3: explicit drop for SSH (kept below allows; shows ordering). */
    rules[3].priority = 5;
    rules[3].action = BH_FW_ACTION_DROP;
    rules[3].direction = BH_FW_DIR_FORWARD;
    rules[3].match_proto = true;
    rules[3].protocol = BH_FIREWALL_PROTO_TCP;
    rules[3].match_dport = true;
    rules[3].dport_min = 22;
    rules[3].dport_max = 22;

    assert(bh_firewall_load_rules(fw, rules, 4) == BH_FW_OK);
}

static void test_appliance(void) {
    bh_firewall_t *fw = bh_firewall_create(NULL);
    assert(fw);
    load_base_policy(fw);
    appliance_t app;
    appliance_init(&app, fw);

    uint8_t in[256], out[256];
    appliance_result_t r;

    /* 1. Allowed IPv4 TCP/80 is forwarded from trusted to untrusted. */
    size_t len = fw_build_ipv4_tcp(in, sizeof(in), 0, T4, U4, 40000, 80, BH_FW_TCP_SYN, 1, 0);
    assert(len > 0);
    assert(appliance_forward(&app, &app.trusted, &app.untrusted, in, len, 100, out, sizeof(out), &r) == BH_FW_OK);
    assert(r.ingress_ok && r.action == BH_FW_ACTION_ACCEPT && r.forwarded && r.out_len == len);
    assert(memcmp(out, in, len) == 0);

    /* 2. Denied IPv4 TCP/23 is dropped by default policy. */
    len = fw_build_ipv4_tcp(in, sizeof(in), 0, T4, U4, 40001, 23, BH_FW_TCP_SYN, 1, 0);
    assert(appliance_forward(&app, &app.trusted, &app.untrusted, in, len, 101, out, sizeof(out), &r) == BH_FW_OK);
    assert(r.action == BH_FW_ACTION_DROP && !r.forwarded);

    /* 3. Explicit deny (SSH) wins over nothing: dropped. */
    len = fw_build_ipv4_tcp(in, sizeof(in), 0, T4, U4, 40002, 22, BH_FW_TCP_SYN, 1, 0);
    assert(appliance_forward(&app, &app.trusted, &app.untrusted, in, len, 102, out, sizeof(out), &r) == BH_FW_OK);
    assert(r.action == BH_FW_ACTION_DROP && !r.forwarded);

    /* 4. IPv6 and IPv4 rules operate independently. IPv6 UDP/53 allowed by rule 2. */
    len = fw_build_ipv6_udp(in, sizeof(in), 0, T6, U6, 50000, 53);
    assert(appliance_forward(&app, &app.trusted, &app.untrusted, in, len, 103, out, sizeof(out), &r) == BH_FW_OK);
    assert(r.action == BH_FW_ACTION_ACCEPT && r.forwarded);
    /* IPv6 on the IPv4 HTTP port is not accepted by the IPv4 rule. */
    len = fw_build_ipv6_tcp(in, sizeof(in), 0, T6, U6, 50001, 80, BH_FW_TCP_SYN, 1, 0);
    assert(appliance_forward(&app, &app.trusted, &app.untrusted, in, len, 104, out, sizeof(out), &r) == BH_FW_OK);
    assert(r.action == BH_FW_ACTION_DROP && !r.forwarded);
    /* IPv4 DNS is not accepted by the IPv6 rule. */
    len = fw_build_ipv4_udp(in, sizeof(in), 0, T4, U4, 50002, 53, NULL, 0);
    assert(appliance_forward(&app, &app.trusted, &app.untrusted, in, len, 105, out, sizeof(out), &r) == BH_FW_OK);
    assert(r.action == BH_FW_ACTION_DROP && !r.forwarded);

    /* 5. VLAN isolation: a frame tagged VLAN 20 on the trusted access port is rejected. */
    len = fw_build_ipv4_tcp(in, sizeof(in), 20, T4, U4, 40000, 80, BH_FW_TCP_SYN, 1, 0);
    assert(appliance_forward(&app, &app.trusted, &app.untrusted, in, len, 106, out, sizeof(out), &r)
           == BH_FW_ERR_MALFORMED);
    assert(!r.ingress_ok && !r.forwarded);
    /* A frame tagged VLAN 10 on the untrusted port is also rejected. */
    len = fw_build_ipv4_tcp(in, sizeof(in), 10, T4, U4, 40000, 80, BH_FW_TCP_SYN, 1, 0);
    assert(appliance_forward(&app, &app.untrusted, &app.trusted, in, len, 107, out, sizeof(out), &r)
           == BH_FW_ERR_MALFORMED);
    assert(!r.ingress_ok && !r.forwarded);
    /* Egress VLAN membership: untrusted port cannot egress VLAN 10. */
    uint8_t egress_test[256];
    size_t egress_len = 0;
    len = fw_build_ipv4_tcp(in, sizeof(in), 0, T4, U4, 40000, 80, BH_FW_TCP_SYN, 1, 0);
    assert(bh_vlan_egress_transform(&app.untrusted.port, 10, in, len,
                                    egress_test, sizeof(egress_test), &egress_len)
           == BH_VLAN_ERR_PORT_MODE);

    /* 6. Malformed packets cannot bypass filtering, even with default accept. */
    bh_firewall_t *permissive = bh_firewall_create(NULL);
    assert(permissive);
    assert(bh_firewall_set_default_policy(permissive, BH_FW_ACTION_ACCEPT) == BH_FW_OK);
    appliance_t app2;
    appliance_init(&app2, permissive);
    uint8_t bad[30];
    memset(bad, 0, sizeof(bad));
    memset(bad, 0x11, 12);
    bad[12] = 0x08; bad[13] = 0x00; /* IPv4 ethertype, truncated header */
    assert(appliance_forward(&app2, &app2.trusted, &app2.untrusted, bad, sizeof(bad),
                             108, out, sizeof(out), &r) == BH_FW_ERR_MALFORMED);
    assert(r.malformed && !r.forwarded && r.action == BH_FW_ACTION_DROP);
    /* Truncated TCP header inside valid IPv4. */
    len = fw_build_ipv4_tcp(in, sizeof(in), 0, T4, U4, 40000, 80, BH_FW_TCP_SYN, 1, 0);
    fw_put16(in + 16, 20 + 8); /* claim only 8 bytes of TCP */
    assert(appliance_forward(&app2, &app2.trusted, &app2.untrusted, in, len,
                             109, out, sizeof(out), &r) == BH_FW_ERR_MALFORMED);
    assert(r.malformed && !r.forwarded && r.action == BH_FW_ACTION_DROP);
    bh_firewall_destroy(permissive);

    /* 7. Default policy is enforced on a fresh context. */
    bh_firewall_t *fresh = bh_firewall_create(NULL);
    assert(fresh);
    appliance_t app3;
    appliance_init(&app3, fresh);
    len = fw_build_ipv4_tcp(in, sizeof(in), 0, T4, U4, 40000, 80, BH_FW_TCP_SYN, 1, 0);
    assert(appliance_forward(&app3, &app3.trusted, &app3.untrusted, in, len,
                             110, out, sizeof(out), &r) == BH_FW_OK);
    assert(r.action == BH_FW_ACTION_DROP && !r.forwarded);
    bh_firewall_destroy(fresh);

    /* 8. Rule replacement preserves valid flow state. */
    len = fw_build_ipv4_tcp(in, sizeof(in), 0, T4, U4, 40000, 80, BH_FW_TCP_SYN, 1, 0);
    assert(appliance_forward(&app, &app.trusted, &app.untrusted, in, len, 200, out, sizeof(out), &r) == BH_FW_OK);
    assert(r.forwarded);
    bh_fw_packet_t pkt;
    assert(bh_firewall_classify_frame(in, len, 1, BH_FW_DIR_FORWARD, &pkt) == BH_FW_OK);
    bh_fw_flow_info_t fi;
    assert(bh_firewall_flow_lookup(fw, &pkt, 200, &fi) == BH_FW_OK);
    uint64_t flow_gen = fi.generation;
    uint32_t flow_count_before = bh_firewall_flow_count(fw);
    assert(flow_count_before >= 1);
    bh_fw_rule_t replacement[5];
    memset(replacement, 0, sizeof(replacement));
    /* copy base rules and add allow for UDP/123 */
    bh_fw_rule_t base[4];
    memset(base, 0, sizeof(base));
    base[0].priority = 10; base[0].action = BH_FW_ACTION_ACCEPT; base[0].direction = BH_FW_DIR_FORWARD;
    base[0].match_iface = true; base[0].iface_id = 1; base[0].match_vlan = true; base[0].vlan_id = 10;
    base[0].family = BH_FW_FAMILY_IPV4; base[0].match_proto = true; base[0].protocol = BH_FIREWALL_PROTO_TCP;
    base[0].match_dport = true; base[0].dport_min = 80; base[0].dport_max = 80;
    memcpy(replacement, base, sizeof(base[0]));
    replacement[1] = base[0];
    replacement[2] = base[0];
    replacement[3] = base[0];
    replacement[4].priority = 30;
    replacement[4].action = BH_FW_ACTION_ACCEPT;
    replacement[4].direction = BH_FW_DIR_FORWARD;
    replacement[4].family = BH_FW_FAMILY_IPV4;
    replacement[4].match_proto = true;
    replacement[4].protocol = BH_FIREWALL_PROTO_UDP;
    replacement[4].match_dport = true;
    replacement[4].dport_min = 123;
    replacement[4].dport_max = 123;
    assert(bh_firewall_load_rules(fw, replacement, 5) == BH_FW_OK);
    assert(bh_firewall_flow_lookup(fw, &pkt, 201, &fi) == BH_FW_OK);
    assert(fi.generation == flow_gen);
    assert(bh_firewall_flow_count(fw) == flow_count_before);
    /* New rule works immediately after replacement. */
    len = fw_build_ipv4_udp(in, sizeof(in), 0, T4, U4, 40000, 123, NULL, 0);
    assert(appliance_forward(&app, &app.trusted, &app.untrusted, in, len, 202, out, sizeof(out), &r) == BH_FW_OK);
    assert(r.forwarded);

    /* 9. Exhausted tables fail safely. */
    bh_fw_config_t tight;
    memset(&tight, 0, sizeof(tight));
    tight.max_rules = 1;
    tight.max_flows = 1;
    tight.enable_conntrack = true;
    bh_firewall_t *small = bh_firewall_create(&tight);
    assert(small);
    bh_fw_rule_t many[2];
    memset(many, 0, sizeof(many));
    many[0].priority = 1;
    many[0].action = BH_FW_ACTION_ACCEPT;
    many[0].direction = BH_FW_DIR_ANY;
    many[1].priority = 2;
    many[1].action = BH_FW_ACTION_ACCEPT;
    many[1].direction = BH_FW_DIR_ANY;
    assert(bh_firewall_load_rules(small, many, 2) == BH_FW_ERR_LIMIT);
    assert(bh_firewall_rule_count(small) == 0);
    assert(bh_firewall_load_rules(small, many, 1) == BH_FW_OK);
    appliance_t app4;
    appliance_init(&app4, small);
    len = fw_build_ipv4_tcp(in, sizeof(in), 0, T4, U4, 40000, 80, BH_FW_TCP_SYN, 1, 0);
    assert(appliance_forward(&app4, &app4.trusted, &app4.untrusted, in, len, 300, out, sizeof(out), &r) == BH_FW_OK);
    assert(r.forwarded);
    len = fw_build_ipv4_tcp(in, sizeof(in), 0, T4, U4, 40001, 80, BH_FW_TCP_SYN, 1, 0);
    assert(appliance_forward(&app4, &app4.trusted, &app4.untrusted, in, len, 301, out, sizeof(out), &r) == BH_FW_OK);
    assert(r.forwarded); /* flow exhaustion never changes the accept decision */
    assert(bh_firewall_flow_count(small) == 1);
    bh_fw_stats_t st;
    bh_firewall_get_stats(small, &st);
    assert(st.flow_exhausted == 1);
    bh_firewall_destroy(small);

    bh_firewall_destroy(fw);
    printf("PASS: virtual firewall appliance demonstration (all scenarios)\n");
}

int main(void) {
    test_appliance();
    printf("PASS: test_virtual_appliance (all)\n");
    return 0;
}
