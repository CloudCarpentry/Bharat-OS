#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "bharat/packet/packet.h"
#include "bridge.h"

int main(void) {
    libpacket_init();
    bh_bridge_config_t cfg = { .max_ports=4, .max_fdb_entries=16, .ageing_time_ms=1000, .max_flood_ports=4 };
    bh_bridge_t *br = bh_bridge_create(&cfg);
    assert(br);
    for (uint32_t i=1;i<=4;i++) bh_bridge_add_port(br, i, BH_VLAN_PORT_ACCESS, 10);

    uint32_t before = packet_pool_allocated_count();
    for (int i=0;i<1000;i++) {
        packet_buf_t *p = packet_alloc();
        assert(p);
        uint8_t *d = p->data;
        /* build a small frame */
        for (int j=0;j<6;j++){ d[j]=0xFF; d[6+j]=(uint8_t)j; }
        d[12]=0x08; d[13]=0x00; d[14]=0xAA;
        p->data_len = 15;
        uint32_t outs[4]; size_t cnt=0;
        assert(bh_bridge_forward_packet(br, 1, p, (uint64_t)i, outs, 4, &cnt) == BH_BRIDGE_OK);
        packet_free(p);
    }
    assert(packet_pool_allocated_count() == before);
    bh_bridge_destroy(br);
    printf("PASS: packet ownership no leaks\n");
    return 0;
}
