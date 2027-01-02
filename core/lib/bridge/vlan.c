/* SPDX-License-Identifier: MIT */
#include "vlan.h"

#include <stddef.h>
void *memcpy(void *, const void *, size_t);
void *memset(void *, int, size_t);

static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static inline void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)(v & 0xFF); }

uint16_t bh_vlan_make_tci(uint8_t pcp, bool dei, uint16_t vid) {
    uint16_t tci = (uint16_t)((pcp & 0x7u) << BH_VLAN_PCP_SHIFT);
    if (dei) tci |= BH_VLAN_DEI_MASK;
    tci |= (uint16_t)(vid & BH_VLAN_VID_MASK);
    return tci;
}

uint8_t bh_vlan_get_pcp(uint16_t tci) {
    return (uint8_t)((tci & BH_VLAN_PCP_MASK) >> BH_VLAN_PCP_SHIFT);
}

bool bh_vlan_get_dei(uint16_t tci) {
    return (tci & BH_VLAN_DEI_MASK) != 0;
}

uint16_t bh_vlan_get_vid(uint16_t tci) {
    return (uint16_t)(tci & BH_VLAN_VID_MASK);
}

bool bh_vlan_vid_valid(uint16_t vid) {
    return vid >= BH_VLAN_VID_MIN && vid <= BH_VLAN_VID_MAX;
}

void bh_vlan_port_init(bh_vlan_port_t *port, uint32_t id,
                       bh_vlan_port_mode_t mode, uint16_t pvid) {
    if (!port) return;
    memset(port, 0, sizeof(*port));
    port->port_id = id;
    port->mode = mode;
    port->pvid = pvid;
    if (bh_vlan_vid_valid(pvid)) {
        port->vlan_member[pvid >> 6] |= (1ULL << (pvid & 63));
    }
}

int bh_vlan_port_allow(bh_vlan_port_t *port, uint16_t vid) {
    if (!port || !bh_vlan_vid_valid(vid)) return BH_VLAN_ERR_BAD_VID;
    port->vlan_member[vid >> 6] |= (1ULL << (vid & 63));
    return BH_VLAN_OK;
}

int bh_vlan_port_deny(bh_vlan_port_t *port, uint16_t vid) {
    if (!port || !bh_vlan_vid_valid(vid)) return BH_VLAN_ERR_BAD_VID;
    port->vlan_member[vid >> 6] &= ~(1ULL << (vid & 63));
    return BH_VLAN_OK;
}

bool bh_vlan_port_member(const bh_vlan_port_t *port, uint16_t vid) {
    if (!port || !bh_vlan_vid_valid(vid)) return false;
    return (port->vlan_member[vid >> 6] & (1ULL << (vid & 63))) != 0;
}

bh_vlan_parse_result_t bh_vlan_parse_frame(const uint8_t *frame, size_t frame_len,
                                          bh_vlan_tag_t *tag_out,
                                          uint16_t *ethertype_out,
                                          size_t *payload_offset_out) {
    if (!frame || frame_len < 14) return BH_VLAN_PARSE_MALFORMED;
    if (tag_out) { tag_out->tpid = 0; tag_out->tci = 0; }

    uint16_t et = rd16(frame + 12);
    if (et != BH_VLAN_TPID) {
        /* untagged */
        if (ethertype_out) *ethertype_out = et;
        if (payload_offset_out) *payload_offset_out = 14;
        return BH_VLAN_PARSE_UNTAGGED;
    }

    /* tagged: need 4 more bytes */
    if (frame_len < 18) return BH_VLAN_PARSE_MALFORMED;
    uint16_t tci = rd16(frame + 14);
    uint16_t vid = bh_vlan_get_vid(tci);
    if (!bh_vlan_vid_valid(vid)) return BH_VLAN_PARSE_BAD_VID;
    uint16_t inner = rd16(frame + 16);
    /* nested tag rejection */
    if (inner == BH_VLAN_TPID) return BH_VLAN_PARSE_NESTED_TAG;

    if (tag_out) { tag_out->tpid = BH_VLAN_TPID; tag_out->tci = tci; }
    if (ethertype_out) *ethertype_out = inner;
    if (payload_offset_out) *payload_offset_out = 18;
    return BH_VLAN_PARSE_TAGGED;
}

