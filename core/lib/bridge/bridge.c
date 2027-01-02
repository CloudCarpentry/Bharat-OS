/* SPDX-License-Identifier: MIT */
#include "bridge.h"

#include <stddef.h>
void *calloc(size_t, size_t);
void free(void *);
void *memcpy(void *, const void *, size_t);
int memcmp(const void *, const void *, size_t);
void *memset(void *, int, size_t);

static const bh_bridge_fdb_entry_t *lookup_with_now(bh_bridge_t *br, const uint8_t *mac, uint16_t vid, uint64_t now_ms);

struct bh_bridge_s {
    bh_bridge_config_t cfg;
    bh_bridge_port_t *ports;
    bh_bridge_fdb_entry_t *fdb;
    uint64_t frames_processed;
    uint64_t frames_dropped;
    uint64_t learns;
    uint64_t floods;
    uint64_t lookups;
};

static uint32_t find_port(const bh_bridge_t *br, uint32_t port_id) {
    if (!br) return UINT32_MAX;
    for (uint32_t i = 0; i < br->cfg.max_ports; i++) {
        if (br->ports[i].valid && br->ports[i].port_id == port_id) return i;
    }
    return UINT32_MAX;
}

static bool mac_broadcast(const uint8_t *m) {
    if (!m) return false;
    for (int i = 0; i < 6; i++) if (m[i] != 0xFF) return false;
    return true;
}

static bool mac_multicast(const uint8_t *m) {
    if (!m) return false;
    return (m[0] & 0x01) != 0;
}

bool bh_bridge_mac_is_broadcast(const uint8_t *mac) { return mac_broadcast(mac); }
bool bh_bridge_mac_is_multicast(const uint8_t *mac) { return mac_multicast(mac); }
bool bh_bridge_mac_equal(const uint8_t *a, const uint8_t *b) {
    if (!a || !b) return false;
    return memcmp(a, b, 6) == 0;
}

bh_bridge_t *bh_bridge_create(const bh_bridge_config_t *cfg) {
    bh_bridge_t *br = (bh_bridge_t *)calloc(1, sizeof(*br));
    if (!br) return NULL;
    if (cfg) br->cfg = *cfg;
    if (br->cfg.max_ports == 0) br->cfg.max_ports = BH_BRIDGE_DEFAULT_MAX_PORTS;
    if (br->cfg.max_fdb_entries == 0) br->cfg.max_fdb_entries = BH_BRIDGE_DEFAULT_MAX_FDB;
    if (br->cfg.ageing_time_ms == 0) br->cfg.ageing_time_ms = BH_BRIDGE_DEFAULT_AGEING_MS;
    if (br->cfg.max_flood_ports == 0) br->cfg.max_flood_ports = br->cfg.max_ports;
    if (br->cfg.max_ports > 4096 || br->cfg.max_fdb_entries > 65536) {
        free(br);
        return NULL;
    }
    br->ports = (bh_bridge_port_t *)calloc(br->cfg.max_ports, sizeof(bh_bridge_port_t));
    br->fdb = (bh_bridge_fdb_entry_t *)calloc(br->cfg.max_fdb_entries, sizeof(bh_bridge_fdb_entry_t));
    if (!br->ports || !br->fdb) {
        free(br->ports);
        free(br->fdb);
        free(br);
        return NULL;
    }
    return br;
}

void bh_bridge_destroy(bh_bridge_t *br) {
    if (!br) return;
    free(br->ports);
    free(br->fdb);
    free(br);
}

int bh_bridge_add_port(bh_bridge_t *br, uint32_t port_id,
                       bh_vlan_port_mode_t mode, uint16_t pvid) {
    if (!br) return BH_BRIDGE_ERR_INVALID;
    if (find_port(br, port_id) != UINT32_MAX) return BH_BRIDGE_ERR_PORT_EXISTS;
    /* find free slot */
    uint32_t slot = UINT32_MAX;
    for (uint32_t i = 0; i < br->cfg.max_ports; i++) {
        if (!br->ports[i].valid) { slot = i; break; }
    }
    if (slot == UINT32_MAX) return BH_BRIDGE_ERR_NO_SPACE;
    bh_bridge_port_t *p = &br->ports[slot];
    memset(p, 0, sizeof(*p));
    p->port_id = port_id;
    p->enabled = true;
    p->valid = true;
    bh_vlan_port_init(&p->vlan_port, port_id, mode, pvid);
    return BH_BRIDGE_OK;
}

