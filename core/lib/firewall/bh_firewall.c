/* SPDX-License-Identifier: MIT */
#include "bh_firewall.h"
#include "vlan.h"

#include <stddef.h>
#include <limits.h>

void *calloc(size_t, size_t);
void free(void *);
void *memset(void *, int, size_t);
void *memcpy(void *, const void *, size_t);
int memcmp(const void *, const void *, size_t);

#define FW_ETH_P_IPV4   0x0800u
#define FW_ETH_P_IPV6   0x86DDu
#define FW_IPV4_MIN_HDR 20u
#define FW_IPV6_HDR_LEN 40u
#define FW_TCP_MIN_HDR  20u
#define FW_UDP_MIN_HDR  8u
#define FW_ICMP_MIN_HDR 4u

typedef struct {
    bh_fw_rule_t rule;
    uint64_t packets;
    uint64_t bytes;
} fw_rule_entry_t;

typedef struct {
    bool valid;
    uint64_t generation;
    bh_fw_family_t family;
    uint8_t protocol;
    bh_fw_flow_state_t state;
    uint8_t initiator[16];
    uint8_t responder[16];
    uint16_t initiator_port;
    uint16_t responder_port;
    uint32_t iface_id;
    uint16_t vlan_id;
    uint32_t tcp_init_seq;
    uint32_t tcp_resp_seq;
    uint64_t created_ms;
    uint64_t last_ms;
    uint64_t packets_forward;
    uint64_t packets_reverse;
} fw_flow_entry_t;

struct bh_firewall_s {
    bh_fw_config_t cfg;
    fw_rule_entry_t *rules;
    uint32_t rule_count;
    uint32_t rule_capacity;
    uint32_t rule_generation;
    fw_flow_entry_t *flows;
    uint32_t flow_count;
    uint64_t next_flow_generation;
    bh_fw_offload_ops_t offload;
    bh_fw_stats_t stats;
};

static inline uint16_t fw_rd16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static void fw_lock(const bh_firewall_t *fw) {
    if (fw && fw->cfg.lock_ops.lock) fw->cfg.lock_ops.lock(fw->cfg.lock_ops.ctx);
}

static void fw_unlock(const bh_firewall_t *fw) {
    if (fw && fw->cfg.lock_ops.unlock) fw->cfg.lock_ops.unlock(fw->cfg.lock_ops.ctx);
}

static uint32_t fw_family_bits(bh_fw_family_t family) {
    if (family == BH_FW_FAMILY_IPV4) return 32u;
    if (family == BH_FW_FAMILY_IPV6) return 128u;
    return 0u;
}

static uint32_t fw_family_bytes(bh_fw_family_t family) {
    if (family == BH_FW_FAMILY_IPV4) return 4u;
    if (family == BH_FW_FAMILY_IPV6) return 16u;
    return 0u;
}

int bh_firewall_validate_rule(const bh_fw_rule_t *rule) {
    if (!rule) return BH_FW_ERR_INVALID;
    if (rule->action != BH_FW_ACTION_DROP && rule->action != BH_FW_ACTION_ACCEPT) {
        return BH_FW_ERR_RULE;
    }
    if (rule->direction > BH_FW_DIR_ANY) return BH_FW_ERR_RULE;
    if (rule->family != BH_FW_FAMILY_ANY &&
        rule->family != BH_FW_FAMILY_IPV4 &&
        rule->family != BH_FW_FAMILY_IPV6) {
        return BH_FW_ERR_RULE;
    }
    if (rule->fragment_mode != BH_FW_FRAG_ANY &&
        rule->fragment_mode != BH_FW_FRAG_NON_FRAGMENT &&
        rule->fragment_mode != BH_FW_FRAG_FRAGMENT) {
        return BH_FW_ERR_RULE;
    }
    if (rule->match_vlan && rule->vlan_id > BH_VLAN_VID_MAX) return BH_FW_ERR_RULE;
    if (rule->match_src || rule->match_dst) {
        if (rule->family == BH_FW_FAMILY_ANY) return BH_FW_ERR_RULE;
    }
    if (rule->match_src) {
        if (rule->src_prefix_len > fw_family_bits(rule->family)) return BH_FW_ERR_RULE;
        uint32_t n = fw_family_bytes(rule->family);
        for (uint32_t i = n; i < 16u; i++) {
            if (rule->src[i] != 0) return BH_FW_ERR_RULE;
        }
    }
    if (rule->match_dst) {
        if (rule->dst_prefix_len > fw_family_bits(rule->family)) return BH_FW_ERR_RULE;
        uint32_t n = fw_family_bytes(rule->family);
        for (uint32_t i = n; i < 16u; i++) {
            if (rule->dst[i] != 0) return BH_FW_ERR_RULE;
        }
    }
    if (rule->match_sport && rule->sport_min > rule->sport_max) return BH_FW_ERR_RULE;
    if (rule->match_dport && rule->dport_min > rule->dport_max) return BH_FW_ERR_RULE;
    if (rule->match_icmp_type) {
        if (!rule->match_proto) return BH_FW_ERR_RULE;
        if (rule->protocol != BH_FIREWALL_PROTO_ICMP &&
            rule->protocol != BH_FIREWALL_PROTO_ICMPV6) {
            return BH_FW_ERR_RULE;
        }
    }
    if (rule->match_length && rule->length_min > rule->length_max) return BH_FW_ERR_RULE;
    return BH_FW_OK;
}

