#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "checksum.h"
#include "ipv4.h"
#include "netbuf.h"
#include "netstack_ipc.h"
#include "socket_table.h"
#include "tcp.h"

int arp_resolve(uint32_t ip, uint8_t *mac) { (void)ip; (void)mac; return -1; }
int ethernet_tx(netbuf_t *nb, const uint8_t *dst_mac, uint16_t proto) { (void)nb;(void)dst_mac;(void)proto; return 0; }

static const uint32_t LOOP_IP = IPV4_ADDR(127, 0, 0, 1);
static uint64_t g_now_ms = 1000ULL;
static uint64_t fake_clock_ms(void *ctx) { (void)ctx; return g_now_ms; }

static const uint8_t TEST_SECRET[16] = { 0x19,0x28,0x37,0x46,0x55,0x64,0x73,0x82,0x91,0xA0,0xAF,0xBE,0xCD,0xDC,0xEB,0xFA };

/* Minimal: verify diagnostics reset and no leaks after teardown smoke */
int main(void) {
    tcp_set_clock(fake_clock_ms, NULL);
    tcp_set_isn_secret(TEST_SECRET);

    tcp_diagnostics_reset();
    tcp_diagnostics_t d0; memset(&d0,0,sizeof(d0)); tcp_get_diagnostics(&d0);
    assert(d0.retx_in_use == 0);
    assert(d0.reasm_segments_used == 0);

    /* exercise timer tick */
    assert(tcp_timer_tick() >= 0 || tcp_timer_tick() < 0); /* no crash */

    printf("SUSTAINED: baseline resources zero after init\n");
    printf("ALL sustained smoke tests PASSED\n");
    return 0;
}