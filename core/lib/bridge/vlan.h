/* SPDX-License-Identifier: MIT */
#ifndef BH_VLAN_H
#define BH_VLAN_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "bharat/packet/packet.h"

#define BH_VLAN_TPID              0x8100u
#define BH_VLAN_VID_MASK          0x0FFFu
#define BH_VLAN_PCP_MASK          0xE000u
#define BH_VLAN_PCP_SHIFT         13u
#define BH_VLAN_DEI_MASK          0x1000u

#define BH_VLAN_VID_MIN           1u
#define BH_VLAN_VID_MAX           4094u

#define BH_VLAN_OK                0
#define BH_VLAN_ERR_INVALID       -1
#define BH_VLAN_ERR_NESTED        -2
#define BH_VLAN_ERR_BAD_VID       -3
#define BH_VLAN_ERR_BAD_TPID      -4
#define BH_VLAN_ERR_NO_SPACE      -5
#define BH_VLAN_ERR_PORT_MODE     -6

typedef enum {
    BH_VLAN_PORT_ACCESS = 0,
    BH_VLAN_PORT_TRUNK  = 1
} bh_vlan_port_mode_t;

typedef struct {
    uint16_t tpid;
    uint16_t tci;
} bh_vlan_tag_t;

typedef struct {
    uint32_t port_id;
    bh_vlan_port_mode_t mode;
    uint16_t pvid;
    uint64_t vlan_member[64]; /* 4096 bits */
} bh_vlan_port_t;

typedef enum {
    BH_VLAN_PARSE_UNTAGGED = 0,
    BH_VLAN_PARSE_TAGGED   = 1,
    BH_VLAN_PARSE_MALFORMED = -1,
    BH_VLAN_PARSE_NESTED_TAG = -2,
    BH_VLAN_PARSE_BAD_VID   = -3,
    BH_VLAN_PARSE_BAD_TPID  = -4
} bh_vlan_parse_result_t;

uint16_t bh_vlan_make_tci(uint8_t pcp, bool dei, uint16_t vid);
uint8_t  bh_vlan_get_pcp(uint16_t tci);
bool     bh_vlan_get_dei(uint16_t tci);
uint16_t bh_vlan_get_vid(uint16_t tci);

void bh_vlan_port_init(bh_vlan_port_t *port, uint32_t id,
                       bh_vlan_port_mode_t mode, uint16_t pvid);
int  bh_vlan_port_allow(bh_vlan_port_t *port, uint16_t vid);
int  bh_vlan_port_deny(bh_vlan_port_t *port, uint16_t vid);
bool bh_vlan_port_member(const bh_vlan_port_t *port, uint16_t vid);

bh_vlan_parse_result_t bh_vlan_parse_frame(const uint8_t *frame, size_t frame_len,
                                          bh_vlan_tag_t *tag_out,
                                          uint16_t *ethertype_out,
                                          size_t *payload_offset_out);

int bh_vlan_classify_ingress(const bh_vlan_port_t *port,
                            const uint8_t *frame, size_t frame_len,
                            uint16_t *vid_out, bool *tagged_out);

int bh_vlan_egress_transform(const bh_vlan_port_t *port, uint16_t vid,
                            const uint8_t *in_frame, size_t in_len,
                            uint8_t *out_frame, size_t out_cap, size_t *out_len);

int bh_vlan_tag_packet(packet_buf_t *pkt, uint16_t tci);
int bh_vlan_untag_packet(packet_buf_t *pkt, bh_vlan_tag_t *tag_out);

bool bh_vlan_vid_valid(uint16_t vid);

#ifdef __cplusplus
extern "C" {
#endif

#ifdef __cplusplus
}
#endif

#endif /* BH_VLAN_H */