bh_firewall_t *bh_firewall_create(const bh_fw_config_t *cfg) {
    bh_firewall_t *fw = (bh_firewall_t *)calloc(1, sizeof(*fw));
    if (!fw) return NULL;

    if (cfg) {
        fw->cfg = *cfg;
    } else {
        fw->cfg.default_policy = BH_FW_ACTION_DROP;
        fw->cfg.enable_conntrack = true;
    }
    if (fw->cfg.max_rules == 0) fw->cfg.max_rules = BH_FIREWALL_DEFAULT_MAX_RULES;
    if (fw->cfg.max_flows == 0) fw->cfg.max_flows = BH_FIREWALL_DEFAULT_MAX_FLOWS;
    if (fw->cfg.max_rules > BH_FIREWALL_HARD_MAX_RULES ||
        fw->cfg.max_flows > BH_FIREWALL_HARD_MAX_FLOWS) {
        free(fw);
        return NULL;
    }
    if (fw->cfg.max_flows > 0) {
        if (fw->cfg.max_tcp_flows == 0) fw->cfg.max_tcp_flows = fw->cfg.max_flows;
        if (fw->cfg.max_udp_flows == 0) fw->cfg.max_udp_flows = fw->cfg.max_flows;
        if (fw->cfg.max_tcp_flows > fw->cfg.max_flows ||
            fw->cfg.max_udp_flows > fw->cfg.max_flows) {
            free(fw);
            return NULL;
        }
    }
    if (fw->cfg.tcp_idle_ms == 0) fw->cfg.tcp_idle_ms = BH_FIREWALL_DEFAULT_TCP_IDLE_MS;
    if (fw->cfg.udp_idle_ms == 0) fw->cfg.udp_idle_ms = BH_FIREWALL_DEFAULT_UDP_IDLE_MS;
    if (fw->cfg.default_policy != BH_FW_ACTION_DROP &&
        fw->cfg.default_policy != BH_FW_ACTION_ACCEPT) {
        free(fw);
        return NULL;
    }

    fw->rule_capacity = fw->cfg.max_rules;
    fw->rules = (fw_rule_entry_t *)calloc(fw->rule_capacity, sizeof(fw_rule_entry_t));
    if (!fw->rules) {
        free(fw);
        return NULL;
    }
    if (fw->cfg.max_flows > 0) {
        fw->flows = (fw_flow_entry_t *)calloc(fw->cfg.max_flows, sizeof(fw_flow_entry_t));
        if (!fw->flows) {
            free(fw->rules);
            free(fw);
            return NULL;
        }
    }
    fw->next_flow_generation = 1;
    return fw;
}

void bh_firewall_destroy(bh_firewall_t *fw) {
    if (!fw) return;
    if (fw->offload.flush) fw->offload.flush(fw->offload.ctx);
    free(fw->rules);
    free(fw->flows);
    free(fw);
}

static void fw_rule_sort(fw_rule_entry_t *entries, uint32_t count) {
    /* Stable insertion sort on priority; load order breaks ties. */
    for (uint32_t i = 1; i < count; i++) {
        fw_rule_entry_t key = entries[i];
        uint32_t j = i;
        while (j > 0 && entries[j - 1].rule.priority > key.rule.priority) {
            entries[j] = entries[j - 1];
            j--;
        }
        entries[j] = key;
    }
}

