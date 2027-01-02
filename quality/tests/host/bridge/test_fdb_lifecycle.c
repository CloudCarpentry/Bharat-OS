#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "bridge.h"

int main(void) {
    bh_bridge_config_t cfg = { .max_ports=4, .max_fdb_entries=64, .ageing_time_ms=50, .max_flood_ports=4 };
    bh_bridge_t *br = bh_bridge_create(&cfg);
    assert(br);
    for (uint32_t i=1;i<=4;i++) bh_bridge_add_port(br, i, BH_VLAN_PORT_ACCESS, 10);

    unsigned int seed = 999;
    int ops = 20000;
    for (int i=0;i<ops;i++) {
        seed = seed*1103515245u+12345u;
        int op = seed % 5;
        uint8_t mac[6] = {0x02, (uint8_t)(seed&0xFF), (uint8_t)((seed>>8)&0xFF), 1,2,3};
        uint32_t port = (seed % 4)+1;
        uint64_t now = (uint64_t)(i);
        if (op == 0) {
            bh_bridge_learn(br, port, mac, 10, now);
        } else if (op == 1) {
            bh_bridge_add_static(br, mac, 10, port);
        } else if (op == 2) {
            bh_bridge_remove_entry(br, mac, 10);
        } else if (op == 3) {
            bh_bridge_age(br, now);
        } else {
            const bh_bridge_fdb_entry_t *e = bh_bridge_lookup(br, mac, 10);
            (void)e;
        }
    }
    /* no crash; destroy */
    bh_bridge_destroy(br);
    printf("PASS: fdb lifecycle 20000 ops\n");
    return 0;
}
