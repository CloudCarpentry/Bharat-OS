#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "bridge.h"

int main(void) {
    /* seeded deterministic */
    unsigned int seed = 0x12345678u;
    bh_bridge_config_t cfg = { .max_ports=6, .max_fdb_entries=32, .ageing_time_ms=1000, .max_flood_ports=6 };
    bh_bridge_t *br = bh_bridge_create(&cfg);
    assert(br);
    for (uint32_t i = 1; i <= 4; i++) {
        bh_bridge_add_port(br, i, (i % 2 == 0) ? BH_VLAN_PORT_TRUNK : BH_VLAN_PORT_ACCESS, (i % 2 == 0) ? 1 : 10);
        if (i % 2 == 0) { bh_bridge_allow_vlan(br, i, 10); bh_bridge_allow_vlan(br, i, 20); }
    }

    uint8_t frame[256];
    uint32_t outs[8];
    size_t cnt;
    int cases = 100000;
    for (int c = 0; c < cases; c++) {
        seed = seed * 1103515245u + 12345u;
        size_t len = (seed % 257);
        for (size_t i = 0; i < len; i++) {
            seed = seed * 1103515245u + 12345u;
            frame[i] = (uint8_t)(seed & 0xFF);
        }
        uint32_t in_port = (seed % 4) + 1;
        cnt = 0;
        int rc = bh_bridge_forward(br, in_port, frame, len, (uint64_t)c, outs, 8, &cnt);
        /* rc may be error or ok; cnt bounded */
        assert(cnt <= 8);
        if (rc == BH_BRIDGE_OK) {
            /* outs valid ports */
            for (size_t i = 0; i < cnt; i++) {
                assert(outs[i] >= 1 && outs[i] <= 4);
            }
        }
    }
    bh_bridge_destroy(br);
    printf("PASS: fuzz 100000 malformed frames\n");
    return 0;
}