int bh_firewall_load_rules(bh_firewall_t *fw, const bh_fw_rule_t *rules, size_t count) {
    if (!fw) return BH_FW_ERR_INVALID;
    if (count > 0 && !rules) return BH_FW_ERR_INVALID;
    if (count > fw->cfg.max_rules) return BH_FW_ERR_LIMIT;
    if (count > UINT32_MAX) return BH_FW_ERR_LIMIT;

    for (size_t i = 0; i < count; i++) {
        int rc = bh_firewall_validate_rule(&rules[i]);
        if (rc != BH_FW_OK) return rc;
    }

    fw_rule_entry_t *next = NULL;
    if (count > 0) {
        next = (fw_rule_entry_t *)calloc(count, sizeof(fw_rule_entry_t));
        if (!next) return BH_FW_ERR_NOMEM;
        for (size_t i = 0; i < count; i++) {
            next[i].rule = rules[i];
            next[i].packets = 0;
            next[i].bytes = 0;
        }
        fw_rule_sort(next, (uint32_t)count);
    }

    fw_lock(fw);
    fw_rule_entry_t *old = fw->rules;
    fw->rules = next;
    fw->rule_count = (uint32_t)count;
    fw->rule_generation++;
    if (fw->rule_generation == 0) fw->rule_generation = 1;
    uint32_t gen = fw->rule_generation;
    uint32_t active_count = fw->rule_count;
    int offload_rc = 0;
    fw_rule_entry_t *active = fw->rules;
    if (fw->offload.begin || fw->offload.add) {
        if (fw->offload.begin) {
            offload_rc = fw->offload.begin(fw->offload.ctx, gen, active_count);
        }
        if (offload_rc == 0 && fw->offload.add) {
            for (uint32_t i = 0; i < active_count; i++) {
                offload_rc = fw->offload.add(fw->offload.ctx, &active[i].rule, i);
                if (offload_rc != 0) break;
            }
        }
        if (offload_rc == 0 && fw->offload.commit) {
            fw->offload.commit(fw->offload.ctx, gen);
        } else if (offload_rc != 0) {
            fw->stats.offload_errors++;
            if (fw->offload.flush) fw->offload.flush(fw->offload.ctx);
        }
    }
    fw_unlock(fw);
    free(old);
    return BH_FW_OK;
}

int bh_firewall_set_default_policy(bh_firewall_t *fw, bh_fw_action_t policy) {
    if (!fw) return BH_FW_ERR_INVALID;
    if (policy != BH_FW_ACTION_DROP && policy != BH_FW_ACTION_ACCEPT) {
        return BH_FW_ERR_INVALID;
    }
    fw_lock(fw);
    fw->cfg.default_policy = policy;
    fw_unlock(fw);
    return BH_FW_OK;
}

uint32_t bh_firewall_rule_count(const bh_firewall_t *fw) {
    if (!fw) return 0;
    return fw->rule_count;
}

int bh_firewall_get_rule_stats(const bh_firewall_t *fw, uint32_t eval_index,
                               bh_fw_rule_stats_t *out) {
    if (!fw || !out) return BH_FW_ERR_INVALID;
    if (eval_index >= fw->rule_count) return BH_FW_ERR_NOT_FOUND;
    out->packets = fw->rules[eval_index].packets;
    out->bytes = fw->rules[eval_index].bytes;
    return BH_FW_OK;
}

/* ---------- Packet classification ---------- */

static int fw_parse_l4(bh_fw_packet_t *out, const uint8_t *frame, size_t l4_off,
                       size_t l4_len, bool allow_transport) {
    out->has_ports = false;
    out->has_icmp_type = false;
    out->has_tcp = false;
    if (!allow_transport) return BH_FW_OK;

    if (out->protocol == BH_FIREWALL_PROTO_TCP) {
        if (l4_len < FW_TCP_MIN_HDR) return BH_FW_ERR_MALFORMED;
        out->sport = fw_rd16(frame + l4_off);
        out->dport = fw_rd16(frame + l4_off + 2);
        out->tcp_seq = ((uint32_t)fw_rd16(frame + l4_off + 4) << 16) |
                       fw_rd16(frame + l4_off + 6);
        out->tcp_ack = ((uint32_t)fw_rd16(frame + l4_off + 8) << 16) |
                       fw_rd16(frame + l4_off + 10);
        out->tcp_flags = (uint8_t)(frame[l4_off + 13] & 0x3Fu);
        out->has_ports = true;
        out->has_tcp = true;
    } else if (out->protocol == BH_FIREWALL_PROTO_UDP) {
        if (l4_len < FW_UDP_MIN_HDR) return BH_FW_ERR_MALFORMED;
        out->sport = fw_rd16(frame + l4_off);
        out->dport = fw_rd16(frame + l4_off + 2);
        out->has_ports = true;
    } else if (out->protocol == BH_FIREWALL_PROTO_ICMP ||
               out->protocol == BH_FIREWALL_PROTO_ICMPV6) {
        if (out->family == BH_FW_FAMILY_IPV4 &&
            out->protocol != BH_FIREWALL_PROTO_ICMP) return BH_FW_OK;
        if (out->family == BH_FW_FAMILY_IPV6 &&
            out->protocol != BH_FIREWALL_PROTO_ICMPV6) return BH_FW_OK;
        if (l4_len < FW_ICMP_MIN_HDR) return BH_FW_ERR_MALFORMED;
        out->icmp_type = frame[l4_off];
        out->icmp_code = frame[l4_off + 1];
        out->has_icmp_type = true;
    }
    return BH_FW_OK;
}

