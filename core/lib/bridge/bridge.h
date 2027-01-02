/* SPDX-License-Identifier: MIT */
#ifndef BH_BRIDGE_H
#define BH_BRIDGE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "vlan.h"
#include "bharat/packet/packet.h"

#define BH_BRIDGE_DEFAULT_MAX_PORTS   16u
#define BH_BRIDGE_DEFAULT_MAX_FDB     256u
#define BH_BRIDGE_DEFAULT_AGEING_MS   300000ULL
#define BH_BRIDGE_DEFAULT_FLOOD       16u

#define BH_BRIDGE_OK                  0
#define BH_BRIDGE_ERR_INVALID        -1
#define BH_BRIDGE_ERR_NO_SPACE       -2
#define BH_BRIDGE_ERR_NOT_FOUND      -3
#define BH_BRIDGE_ERR_PORT_EXISTS    -4
#define BH_BRIDGE_ERR_PORT_MISSING   -5
#define BH_BRIDGE_ERR_BAD_VID        -6
#define BH_BRIDGE_ERR_PORT_MODE      -8
#define BH_BRIDGE_ERR_EXHAUSTED      -7

typedef struct {
    uint32_t max_ports;
    uint32_t max_fdb_entries;
    uint64_t ageing_time_ms;
    uint32_t max_flood_ports;
} bh_bridge_config_t;

typedef struct {
    uint8_t mac[6];
    uint16_t vlan_id;
    uint32_t port_id;
    uint64_t last_seen_ms;
    bool static_entry;
    bool valid;
} bh_bridge_fdb_entry_t;

typedef struct {
    uint32_t port_id;
    bool enabled;
    bh_vlan_port_t vlan_port;
    bool valid;
} bh_bridge_port_t;

struct bh_bridge_s;
typedef struct bh_bridge_s bh_bridge_t;

bh_bridge_t *bh_bridge_create(const bh_bridge_config_t *cfg);
void bh_bridge_destroy(bh_bridge_t *);

int bh_bridge_add_port(bh_bridge_t *br, uint32_t port_id,
                       bh_vlan_port_mode_t mode, uint16_t pvid);
int bh_bridge_remove_port(bh_bridge_t *br, uint32_t port_id);
int bh_bridge_set_port_enabled(bh_bridge_t *br, uint32_t port_id, bool enabled);
uint32_t bh_bridge_port_count(const bh_bridge_t *br);

int bh_bridge_allow_vlan(bh_bridge_t *br, uint32_t port_id, uint16_t vid);
int bh_bridge_deny_vlan(bh_bridge_t *br, uint32_t port_id, uint16_t vid);

int bh_bridge_learn(bh_bridge_t *br, uint32_t ingress_port,
                    const uint8_t src_mac[6], uint16_t vid, uint64_t now_ms);
int bh_bridge_add_static(bh_bridge_t *br, const uint8_t mac[6],
                         uint16_t vid, uint32_t port_id);
int bh_bridge_remove_entry(bh_bridge_t *br, const uint8_t mac[6], uint16_t vid);
int bh_bridge_age(bh_bridge_t *br, uint64_t now_ms);

const bh_bridge_fdb_entry_t *bh_bridge_lookup(const bh_bridge_t *br,
                                             const uint8_t mac[6], uint16_t vid);

int bh_bridge_forward(bh_bridge_t *br, uint32_t ingress_port,
                      const uint8_t *frame, size_t frame_len, uint64_t now_ms,
                      uint32_t *out_ports, size_t out_cap, size_t *out_count);

int bh_bridge_forward_packet(bh_bridge_t *br, uint32_t ingress_port,
                            const packet_buf_t *pkt, uint64_t now_ms,
                            uint32_t *out_ports, size_t out_cap, size_t *out_count);

typedef struct {
    uint64_t frames_processed;
    uint64_t frames_dropped;
    uint64_t learns;
    uint64_t floods;
    uint64_t lookups;
    uint32_t fdb_used;
    uint32_t fdb_capacity;
    uint32_t port_count;
} bh_bridge_stats_t;

void bh_bridge_get_stats(const bh_bridge_t *br, bh_bridge_stats_t *out);
void bh_bridge_reset_stats(bh_bridge_t *br);

/* helpers */
bool bh_bridge_mac_is_broadcast(const uint8_t *mac);
bool bh_bridge_mac_is_multicast(const uint8_t *mac);
bool bh_bridge_mac_equal(const uint8_t *a, const uint8_t *b);

#ifdef __cplusplus
extern "C" {
#endif

#ifdef __cplusplus
}
#endif

#endif /* BH_BRIDGE_H */
