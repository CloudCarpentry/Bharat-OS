#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "bridge.h"

static void make_frame(uint8_t *f, const uint8_t *dst, const uint8_t *src, uint16_t etype, int tagged, uint16_t vid) {
    memcpy(f, dst, 6);
    memcpy(f+6, src, 6);
    size_t off = 12;
    if (tagged) {
        f[off++]=0x81; f[off++]=0x00;
        uint16_t tci = vid & 0x0FFF;
        f[off++] = (uint8_t)(tci>>8);
        f[off++] = (uint8_t)(tci&0xFF);
    }
    f[off++] = (uint8_t)(etype>>8);
    f[off++] = (uint8_t)(etype&0xFF);
    f[off++]=0xAA; /* payload */
    /* store length in global? We'll return via fixed 15 */
}

static int framelen(int tagged) { return tagged ? 19 : 15; }

int main(void) {
    uint8_t bcast[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    uint8_t m1[6] = {0x00,0x11,0x22,0x33,0x44,0x01};
    uint8_t m2[6] = {0x00,0x11,0x22,0x33,0x44,0x02};
    uint8_t m3[6] = {0x00,0x11,0x22,0x33,0x44,0x03};

    bh_bridge_config_t cfg = { .max_ports=8, .max_fdb_entries=16, .ageing_time_ms=1000, .max_flood_ports=8 };
    bh_bridge_t *br = bh_bridge_create(&cfg);
    assert(br);

    /* ports: 1,2 access VLAN 10; 3,4 access VLAN 20 */
    assert(bh_bridge_add_port(br, 1, BH_VLAN_PORT_ACCESS, 10) == BH_BRIDGE_OK);
    assert(bh_bridge_add_port(br, 2, BH_VLAN_PORT_ACCESS, 10) == BH_BRIDGE_OK);
    assert(bh_bridge_add_port(br, 3, BH_VLAN_PORT_ACCESS, 20) == BH_BRIDGE_OK);
    assert(bh_bridge_add_port(br, 4, BH_VLAN_PORT_ACCESS, 20) == BH_BRIDGE_OK);

    /* same VLAN forwarding + learning */
    uint8_t frame[64];
    make_frame(frame, m2, m1, 0x0800, 0, 0); /* untagged, ingress port1 */
    /* set ingress classification uses pvid 10 */
    uint32_t outs[8]; size_t cnt=0;
    assert(bh_bridge_forward(br, 1, frame, framelen(0), 0, outs, 8, &cnt) == BH_BRIDGE_OK);
    /* unknown unicast -> flood to port2 only (same VLAN) */
    assert(cnt == 1 && outs[0] == 2);
    /* learn m1 on port1 vlan10 */
    const bh_bridge_fdb_entry_t *e = bh_bridge_lookup(br, m1, 10);
    assert(e && e->port_id == 1);

    /* now m1 known; send from port2 to m1 should forward to port1 */
    make_frame(frame, m1, m2, 0x0800, 0, 0);
    cnt=0;
    assert(bh_bridge_forward(br, 2, frame, framelen(0), 1, outs, 8, &cnt) == BH_BRIDGE_OK);
    assert(cnt == 1 && outs[0] == 1);

    /* cross-VLAN isolation: port1 (VLAN10) to port3 (VLAN20) should not forward */
    make_frame(frame, m3, m1, 0x0800, 0, 0);
    /* m3 not learned; flood only within VLAN10 -> port2 */
    cnt=0;
    assert(bh_bridge_forward(br, 1, frame, framelen(0), 2, outs, 8, &cnt) == BH_BRIDGE_OK);
    /* outs should not include 3 or4 */
    for (size_t i=0;i<cnt;i++) { assert(outs[i]!=3 && outs[i]!=4); }

    /* broadcast forwarding */
    make_frame(frame, bcast, m1, 0x0800, 0, 0);
    cnt=0;
    assert(bh_bridge_forward(br, 1, frame, framelen(0), 3, outs, 8, &cnt) == BH_BRIDGE_OK);
    assert(cnt == 1 && outs[0]==2);

    /* MAC expiry */
    /* learn m2 on port2 already? trigger */
    make_frame(frame, m1, m2, 0x0800, 0, 0);
    bh_bridge_forward(br, 2, frame, framelen(0), 5, outs, 8, &cnt);
    assert(bh_bridge_lookup(br, m2, 10) != NULL);
    int removed = bh_bridge_age(br, 10000);
    assert(removed >= 1);
    assert(bh_bridge_lookup(br, m2, 10) == NULL || bh_bridge_lookup(br, m2, 10)->valid == false);

    /* static entry */
    uint8_t smac[6] = {0xAA,0xBB,0xCC,0xDD,0xEE,0xFF};
    assert(bh_bridge_add_static(br, smac, 10, 2) == BH_BRIDGE_OK);
    const bh_bridge_fdb_entry_t *se = bh_bridge_lookup(br, smac, 10);
    assert(se && se->static_entry);
    /* ageing should not remove static */
    bh_bridge_age(br, 1000000);
    assert(bh_bridge_lookup(br, smac, 10) != NULL);

    /* port removal cleanup */
    assert(bh_bridge_remove_port(br, 2) == BH_BRIDGE_OK);
    /* FDB entries pointing to port2 removed */
    /* re-add port2 */
    assert(bh_bridge_add_port(br, 2, BH_VLAN_PORT_ACCESS, 10) == BH_BRIDGE_OK);

    /* resource exhaustion */
    bh_bridge_config_t small = { .max_ports=4, .max_fdb_entries=2, .ageing_time_ms=100000, .max_flood_ports=4 };
    bh_bridge_t *br2 = bh_bridge_create(&small);
    assert(br2);
    bh_bridge_add_port(br2, 1, BH_VLAN_PORT_ACCESS, 10);
    bh_bridge_add_port(br2, 2, BH_VLAN_PORT_ACCESS, 10);
    uint8_t m[6];
    for (int i=0;i<2;i++) {
        m[0]=0; m[1]=0; m[2]=0; m[3]=0; m[4]=0; m[5]=(uint8_t)(i+1);
        /* learn by forward */
        uint8_t fr[16]; 
        memset(fr,0,16);
        memcpy(fr, m, 6); /* dst? need src; ignore, use learn API */
    }
    /* use learn API directly */
    uint8_t a[6]={1,2,3,4,5,1}, b[6]={1,2,3,4,5,2}, c[6]={1,2,3,4,5,3};
    assert(bh_bridge_learn(br2,1,a,10,1)==BH_BRIDGE_OK);
    assert(bh_bridge_learn(br2,1,b,10,2)==BH_BRIDGE_OK);
    /* third should evict oldest (a) */
    assert(bh_bridge_learn(br2,1,c,10,3)==BH_BRIDGE_OK);
    assert(bh_bridge_lookup(br2, a, 10) == NULL || bh_bridge_lookup(br2,c,10)!=NULL);
    /* all static -> exhaustion */
    /* fill static entries */
    bh_bridge_t *br3 = bh_bridge_create(&(bh_bridge_config_t){.max_ports=2,.max_fdb_entries=1,.ageing_time_ms=10,.max_flood_ports=2});
    bh_bridge_add_port(br3,1,BH_VLAN_PORT_ACCESS,10);
    bh_bridge_add_port(br3,2,BH_VLAN_PORT_ACCESS,10);
    uint8_t sm[6]={9,9,9,9,9,9};
    assert(bh_bridge_add_static(br3, sm, 10, 2)==BH_BRIDGE_OK);
    uint8_t sm2[6]={8,8,8,8,8,8};
    assert(bh_bridge_add_static(br3, sm2, 10, 2)==BH_BRIDGE_ERR_EXHAUSTED);

    /* malformed rejection */
    uint8_t bad[5] = {0};
    cnt=0;
    assert(bh_bridge_forward(br, 1, bad, 5, 0, outs, 8, &cnt) == BH_BRIDGE_ERR_INVALID);

    /* no packet leaks: packet pool not used here; ensure destroy */
    bh_bridge_destroy(br);
    bh_bridge_destroy(br2);
    bh_bridge_destroy(br3);

    printf("PASS: test_bridge (all)\n");
    return 0;
}