static int fw_parse_ipv4(const uint8_t *frame, size_t frame_len, size_t off,
                         bh_fw_packet_t *out) {
    if (off + FW_IPV4_MIN_HDR > frame_len) return BH_FW_ERR_MALFORMED;
    const uint8_t *h = frame + off;
    uint8_t version = (uint8_t)(h[0] >> 4);
    size_t ihl = (size_t)(h[0] & 0x0Fu) * 4u;
    if (version != 4u || ihl < FW_IPV4_MIN_HDR) return BH_FW_ERR_MALFORMED;
    if (off + ihl > frame_len) return BH_FW_ERR_MALFORMED;
    size_t total_len = fw_rd16(h + 2);
    if (total_len < ihl || off + total_len > frame_len) return BH_FW_ERR_MALFORMED;

    out->family = BH_FW_FAMILY_IPV4;
    out->protocol = h[9];
    memcpy(out->src, h + 12, 4);
    memcpy(out->dst, h + 16, 4);

    uint16_t frag = fw_rd16(h + 6);
    bool mf = (frag & 0x2000u) != 0;
    uint16_t frag_off = (uint16_t)((frag & 0x1FFFu) * 8u);
    out->is_fragment = mf || frag_off != 0;
    out->first_fragment = out->is_fragment && frag_off == 0;
    if (out->is_fragment && frag_off != 0) {
        /* Non-first fragment: no Layer-4 header is present. */
        return BH_FW_OK;
    }
    size_t l4_off = off + ihl;
    size_t l4_len = total_len - ihl;
    return fw_parse_l4(out, frame, l4_off, l4_len, true);
}

static int fw_parse_ipv6(const uint8_t *frame, size_t frame_len, size_t off,
                         bh_fw_packet_t *out) {
    if (off + FW_IPV6_HDR_LEN > frame_len) return BH_FW_ERR_MALFORMED;
    const uint8_t *h = frame + off;
    if ((h[0] >> 4) != 6u) return BH_FW_ERR_MALFORMED;
    size_t payload_len = fw_rd16(h + 4);
    if (off + FW_IPV6_HDR_LEN + payload_len > frame_len) return BH_FW_ERR_MALFORMED;

    out->family = BH_FW_FAMILY_IPV6;
    memcpy(out->src, h + 8, 16);
    memcpy(out->dst, h + 24, 16);

    uint8_t nh = h[6];
    size_t cur = off + FW_IPV6_HDR_LEN;
    size_t remain = payload_len;
    uint32_t ext_count = 0;
    bool saw_fragment = false;
    bool non_first_fragment = false;

    for (;;) {
        if (nh == 0u || nh == 43u || nh == 60u) {
            if (++ext_count > 4u) return BH_FW_ERR_UNSUPPORTED;
            if (remain < 8u) return BH_FW_ERR_MALFORMED;
            uint8_t next = frame[cur];
            size_t ext_len = ((size_t)frame[cur + 1] + 1u) * 8u;
            if (ext_len > remain) return BH_FW_ERR_MALFORMED;
            cur += ext_len;
            remain -= ext_len;
            nh = next;
        } else if (nh == 44u) { /* Fragment header */
            if (saw_fragment) return BH_FW_ERR_MALFORMED;
            saw_fragment = true;
            if (remain < 8u) return BH_FW_ERR_MALFORMED;
            uint8_t next = frame[cur];
            uint16_t frag_field = fw_rd16(frame + cur + 2);
            uint16_t frag_off = (uint16_t)(frag_field & 0xFFF8u);
            cur += 8u;
            remain -= 8u;
            nh = next;
            if (frag_off != 0) {
                out->is_fragment = true;
                out->first_fragment = false;
                non_first_fragment = true;
                break;
            }
            out->is_fragment = true;
            out->first_fragment = true;
        } else if (nh == 51u) { /* Authentication header */
            if (++ext_count > 4u) return BH_FW_ERR_UNSUPPORTED;
            if (remain < 8u) return BH_FW_ERR_MALFORMED;
            uint8_t next = frame[cur];
            size_t ext_len = ((size_t)frame[cur + 1] + 2u) * 4u;
            if (ext_len < 8u || ext_len > remain) return BH_FW_ERR_MALFORMED;
            cur += ext_len;
            remain -= ext_len;
            nh = next;
        } else if (nh == 50u || nh == 59u) {
            /* ESP and No Next Header are rejected: fail closed. */
            return BH_FW_ERR_UNSUPPORTED;
        } else {
            break;
        }
    }
    out->protocol = nh;
    if (non_first_fragment) return BH_FW_OK;
    return fw_parse_l4(out, frame, cur, remain, true);
}