int bh_bridge_remove_port(bh_bridge_t *br, uint32_t port_id) {
    if (!br) return BH_BRIDGE_ERR_INVALID;
    uint32_t idx = find_port(br, port_id);
    if (idx == UINT32_MAX) return BH_BRIDGE_ERR_PORT_MISSING;
    br->ports[idx].valid = false;
    /* cleanup FDB entries */
    for (uint32_t i = 0; i < br->cfg.max_fdb_entries; i++) {
        if (br->fdb[i].valid && br->fdb[i].port_id == port_id) {
            br->fdb[i].valid = false;
        }
    }
    return BH_BRIDGE_OK;
}

int bh_bridge_set_port_enabled(bh_bridge_t *br, uint32_t port_id, bool enabled) {
    if (!br) return BH_BRIDGE_ERR_INVALID;
    uint32_t idx = find_port(br, port_id);
    if (idx == UINT32_MAX) return BH_BRIDGE_ERR_PORT_MISSING;
    br->ports[idx].enabled = enabled;
    return BH_BRIDGE_OK;
}

uint32_t bh_bridge_port_count(const bh_bridge_t *br) {
    if (!br) return 0;
    uint32_t c = 0;
    for (uint32_t i = 0; i < br->cfg.max_ports; i++) if (br->ports[i].valid) c++;
    return c;
}

int bh_bridge_allow_vlan(bh_bridge_t *br, uint32_t port_id, uint16_t vid) {
    if (!br) return BH_BRIDGE_ERR_INVALID;
    uint32_t idx = find_port(br, port_id);
    if (idx == UINT32_MAX) return BH_BRIDGE_ERR_PORT_MISSING;
    if (!bh_vlan_vid_valid(vid)) return BH_BRIDGE_ERR_BAD_VID;
    return bh_vlan_port_allow(&br->ports[idx].vlan_port, vid);
}

int bh_bridge_deny_vlan(bh_bridge_t *br, uint32_t port_id, uint16_t vid) {
    if (!br) return BH_BRIDGE_ERR_INVALID;
    uint32_t idx = find_port(br, port_id);
    if (idx == UINT32_MAX) return BH_BRIDGE_ERR_PORT_MISSING;
    if (!bh_vlan_vid_valid(vid)) return BH_BRIDGE_ERR_BAD_VID;
    return bh_vlan_port_deny(&br->ports[idx].vlan_port, vid);
}

static bh_bridge_port_t *get_port(bh_bridge_t *br, uint32_t port_id) {
    uint32_t idx = find_port(br, port_id);
    if (idx == UINT32_MAX) return NULL;
    return &br->ports[idx];
}

static bh_bridge_fdb_entry_t *find_entry(bh_bridge_t *br, const uint8_t *mac, uint16_t vid) {
    if (!br || !mac) return NULL;
    for (uint32_t i = 0; i < br->cfg.max_fdb_entries; i++) {
        if (br->fdb[i].valid && br->fdb[i].vlan_id == vid &&
            memcmp(br->fdb[i].mac, mac, 6) == 0) {
            return &br->fdb[i];
        }
    }
    return NULL;
}

static bool entry_expired(const bh_bridge_fdb_entry_t *e, uint64_t now, uint64_t age) {
    if (!e || e->static_entry) return false;
    if (now < e->last_seen_ms) return false;
    return (now - e->last_seen_ms) >= age;
}

int bh_bridge_learn(bh_bridge_t *br, uint32_t ingress_port,
                    const uint8_t src_mac[6], uint16_t vid, uint64_t now_ms) {
    if (!br || !src_mac) return BH_BRIDGE_ERR_INVALID;
    if (mac_broadcast(src_mac) || mac_multicast(src_mac)) return BH_BRIDGE_OK;
    if (!bh_vlan_vid_valid(vid)) return BH_BRIDGE_ERR_BAD_VID;
    bh_bridge_port_t *p = get_port(br, ingress_port);
    if (!p || !p->enabled) return BH_BRIDGE_ERR_PORT_MISSING;
    if (!bh_vlan_port_member(&p->vlan_port, vid)) return BH_BRIDGE_ERR_PORT_MODE;

    bh_bridge_fdb_entry_t *e = find_entry(br, src_mac, vid);
    if (e) {
        e->port_id = ingress_port;
        e->last_seen_ms = now_ms;
        br->learns++;
        return BH_BRIDGE_OK;
    }
    /* find free */
    uint32_t slot = UINT32_MAX;
    for (uint32_t i = 0; i < br->cfg.max_fdb_entries; i++) {
        if (!br->fdb[i].valid) { slot = i; break; }
    }
    if (slot == UINT32_MAX) {
        /* evict oldest dynamic */
        uint64_t oldest = 0;
        bool found = false;
        uint32_t evict = UINT32_MAX;
        for (uint32_t i = 0; i < br->cfg.max_fdb_entries; i++) {
            if (br->fdb[i].valid && !br->fdb[i].static_entry) {
                if (!found || br->fdb[i].last_seen_ms < oldest) {
                    oldest = br->fdb[i].last_seen_ms;
                    evict = i;
                    found = true;
                }
            }
        }
        if (!found) return BH_BRIDGE_ERR_EXHAUSTED;
        slot = evict;
    }
    bh_bridge_fdb_entry_t *ne = &br->fdb[slot];
    memset(ne, 0, sizeof(*ne));
    memcpy(ne->mac, src_mac, 6);
    ne->vlan_id = vid;
    ne->port_id = ingress_port;
    ne->last_seen_ms = now_ms;
    ne->static_entry = false;
    ne->valid = true;
    br->learns++;
    return BH_BRIDGE_OK;
}