int bh_vlan_classify_ingress(const bh_vlan_port_t *port,
                            const uint8_t *frame, size_t frame_len,
                            uint16_t *vid_out, bool *tagged_out) {
    if (!port || !frame || !vid_out) return BH_VLAN_ERR_INVALID;
    bh_vlan_tag_t tag;
    uint16_t et;
    size_t off;
    bh_vlan_parse_result_t pr = bh_vlan_parse_frame(frame, frame_len, &tag, &et, &off);
    if (pr == BH_VLAN_PARSE_MALFORMED) return BH_VLAN_ERR_INVALID;
    if (pr == BH_VLAN_PARSE_NESTED_TAG) return BH_VLAN_ERR_NESTED;
    if (pr == BH_VLAN_PARSE_BAD_VID) return BH_VLAN_ERR_BAD_VID;

    if (port->mode == BH_VLAN_PORT_ACCESS) {
        if (pr == BH_VLAN_PARSE_TAGGED) return BH_VLAN_ERR_PORT_MODE;
        if (!bh_vlan_port_member(port, port->pvid)) return BH_VLAN_ERR_PORT_MODE;
        *vid_out = port->pvid;
        if (tagged_out) *tagged_out = false;
        return BH_VLAN_OK;
    }

    /* trunk */
    if (pr == BH_VLAN_PARSE_TAGGED) {
        uint16_t vid = bh_vlan_get_vid(tag.tci);
        if (!bh_vlan_port_member(port, vid)) return BH_VLAN_ERR_PORT_MODE;
        *vid_out = vid;
        if (tagged_out) *tagged_out = true;
        return BH_VLAN_OK;
    }
    /* untagged on trunk -> native pvid */
    if (!bh_vlan_vid_valid(port->pvid)) return BH_VLAN_ERR_PORT_MODE;
    if (!bh_vlan_port_member(port, port->pvid)) return BH_VLAN_ERR_PORT_MODE;
    *vid_out = port->pvid;
    if (tagged_out) *tagged_out = false;
    return BH_VLAN_OK;
}

int bh_vlan_egress_transform(const bh_vlan_port_t *port, uint16_t vid,
                            const uint8_t *in_frame, size_t in_len,
                            uint8_t *out_frame, size_t out_cap, size_t *out_len) {
    if (!port || !in_frame || !out_frame || !out_len) return BH_VLAN_ERR_INVALID;
    if (!bh_vlan_vid_valid(vid)) return BH_VLAN_ERR_BAD_VID;
    if (!bh_vlan_port_member(port, vid)) return BH_VLAN_ERR_PORT_MODE;

    bh_vlan_tag_t tag;
    uint16_t et;
    size_t payload_off;
    bh_vlan_parse_result_t pr = bh_vlan_parse_frame(in_frame, in_len, &tag, &et, &payload_off);
    if (pr == BH_VLAN_PARSE_MALFORMED) return BH_VLAN_ERR_INVALID;
    if (pr == BH_VLAN_PARSE_NESTED_TAG) return BH_VLAN_ERR_NESTED;
    if (pr == BH_VLAN_PARSE_BAD_VID) return BH_VLAN_ERR_BAD_VID;
    bool in_tagged = (pr == BH_VLAN_PARSE_TAGGED);

    bool want_tagged = (port->mode == BH_VLAN_PORT_TRUNK) && (vid != port->pvid);

    if (want_tagged) {
        if (in_tagged) {
            /* update TCI vid */
            if (out_cap < in_len) return BH_VLAN_ERR_NO_SPACE;
            memcpy(out_frame, in_frame, in_len);
            wr16(out_frame + 14, bh_vlan_make_tci(0, false, vid));
            *out_len = in_len;
        } else {
            size_t needed = in_len + 4;
            if (out_cap < needed) return BH_VLAN_ERR_NO_SPACE;
            memcpy(out_frame, in_frame, 12);
            wr16(out_frame + 12, BH_VLAN_TPID);
            wr16(out_frame + 14, bh_vlan_make_tci(0, false, vid));
            memcpy(out_frame + 16, in_frame + 12, 2);
            if (in_len > 14) memcpy(out_frame + 18, in_frame + 14, in_len - 14);
            *out_len = needed;
        }
    } else {
        if (in_tagged) {
            size_t payload_len = in_len - payload_off;
            size_t needed = 14 + payload_len;
            if (out_cap < needed) return BH_VLAN_ERR_NO_SPACE;
            memcpy(out_frame, in_frame, 12);
            wr16(out_frame + 12, et);
            if (payload_len) memcpy(out_frame + 14, in_frame + payload_off, payload_len);
            *out_len = needed;
        } else {
            if (out_cap < in_len) return BH_VLAN_ERR_NO_SPACE;
            memcpy(out_frame, in_frame, in_len);
            *out_len = in_len;
        }
    }
    return BH_VLAN_OK;
}

int bh_vlan_tag_packet(packet_buf_t *pkt, uint16_t tci) {
    (void)pkt; (void)tci;
    /* Raw-frame helpers are preferred; packet mutation helpers are not
       implemented in this bounded foundation. */
    return BH_VLAN_ERR_INVALID;
}

int bh_vlan_untag_packet(packet_buf_t *pkt, bh_vlan_tag_t *tag_out) {
    (void)pkt; (void)tag_out;
    return BH_VLAN_ERR_INVALID;
}