int bh_firewall_classify_frame(const uint8_t *frame, size_t frame_len,
                               uint32_t iface_id, bh_fw_direction_t direction,
                               bh_fw_packet_t *out) {
    if (!frame || !out) return BH_FW_ERR_INVALID;
    if (direction > BH_FW_DIR_FORWARD) return BH_FW_ERR_INVALID;
    if (frame_len < 14u) return BH_FW_ERR_MALFORMED;

    memset(out, 0, sizeof(*out));
    out->iface_id = iface_id;
    out->direction = direction;
    out->length = (frame_len > UINT32_MAX) ? UINT32_MAX : (uint32_t)frame_len;

    bh_vlan_tag_t tag;
    uint16_t ethertype = 0;
    size_t payload_off = 0;
    bh_vlan_parse_result_t pr = bh_vlan_parse_frame(frame, frame_len, &tag,
                                                    &ethertype, &payload_off);
    if (pr == BH_VLAN_PARSE_MALFORMED || pr == BH_VLAN_PARSE_NESTED_TAG ||
        pr == BH_VLAN_PARSE_BAD_VID || pr == BH_VLAN_PARSE_BAD_TPID) {
        return BH_FW_ERR_MALFORMED;
    }
    if (pr == BH_VLAN_PARSE_TAGGED) {
        out->vlan_id = bh_vlan_get_vid(tag.tci);
        out->vlan_tagged = true;
    } else {
        out->vlan_id = 0;
        out->vlan_tagged = false;
    }
    if (payload_off > frame_len) return BH_FW_ERR_MALFORMED;

    int rc;
    if (ethertype == FW_ETH_P_IPV4) {
        rc = fw_parse_ipv4(frame, frame_len, payload_off, out);
    } else if (ethertype == FW_ETH_P_IPV6) {
        rc = fw_parse_ipv6(frame, frame_len, payload_off, out);
    } else {
        out->family = BH_FW_FAMILY_ANY;
        return BH_FW_ERR_UNSUPPORTED;
    }
    if (rc == BH_FW_ERR_UNSUPPORTED) out->unsupported_ext = true;
    return rc;
}

/* ---------- Rule matching ---------- */

static bool fw_prefix_match(const uint8_t *a, const uint8_t *b, uint8_t bits) {
    uint32_t full = (uint32_t)bits / 8u;
    uint32_t rem = (uint32_t)bits % 8u;
    for (uint32_t i = 0; i < full; i++) {
        if (a[i] != b[i]) return false;
    }
    if (rem != 0) {
        uint8_t mask = (uint8_t)(0xFFu << (8u - rem));
        if ((a[full] & mask) != (b[full] & mask)) return false;
    }
    return true;
}

static bool fw_rule_matches(const bh_fw_rule_t *r, const bh_fw_packet_t *p) {
    if (r->direction != BH_FW_DIR_ANY && r->direction != p->direction) return false;
    if (r->match_iface && r->iface_id != p->iface_id) return false;
    if (r->match_vlan && r->vlan_id != p->vlan_id) return false;
    if (r->family != BH_FW_FAMILY_ANY && r->family != p->family) return false;
    if (r->match_src && !fw_prefix_match(p->src, r->src, r->src_prefix_len)) return false;
    if (r->match_dst && !fw_prefix_match(p->dst, r->dst, r->dst_prefix_len)) return false;
    if (r->match_proto && r->protocol != p->protocol) return false;
    if (r->match_sport) {
        if (!p->has_ports) return false;
        if (p->sport < r->sport_min || p->sport > r->sport_max) return false;
    }
    if (r->match_dport) {
        if (!p->has_ports) return false;
        if (p->dport < r->dport_min || p->dport > r->dport_max) return false;
    }
    if (r->match_icmp_type) {
        if (!p->has_icmp_type) return false;
        if (p->icmp_type != r->icmp_type) return false;
    }
    if (r->match_length) {
        if (p->length < r->length_min || p->length > r->length_max) return false;
    }
    if (r->fragment_mode == BH_FW_FRAG_NON_FRAGMENT && p->is_fragment) return false;
    if (r->fragment_mode == BH_FW_FRAG_FRAGMENT && !p->is_fragment) return false;
    return true;
}

/* ---------- Connection tracking ---------- */

static bool fw_flow_expired(const bh_fw_config_t *cfg, const fw_flow_entry_t *f,
                            uint64_t now_ms) {
    uint64_t idle = (f->protocol == BH_FIREWALL_PROTO_TCP) ? cfg->tcp_idle_ms
                                                            : cfg->udp_idle_ms;
    if (now_ms < f->last_ms) return false;
    return (now_ms - f->last_ms) >= idle;
}

