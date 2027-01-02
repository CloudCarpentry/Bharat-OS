/* SPDX-License-Identifier: MIT */
#ifndef BH_FIREWALL_H
#define BH_FIREWALL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "bharat/packet/packet.h"

/*
 * BH-NET-P0-013A: bounded IPv4/IPv6 packet classification and firewall
 * policy engine.
 *
 * Design contract:
 *  - No allocation in the per-packet path.
 *  - All tables are bounded at create time.
 *  - New, unconfigured contexts use default-deny (DROP).
 *  - Malformed packets and unsupported IPv6 extension headers are rejected
 *    and are always dropped, never accepted.
 *  - Ordering is deterministic: rules are evaluated in ascending priority
 *    order (smaller number first); equal priorities keep load order.
 *  - Rule-table replacement is validated off-line and then swapped
 *    atomically. Flow state is preserved across replacement.
 *  - Rule statistics use evaluation-order index (0..rule_count-1).
 */

#define BH_FIREWALL_DEFAULT_MAX_RULES   256u
#define BH_FIREWALL_HARD_MAX_RULES      8192u
#define BH_FIREWALL_DEFAULT_MAX_FLOWS   1024u
#define BH_FIREWALL_HARD_MAX_FLOWS      65536u
#define BH_FIREWALL_DEFAULT_TCP_IDLE_MS 300000ULL
#define BH_FIREWALL_DEFAULT_UDP_IDLE_MS 30000ULL

#define BH_FIREWALL_PROTO_ICMP   1u
#define BH_FIREWALL_PROTO_TCP    6u
#define BH_FIREWALL_PROTO_UDP    17u
#define BH_FIREWALL_PROTO_ICMPV6 58u

#define BH_FW_TCP_FIN 0x01u
#define BH_FW_TCP_SYN 0x02u
#define BH_FW_TCP_RST 0x04u
#define BH_FW_TCP_PSH 0x08u
#define BH_FW_TCP_ACK 0x10u
#define BH_FW_TCP_URG 0x20u

typedef enum {
    BH_FW_OK = 0,
    BH_FW_ERR_INVALID = -1,
    BH_FW_ERR_NOMEM = -2,
    BH_FW_ERR_LIMIT = -3,
    BH_FW_ERR_RULE = -4,
    BH_FW_ERR_NO_SPACE = -5,
    BH_FW_ERR_NOT_FOUND = -6,
    BH_FW_ERR_MALFORMED = -7,
    BH_FW_ERR_UNSUPPORTED = -8,
    BH_FW_ERR_FLOW_LIMIT = -9
} bh_fw_status_t;

typedef enum {
    BH_FW_ACTION_DROP = 0,
    BH_FW_ACTION_ACCEPT = 1
} bh_fw_action_t;

typedef enum {
    BH_FW_DIR_INBOUND = 0,
    BH_FW_DIR_OUTBOUND = 1,
    BH_FW_DIR_FORWARD = 2,
    BH_FW_DIR_ANY = 3
} bh_fw_direction_t;

typedef enum {
    BH_FW_FAMILY_ANY = 0,
    BH_FW_FAMILY_IPV4 = 4,
    BH_FW_FAMILY_IPV6 = 6
} bh_fw_family_t;

typedef enum {
    BH_FW_FRAG_ANY = 0,
    BH_FW_FRAG_NON_FRAGMENT = 1,
    BH_FW_FRAG_FRAGMENT = 2
} bh_fw_fragment_mode_t;

typedef enum {
    BH_FW_FLOW_STATE_NEW = 0,
    BH_FW_FLOW_STATE_SYN_SEEN = 1,
    BH_FW_FLOW_STATE_SYN_ACK_SEEN = 2,
    BH_FW_FLOW_STATE_ESTABLISHED = 3,
    BH_FW_FLOW_STATE_UDP = 4
} bh_fw_flow_state_t;

/*
 * A validated packet classification. IPv4 addresses occupy bytes[0..3] in
 * network byte order and the remaining bytes are zero. length is the full
 * Layer-2 frame length in bytes.
 */
typedef struct {
    uint32_t iface_id;
    bh_fw_direction_t direction;
    bh_fw_family_t family;
    uint8_t src[16];
    uint8_t dst[16];
    uint8_t protocol;
    uint8_t icmp_type;
    uint8_t icmp_code;
    uint16_t sport;
    uint16_t dport;
    bool has_ports;
    bool has_icmp_type;
    uint16_t vlan_id;
    bool vlan_tagged;
    bool is_fragment;
    bool first_fragment;
    bool unsupported_ext;
    uint32_t tcp_seq;
    uint32_t tcp_ack;
    uint8_t tcp_flags;
    bool has_tcp;
    uint32_t length;
} bh_fw_packet_t;

typedef struct {
    uint32_t priority;
    bh_fw_action_t action;
    bh_fw_direction_t direction;

    bool match_iface;
    uint32_t iface_id;

    bool match_vlan;
    uint16_t vlan_id; /* 0 matches untagged frames */

    bh_fw_family_t family;
    bool match_src;
    uint8_t src[16];
    uint8_t src_prefix_len;
    bool match_dst;
    uint8_t dst[16];
    uint8_t dst_prefix_len;

    bool match_proto;
    uint8_t protocol;

    bool match_sport;
    uint16_t sport_min;
    uint16_t sport_max;
    bool match_dport;
    uint16_t dport_min;
    uint16_t dport_max;

    bool match_icmp_type;
    uint8_t icmp_type;

    bool match_length;
    uint32_t length_min;
    uint32_t length_max;

    bh_fw_fragment_mode_t fragment_mode;
} bh_fw_rule_t;