int bh_bridge_add_static(bh_bridge_t *br, const uint8_t mac[6],
                         uint16_t vid, uint32_t port_id) {
    if (!br || !mac) return BH_BRIDGE_ERR_INVALID;
    if (!bh_vlan_vid_valid(vid)) return BH_BRIDGE_ERR_BAD_VID;
    if (get_port(br, port_id) == NULL) return BH_BRIDGE_ERR_PORT_MISSING;
    /* remove existing */
    bh_bridge_fdb_entry_t *e = find_entry(br, mac, vid);
    if (!e) {
        uint32_t slot = UINT32_MAX;
        for (uint32_t i = 0; i < br->cfg.max_fdb_entries; i++) {
            if (!br->fdb[i].valid) { slot = i; break; }
        }
        if (slot == UINT32_MAX) return BH_BRIDGE_ERR_EXHAUSTED;
        e = &br->fdb[slot];
    }
    memset(e, 0, sizeof(*e));
    memcpy(e->mac, mac, 6);
    e->vlan_id = vid;
    e->port_id = port_id;
    e->static_entry = true;
    e->valid = true;
    return BH_BRIDGE_OK;
}

int bh_bridge_remove_entry(bh_bridge_t *br, const uint8_t mac[6], uint16_t vid) {
    if (!br || !mac) return BH_BRIDGE_ERR_INVALID;
    bh_bridge_fdb_entry_t *e = find_entry(br, mac, vid);
    if (!e) return BH_BRIDGE_ERR_NOT_FOUND;
    e->valid = false;
    return BH_BRIDGE_OK;
}

int bh_bridge_age(bh_bridge_t *br, uint64_t now_ms) {
    if (!br) return BH_BRIDGE_ERR_INVALID;
    int removed = 0;
    for (uint32_t i = 0; i < br->cfg.max_fdb_entries; i++) {
        if (br->fdb[i].valid && !br->fdb[i].static_entry) {
            if (entry_expired(&br->fdb[i], now_ms, br->cfg.ageing_time_ms)) {
                br->fdb[i].valid = false;
                removed++;
            }
        }
    }
    return removed;
}

const bh_bridge_fdb_entry_t *bh_bridge_lookup(const bh_bridge_t *br,
                                             const uint8_t mac[6], uint16_t vid) {
    if (!br || !mac) return NULL;
    ((bh_bridge_t *)br)->lookups++;
    bh_bridge_fdb_entry_t *e = find_entry((bh_bridge_t *)br, mac, vid);
    if (!e) return NULL;
    return e;
}

/* Lookup with expiry requires now; provide internal helper. */
static const bh_bridge_fdb_entry_t *lookup_with_now(bh_bridge_t *br, const uint8_t *mac, uint16_t vid, uint64_t now_ms) {
    bh_bridge_fdb_entry_t *e = find_entry(br, mac, vid);
    if (!e) return NULL;
    if (!e->static_entry && entry_expired(e, now_ms, br->cfg.ageing_time_ms)) {
        e->valid = false;
        return NULL;
    }
    return e;
}