static uint32_t fw_flow_expire_locked(bh_firewall_t *fw, uint64_t now_ms) {
    uint32_t removed = 0;
    if (!fw->flows) return 0;
    for (uint32_t i = 0; i < fw->cfg.max_flows; i++) {
        fw_flow_entry_t *f = &fw->flows[i];
        if (f->valid && fw_flow_expired(&fw->cfg, f, now_ms)) {
            f->valid = false;
            fw->flow_count--;
            fw->stats.flow_expired++;
            removed++;
        }
    }
    return removed;
}

static bool fw_flow_tuple_eq(const fw_flow_entry_t *f, const bh_fw_packet_t *p,
                             bool reverse) {
    if ((uint8_t)f->family != (uint8_t)p->family) return false;
    if (f->protocol != p->protocol) return false;
    uint32_t n = fw_family_bytes(p->family);
    if (n == 0) return false;
    if (!p->has_ports) return false;
    if (!reverse) {
        if (p->sport != f->initiator_port || p->dport != f->responder_port) return false;
        return memcmp(p->src, f->initiator, n) == 0 &&
               memcmp(p->dst, f->responder, n) == 0;
    }
    if (p->sport != f->responder_port || p->dport != f->initiator_port) return false;
    return memcmp(p->src, f->responder, n) == 0 &&
           memcmp(p->dst, f->initiator, n) == 0;
}

static fw_flow_entry_t *fw_flow_find_locked(bh_firewall_t *fw,
                                            const bh_fw_packet_t *pkt,
                                            bool *reverse_out) {
    if (!fw->flows) return NULL;
    for (uint32_t i = 0; i < fw->cfg.max_flows; i++) {
        fw_flow_entry_t *f = &fw->flows[i];
        if (!f->valid) continue;
        if (fw_flow_tuple_eq(f, pkt, false)) {
            *reverse_out = false;
            return f;
        }
        if (fw_flow_tuple_eq(f, pkt, true)) {
            *reverse_out = true;
            return f;
        }
    }
    return NULL;
}

static void fw_flow_tcp_advance(fw_flow_entry_t *f, const bh_fw_packet_t *p,
                                bool reverse) {
    bool syn = (p->tcp_flags & BH_FW_TCP_SYN) != 0;
    bool ack = (p->tcp_flags & BH_FW_TCP_ACK) != 0;
    if (!reverse) {
        if (f->state == BH_FW_FLOW_STATE_SYN_ACK_SEEN) {
            if (ack && !syn && p->tcp_ack == (uint32_t)(f->tcp_resp_seq + 1u)) {
                f->state = BH_FW_FLOW_STATE_ESTABLISHED;
            }
        }
        return;
    }
    if (f->state == BH_FW_FLOW_STATE_SYN_SEEN) {
        if (syn && ack && p->tcp_ack == (uint32_t)(f->tcp_init_seq + 1u)) {
            f->tcp_resp_seq = p->tcp_seq;
            f->state = BH_FW_FLOW_STATE_SYN_ACK_SEEN;
        }
    }
}

