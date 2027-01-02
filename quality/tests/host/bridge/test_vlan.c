#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "vlan.h"

static void make_frame(uint8_t *f, size_t *len, int tagged, uint16_t vid, uint16_t etype) {
    /* dst/src */
    for (int i = 0; i < 6; i++) { f[i] = (uint8_t)(0x10 + i); f[6+i] = (uint8_t)(0x20 + i); }
    size_t off = 12;
    if (tagged) {
        f[off++] = 0x81; f[off++] = 0x00;
        uint16_t tci = (uint16_t)(vid & 0x0FFF);
        f[off++] = (uint8_t)(tci >> 8);
        f[off++] = (uint8_t)(tci & 0xFF);
    }
    f[off++] = (uint8_t)(etype >> 8);
    f[off++] = (uint8_t)(etype & 0xFF);
    /* payload */
    for (int i = 0; i < 4; i++) f[off++] = (uint8_t)i;
    *len = off;
}

static void test_parse_untagged(void) {
    uint8_t f[64]; size_t len;
    make_frame(f, &len, 0, 0, 0x0800);
    bh_vlan_tag_t tag; uint16_t et; size_t off;
    bh_vlan_parse_result_t r = bh_vlan_parse_frame(f, len, &tag, &et, &off);
    assert(r == BH_VLAN_PARSE_UNTAGGED);
    assert(et == 0x0800);
    assert(off == 14);
    printf("PASS: parse untagged\n");
}

static void test_parse_tagged(void) {
    uint8_t f[64]; size_t len;
    make_frame(f, &len, 1, 10, 0x0800);
    bh_vlan_tag_t tag; uint16_t et; size_t off;
    bh_vlan_parse_result_t r = bh_vlan_parse_frame(f, len, &tag, &et, &off);
    assert(r == BH_VLAN_PARSE_TAGGED);
    assert(bh_vlan_get_vid(tag.tci) == 10);
    assert(et == 0x0800);
    assert(off == 18);
    printf("PASS: parse tagged\n");
}

static void test_nested_reject(void) {
    uint8_t f[64]; size_t len;
    make_frame(f, &len, 1, 10, 0x0800);
    /* make inner ethertype a VLAN tpid */
    f[16] = 0x81; f[17] = 0x00;
    bh_vlan_tag_t tag; uint16_t et; size_t off;
    bh_vlan_parse_result_t r = bh_vlan_parse_frame(f, len, &tag, &et, &off);
    assert(r == BH_VLAN_PARSE_NESTED_TAG);
    printf("PASS: nested reject\n");
}

static void test_malformed(void) {
    uint8_t f[10] = {0};
    bh_vlan_tag_t tag; uint16_t et; size_t off;
    assert(bh_vlan_parse_frame(f, 10, &tag, &et, &off) == BH_VLAN_PARSE_MALFORMED);
    /* truncated tagged */
    uint8_t g[16]; size_t len;
    make_frame(g, &len, 1, 5, 0x0800);
    /* cut to 16 bytes (missing payload but header needs 18) */
    assert(bh_vlan_parse_frame(g, 16, &tag, &et, &off) == BH_VLAN_PARSE_MALFORMED);
    printf("PASS: malformed\n");
}

static void test_port_init_member(void) {
    bh_vlan_port_t p;
    bh_vlan_port_init(&p, 1, BH_VLAN_PORT_ACCESS, 5);
    assert(bh_vlan_port_member(&p, 5));
    assert(!bh_vlan_port_member(&p, 6));
    bh_vlan_port_allow(&p, 6);
    assert(bh_vlan_port_member(&p, 6));
    bh_vlan_port_deny(&p, 6);
    assert(!bh_vlan_port_member(&p, 6));
    printf("PASS: port member\n");
}

static void test_classify_ingress(void) {
    bh_vlan_port_t access, trunk;
    bh_vlan_port_init(&access, 1, BH_VLAN_PORT_ACCESS, 5);
    bh_vlan_port_init(&trunk, 2, BH_VLAN_PORT_TRUNK, 1);
    bh_vlan_port_allow(&trunk, 10);
    uint8_t f[64]; size_t len;
    make_frame(f, &len, 0, 0, 0x0800); /* untagged */
    uint16_t vid; bool tagged;
    assert(bh_vlan_classify_ingress(&access, f, len, &vid, &tagged) == BH_VLAN_OK);
    assert(vid == 5 && tagged == false);
    assert(bh_vlan_classify_ingress(&trunk, f, len, &vid, &tagged) == BH_VLAN_OK);
    assert(vid == 1 && tagged == false);
    /* tagged on trunk */
    make_frame(f, &len, 1, 10, 0x0800);
    assert(bh_vlan_classify_ingress(&trunk, f, len, &vid, &tagged) == BH_VLAN_OK);
    assert(vid == 10 && tagged == true);
    /* tagged on access rejected */
    assert(bh_vlan_classify_ingress(&access, f, len, &vid, &tagged) == BH_VLAN_ERR_PORT_MODE);
    printf("PASS: classify ingress\n");
}

static void test_egress_transform(void) {
    bh_vlan_port_t access, trunk;
    bh_vlan_port_init(&access, 1, BH_VLAN_PORT_ACCESS, 5);
    bh_vlan_port_init(&trunk, 2, BH_VLAN_PORT_TRUNK, 1);
    bh_vlan_port_allow(&trunk, 10);
    uint8_t in[64], out[64]; size_t len, olen;
    make_frame(in, &len, 1, 10, 0x0800);
    /* trunk egress vid 10 stays tagged */
    assert(bh_vlan_egress_transform(&trunk, 10, in, len, out, sizeof(out), &olen) == BH_VLAN_OK);
    /* access egress strips */
    make_frame(in, &len, 1, 5, 0x0800);
    bh_vlan_port_allow(&access, 5);
    assert(bh_vlan_egress_transform(&access, 5, in, len, out, sizeof(out), &olen) == BH_VLAN_OK);
    assert(olen == len - 4);
    printf("PASS: egress transform\n");
}

int main(void) {
    test_parse_untagged();
    test_parse_tagged();
    test_nested_reject();
    test_malformed();
    test_port_init_member();
    test_classify_ingress();
    test_egress_transform();
    printf("PASS: test_vlan (all)\n");
    return 0;
}