int bh_bridge_forward(bh_bridge_t *br, uint32_t ingress_port,
                      const uint8_t *frame, size_t frame_len, uint64_t now_ms,
                      uint32_t *out_ports, size_t out_cap, size_t *out_count) {
    if (!br || !frame || !out_count) return BH_BRIDGE_ERR_INVALID;
    if (out_cap > 0 && !out_ports) return BH_BRIDGE_ERR_INVALID;
    br->frames_processed++;
    *out_count = 0;
    if (frame_len < 14) { br->frames_dropped++; return BH_BRIDGE_ERR_INVALID; }

    bh_bridge_port_t *ip = get_port(br, ingress_port);
    if (!ip || !ip->enabled) { br->frames_dropped++; return BH_BRIDGE_ERR_PORT_MISSING; }

    uint16_t vid;
    bool tagged;
    if (bh_vlan_classify_ingress(&ip->vlan_port, frame, frame_len, &vid, &tagged) != BH_VLAN_OK) {
        br->frames_dropped++;
        return BH_BRIDGE_ERR_INVALID;
    }
    if (!bh_vlan_port_member(&ip->vlan_port, vid)) { br->frames_dropped++; return BH_BRIDGE_ERR_INVALID; }

    const uint8_t *dst = frame;
    const uint8_t *src = frame + 6;

    /* learn source */
    bh_bridge_learn(br, ingress_port, src, vid, now_ms);

    /* determine flood or known */
    bool is_bcast = mac_broadcast(dst);
    bool is_mcast = mac_multicast(dst);
    bool flood = is_bcast || is_mcast;

    uint32_t dest_port = UINT32_MAX;
    if (!flood) {
        const bh_bridge_fdb_entry_t *e = lookup_with_now(br, dst, vid, now_ms);
        br->lookups++;
        if (e) {
            dest_port = e->port_id;
        } else {
            flood = true;
        }
    }

    /* build output list */
    size_t count = 0;
    if (flood) {
        br->floods++;
        for (uint32_t i = 0; i < br->cfg.max_ports; i++) {
            bh_bridge_port_t *pp = &br->ports[i];
            if (!pp->valid || !pp->enabled) continue;
            if (pp->port_id == ingress_port) continue;
            if (!bh_vlan_port_member(&pp->vlan_port, vid)) continue;
            if (count >= out_cap) break;
            if (count >= br->cfg.max_flood_ports) break;
            out_ports[count++] = pp->port_id;
        }
    } else {
        if (dest_port != ingress_port) {
            bh_bridge_port_t *dp = get_port(br, dest_port);
            if (dp && dp->enabled && bh_vlan_port_member(&dp->vlan_port, vid)) {
                if (count < out_cap) out_ports[count++] = dest_port;
            } else {
                /* fallback flood if port invalid */
                br->floods++;
                for (uint32_t i = 0; i < br->cfg.max_ports; i++) {
                    bh_bridge_port_t *pp = &br->ports[i];
                    if (!pp->valid || !pp->enabled) continue;
                    if (pp->port_id == ingress_port) continue;
                    if (!bh_vlan_port_member(&pp->vlan_port, vid)) continue;
                    if (count >= out_cap) break;
                    if (count >= br->cfg.max_flood_ports) break;
                    out_ports[count++] = pp->port_id;
                }
            }
        }
    }
    *out_count = count;
    return BH_BRIDGE_OK;
}

int bh_bridge_forward_packet(bh_bridge_t *br, uint32_t ingress_port,
                            const packet_buf_t *pkt, uint64_t now_ms,
                            uint32_t *out_ports, size_t out_cap, size_t *out_count) {
    if (!br || !pkt || !out_count) return BH_BRIDGE_ERR_INVALID;
    /* packet data pointer/length not standardized; assume pkt->data and pkt->data_len? 
       packet_t has data_len and data. Use them. */
    if (!pkt->data || pkt->data_len < 14) return BH_BRIDGE_ERR_INVALID;
    return bh_bridge_forward(br, ingress_port, (const uint8_t *)pkt->data, pkt->data_len,
                             now_ms, out_ports, out_cap, out_count);
}

void bh_bridge_get_stats(const bh_bridge_t *br, bh_bridge_stats_t *out) {
    if (!br || !out) return;
    memset(out, 0, sizeof(*out));
    out->frames_processed = br->frames_processed;
    out->frames_dropped = br->frames_dropped;
    out->learns = br->learns;
    out->floods = br->floods;
    out->lookups = br->lookups;
    /* fdb used */
    uint32_t used = 0;
    for (uint32_t i = 0; i < br->cfg.max_fdb_entries; i++) if (br->fdb[i].valid) used++;
    out->fdb_used = used;
    out->fdb_capacity = br->cfg.max_fdb_entries;
    out->port_count = bh_bridge_port_count(br);
}

void bh_bridge_reset_stats(bh_bridge_t *br) {
    if (!br) return;
    br->frames_processed = 0;
    br->frames_dropped = 0;
    br->learns = 0;
    br->floods = 0;
    br->lookups = 0;
}