static int fw_flow_update_locked(bh_firewall_t *fw, const bh_fw_packet_t *pkt,
                                 uint64_t now_ms, uint64_t *gen_out,
                                 bool *new_out, bool *limit_out) {
    *gen_out = 0;
    *new_out = false;
    *limit_out = false;
    if (!fw->cfg.enable_conntrack || !fw->flows) return BH_FW_OK;
    if (pkt->family != BH_FW_FAMILY_IPV4 && pkt->family != BH_FW_FAMILY_IPV6) {
        return BH_FW_OK;
    }
    if (pkt->protocol != BH_FIREWALL_PROTO_TCP &&
        pkt->protocol != BH_FIREWALL_PROTO_UDP) return BH_FW_OK;
    if (!pkt->has_ports) return BH_FW_OK;

    fw_flow_expire_locked(fw, now_ms);

    bool reverse = false;
    fw_flow_entry_t *f = fw_flow_find_locked(fw, pkt, &reverse);
    if (f) {
        if (reverse) f->packets_reverse++;
        else f->packets_forward++;
        f->last_ms = now_ms;
        if (f->protocol == BH_FIREWALL_PROTO_TCP) fw_flow_tcp_advance(f, pkt, reverse);
        *gen_out = f->generation;
        return BH_FW_OK;
    }

    uint64_t proto_limit = (pkt->protocol == BH_FIREWALL_PROTO_TCP)
                               ? fw->cfg.max_tcp_flows
                               : fw->cfg.max_udp_flows;
    uint32_t proto_count = 0;
    uint32_t free_slot = UINT32_MAX;
    for (uint32_t i = 0; i < fw->cfg.max_flows; i++) {
        if (!fw->flows[i].valid) {
            if (free_slot == UINT32_MAX) free_slot = i;
        } else if (fw->flows[i].protocol == pkt->protocol) {
            proto_count++;
        }
    }
    if (fw->flow_count >= fw->cfg.max_flows || proto_count >= proto_limit ||
        free_slot == UINT32_MAX) {
        fw->stats.flow_exhausted++;
        *limit_out = true;
        return BH_FW_ERR_FLOW_LIMIT;
    }

    f = &fw->flows[free_slot];
    memset(f, 0, sizeof(*f));
    f->valid = true;
    f->generation = fw->next_flow_generation++;
    if (fw->next_flow_generation == 0) fw->next_flow_generation = 1;
    if (f->generation == 0) f->generation = fw->next_flow_generation++;
    f->family = pkt->family;
    f->protocol = pkt->protocol;
    uint32_t n = fw_family_bytes(pkt->family);
    memcpy(f->initiator, pkt->src, n);
    memcpy(f->responder, pkt->dst, n);
    f->initiator_port = pkt->sport;
    f->responder_port = pkt->dport;
    f->iface_id = pkt->iface_id;
    f->vlan_id = pkt->vlan_id;
    f->created_ms = now_ms;
    f->last_ms = now_ms;
    f->packets_forward = 1;
    if (pkt->protocol == BH_FIREWALL_PROTO_UDP) {
        f->state = BH_FW_FLOW_STATE_UDP;
    } else {
        bool syn = (pkt->tcp_flags & BH_FW_TCP_SYN) != 0;
        bool ack = (pkt->tcp_flags & BH_FW_TCP_ACK) != 0;
        if (syn && !ack) {
            f->state = BH_FW_FLOW_STATE_SYN_SEEN;
            f->tcp_init_seq = pkt->tcp_seq;
        } else {
            /* An ACK flag alone does not make a TCP flow established. */
            f->state = BH_FW_FLOW_STATE_NEW;
        }
    }
    fw->flow_count++;
    fw->stats.flow_created++;
    *gen_out = f->generation;
    *new_out = true;
    return BH_FW_OK;
}

/* ---------- Evaluation ---------- */

int bh_firewall_evaluate(bh_firewall_t *fw, const bh_fw_packet_t *pkt,
                         uint64_t now_ms, bh_fw_result_t *res) {
    if (!fw || !pkt || !res) return BH_FW_ERR_INVALID;
    if (pkt->direction > BH_FW_DIR_FORWARD) return BH_FW_ERR_INVALID;
    if (pkt->family != BH_FW_FAMILY_IPV4 && pkt->family != BH_FW_FAMILY_IPV6) {
        return BH_FW_ERR_INVALID;
    }

    memset(res, 0, sizeof(*res));
    res->rule_index = UINT32_MAX;
    res->action = BH_FW_ACTION_DROP;

    fw_lock(fw);
    fw->stats.packets++;
    bool accepted = false;
    bool matched = false;
    uint32_t matched_index = UINT32_MAX;
    for (uint32_t i = 0; i < fw->rule_count; i++) {
        fw_rule_entry_t *e = &fw->rules[i];
        if (!fw_rule_matches(&e->rule, pkt)) continue;
        matched = true;
        matched_index = i;
        e->packets++;
        e->bytes += pkt->length;
        fw->stats.rule_hits++;
        accepted = (e->rule.action == BH_FW_ACTION_ACCEPT);
        break;
    }
    if (!matched) {
        fw->stats.default_policy_hits++;
        accepted = (fw->cfg.default_policy == BH_FW_ACTION_ACCEPT);
    }
    res->action = accepted ? BH_FW_ACTION_ACCEPT : BH_FW_ACTION_DROP;
    res->matched_rule = matched;
    res->default_policy = !matched;
    res->rule_index = matched_index;
    if (matched) res->rule_priority = fw->rules[matched_index].rule.priority;
    if (accepted) fw->stats.accepted++;
    else fw->stats.dropped++;

    if (accepted) {
        int rc = fw_flow_update_locked(fw, pkt, now_ms, &res->flow_generation,
                                       &res->flow_new, &res->flow_limit);
        (void)rc; /* flow limit never changes the filtering decision */
    }
    fw_unlock(fw);
    return BH_FW_OK;
}

