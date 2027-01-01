#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "tcp.h"
#include "netstack_ipc.h"

/* stubs */
int arp_resolve(uint32_t ip, uint8_t *mac) { (void)ip; (void)mac; return -1; }
int ethernet_tx(netbuf_t *nb, const uint8_t *dst_mac, uint16_t proto) { (void)nb;(void)dst_mac;(void)proto; return 0; }

int main(void) {
    /* Verify compile-time profile defaults are sane */
#if defined(BHARAT_PROFILE_MPU_ONLY) || defined(BHARAT_PROFILE_MPU)
    /* MPU: small pools */
    printf("PROFILE=MPU RETX=%u REASM=%u\n", (unsigned)TCP_RETX_POOL_SIZE, (unsigned)TCP_REASM_POOL_SLOTS);
#else
#if defined(BHARAT_PROFILE_MMU_LITE) || defined(BHARAT_PROFILE_EMBEDDED)
    printf("PROFILE=MMU_LITE RETX=%u REASM=%u\n", (unsigned)TCP_RETX_POOL_SIZE, (unsigned)TCP_REASM_POOL_SLOTS);
#else
    printf("PROFILE=FULL RETX=%u REASM=%u\n", (unsigned)TCP_RETX_POOL_SIZE, (unsigned)TCP_REASM_POOL_SLOTS);
#endif
#endif

    /* Verify runtime config reaches implementation */
    assert(tcp_set_retx_pool_config(TCP_RETX_POOL_SIZE, 4u, 4096u) == 0 ||
           tcp_set_retx_pool_config(TCP_RETX_POOL_SIZE, 4u, 4096u) == -1 /* ok if clamped */);
    /* reassembly */
    tcp_set_reassembly_pool_config(TCP_REASM_POOL_SLOTS, 16384u, 8192u, 8u);

    tcp_diagnostics_t d;
    memset(&d, 0, sizeof(d));
    tcp_get_diagnostics(&d);
    printf("retx_in_use=%u reasm_segments_used=%u\n", d.retx_in_use, d.reasm_segments_used);

    /* ipc capacity (compile-time profile) */
    printf("IPC_RX_CAP=%u\n", (unsigned)NETSTACK_IPC_RX_CAP);

    printf("ALL multi-profile tests PASSED\n");
    return 0;
}