typedef struct {
    uint64_t packets;
    uint64_t bytes;
} bh_fw_rule_stats_t;

typedef struct {
    bh_fw_action_t action;
    bool matched_rule;
    bool default_policy;
    bool malformed;
    bool unsupported;
    uint32_t rule_index; /* evaluation-order index, UINT32_MAX if default */
    uint32_t rule_priority;
    uint64_t flow_generation;
    bool flow_new;
    bool flow_limit;
} bh_fw_result_t;

typedef struct {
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
    uint64_t created_ms;
    uint64_t last_ms;
    uint64_t packets_forward;
    uint64_t packets_reverse;
} bh_fw_flow_info_t;

typedef struct {
    void *ctx;
    void (*lock)(void *ctx);
    void (*unlock)(void *ctx);
} bh_fw_lock_ops_t;

/*
 * Extension point for future hardware packet-filter offload. The software
 * engine remains authoritative. A failed offload never widens policy: the
 * software table is still installed and the failure is counted.
 */
typedef struct {
    void *ctx;
    int (*begin)(void *ctx, uint32_t generation, uint32_t rule_count);
    int (*add)(void *ctx, const bh_fw_rule_t *rule, uint32_t eval_index);
    void (*commit)(void *ctx, uint32_t generation);
    void (*flush)(void *ctx);
} bh_fw_offload_ops_t;

typedef struct {
    uint32_t max_rules;
    uint32_t max_flows;
    uint32_t max_tcp_flows;
    uint32_t max_udp_flows;
    uint64_t tcp_idle_ms;
    uint64_t udp_idle_ms;
    bh_fw_action_t default_policy; /* zero-initialized is DROP */
    bool enable_conntrack;
    bh_fw_lock_ops_t lock_ops;
} bh_fw_config_t;

typedef struct {
    uint64_t packets;
    uint64_t accepted;
    uint64_t dropped;
    uint64_t malformed;
    uint64_t unsupported;
    uint64_t default_policy_hits;
    uint64_t rule_hits;
    uint64_t flow_created;
    uint64_t flow_expired;
    uint64_t flow_exhausted;
    uint64_t offload_errors;
    uint32_t rule_count;
    uint32_t rule_capacity;
    uint32_t rule_generation;
    uint32_t flow_count;
    uint32_t flow_capacity;
} bh_fw_stats_t;

struct bh_firewall_s;
typedef struct bh_firewall_s bh_firewall_t;

/* Context lifecycle */
bh_firewall_t *bh_firewall_create(const bh_fw_config_t *cfg);
void bh_firewall_destroy(bh_firewall_t *fw);

/* Validated rule loading and atomic replacement */
int bh_firewall_validate_rule(const bh_fw_rule_t *rule);
int bh_firewall_load_rules(bh_firewall_t *fw, const bh_fw_rule_t *rules, size_t count);
int bh_firewall_set_default_policy(bh_firewall_t *fw, bh_fw_action_t policy);
uint32_t bh_firewall_rule_count(const bh_firewall_t *fw);
int bh_firewall_get_rule_stats(const bh_firewall_t *fw, uint32_t eval_index,
                               bh_fw_rule_stats_t *out);

/* Packet classification */
int bh_firewall_classify_frame(const uint8_t *frame, size_t frame_len,
                               uint32_t iface_id, bh_fw_direction_t direction,
                               bh_fw_packet_t *out);

/* Filtering */
int bh_firewall_evaluate(bh_firewall_t *fw, const bh_fw_packet_t *pkt,
                         uint64_t now_ms, bh_fw_result_t *res);
int bh_firewall_process_frame(bh_firewall_t *fw, const uint8_t *frame,
                              size_t frame_len, uint32_t iface_id,
                              bh_fw_direction_t direction, uint64_t now_ms,
                              bh_fw_result_t *res);
int bh_firewall_process_packet(bh_firewall_t *fw, const packet_buf_t *pkt,
                               uint32_t iface_id, bh_fw_direction_t direction,
                               uint64_t now_ms, bh_fw_result_t *res);

/* Bounded connection tracking (TCP/UDP only) */
int bh_firewall_flow_lookup(bh_firewall_t *fw, const bh_fw_packet_t *pkt,
                            uint64_t now_ms, bh_fw_flow_info_t *out);
int bh_firewall_flow_age(bh_firewall_t *fw, uint64_t now_ms);
uint32_t bh_firewall_flow_count(const bh_firewall_t *fw);

/* Offload extension point and diagnostics */
int bh_firewall_set_offload(bh_firewall_t *fw, const bh_fw_offload_ops_t *ops);
void bh_firewall_get_stats(const bh_firewall_t *fw, bh_fw_stats_t *out);
void bh_firewall_reset_stats(bh_firewall_t *fw);
size_t bh_firewall_memory_per_rule(void);
size_t bh_firewall_memory_per_flow(void);

#endif /* BH_FIREWALL_H */