int bh_firewall_process_frame(bh_firewall_t *fw, const uint8_t *frame,
                              size_t frame_len, uint32_t iface_id,
                              bh_fw_direction_t direction, uint64_t now_ms,
                              bh_fw_result_t *res) {
    if (!fw || !res) return BH_FW_ERR_INVALID;
    memset(res, 0, sizeof(*res));
    res->rule_index = UINT32_MAX;
    res->action = BH_FW_ACTION_DROP;

    bh_fw_packet_t pkt;
    int rc = bh_firewall_classify_frame(frame, frame_len, iface_id, direction, &pkt);
    if (rc != BH_FW_OK) {
        fw_lock(fw);
        fw->stats.packets++;
        fw->stats.dropped++;
        if (rc == BH_FW_ERR_UNSUPPORTED) {
            fw->stats.unsupported++;
            res->unsupported = true;
        } else {
            fw->stats.malformed++;
            res->malformed = true;
        }
        fw_unlock(fw);
        return rc;
    }
    return bh_firewall_evaluate(fw, &pkt, now_ms, res);
}

int bh_firewall_process_packet(bh_firewall_t *fw, const packet_buf_t *pkt,
                               uint32_t iface_id, bh_fw_direction_t direction,
                               uint64_t now_ms, bh_fw_result_t *res) {
    if (!fw || !pkt || !res) return BH_FW_ERR_INVALID;
    if (!pkt->data || pkt->data_len == 0) {
        memset(res, 0, sizeof(*res));
        res->rule_index = UINT32_MAX;
        res->action = BH_FW_ACTION_DROP;
        res->malformed = true;
        fw_lock(fw);
        fw->stats.packets++;
        fw->stats.dropped++;
        fw->stats.malformed++;
        fw_unlock(fw);
        return BH_FW_ERR_MALFORMED;
    }
    return bh_firewall_process_frame(fw, pkt->data, pkt->data_len, iface_id,
                                     direction, now_ms, res);
}

/* ---------- Public flow API ---------- */

int bh_firewall_flow_lookup(bh_firewall_t *fw, const bh_fw_packet_t *pkt,
                            uint64_t now_ms, bh_fw_flow_info_t *out) {
    if (!fw || !pkt || !out) return BH_FW_ERR_INVALID;
    if (!fw->flows) return BH_FW_ERR_NOT_FOUND;
    fw_lock(fw);
    fw_flow_expire_locked(fw, now_ms);
    bool reverse = false;
    fw_flow_entry_t *f = fw_flow_find_locked(fw, pkt, &reverse);
    if (!f) {
        fw_unlock(fw);
        return BH_FW_ERR_NOT_FOUND;
    }
    memset(out, 0, sizeof(*out));
    out->generation = f->generation;
    out->family = f->family;
    out->protocol = f->protocol;
    out->state = f->state;
    memcpy(out->initiator, f->initiator, 16);
    memcpy(out->responder, f->responder, 16);
    out->initiator_port = f->initiator_port;
    out->responder_port = f->responder_port;
    out->iface_id = f->iface_id;
    out->vlan_id = f->vlan_id;
    out->created_ms = f->created_ms;
    out->last_ms = f->last_ms;
    out->packets_forward = f->packets_forward;
    out->packets_reverse = f->packets_reverse;
    fw_unlock(fw);
    return BH_FW_OK;
}

int bh_firewall_flow_age(bh_firewall_t *fw, uint64_t now_ms) {
    if (!fw) return BH_FW_ERR_INVALID;
    fw_lock(fw);
    uint32_t removed = fw_flow_expire_locked(fw, now_ms);
    fw_unlock(fw);
    return (int)removed;
}

uint32_t bh_firewall_flow_count(const bh_firewall_t *fw) {
    if (!fw) return 0;
    return fw->flow_count;
}

/* ---------- Offload extension point and diagnostics ---------- */

int bh_firewall_set_offload(bh_firewall_t *fw, const bh_fw_offload_ops_t *ops) {
    if (!fw) return BH_FW_ERR_INVALID;
    fw_lock(fw);
    if (ops) fw->offload = *ops;
    else memset(&fw->offload, 0, sizeof(fw->offload));
    fw_unlock(fw);
    return BH_FW_OK;
}

void bh_firewall_get_stats(const bh_firewall_t *fw, bh_fw_stats_t *out) {
    if (!fw || !out) return;
    *out = fw->stats;
    out->rule_count = fw->rule_count;
    out->rule_capacity = fw->rule_capacity;
    out->rule_generation = fw->rule_generation;
    out->flow_count = fw->flow_count;
    out->flow_capacity = fw->cfg.max_flows;
}

void bh_firewall_reset_stats(bh_firewall_t *fw) {
    if (!fw) return;
    fw_lock(fw);
    uint32_t flow_count = fw->flow_count;
    memset(&fw->stats, 0, sizeof(fw->stats));
    fw->stats.flow_created = 0;
    (void)flow_count;
    fw_unlock(fw);
}

size_t bh_firewall_memory_per_rule(void) {
    return sizeof(fw_rule_entry_t);
}

size_t bh_firewall_memory_per_flow(void) {
    return sizeof(fw_flow_entry_t);
}
