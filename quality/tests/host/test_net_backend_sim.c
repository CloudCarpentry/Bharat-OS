#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "net_backend_sim.h"
#include "driver_virtio_adapter.h"
#include "netbuf.h"
#include "checksum.h"
#include "ethernet.h"
#include "ipv4.h"

/* stubs */
int arp_resolve(uint32_t ip, uint8_t *mac) { (void)ip; (void)mac; return -1; }
int ethernet_tx(netbuf_t *nb, const uint8_t *dst_mac, uint16_t proto) { (void)nb;(void)dst_mac;(void)proto; return 0; }
int loopback_tx(netbuf_t *nb) { (void)nb; return 0; }
int ethernet_rx(netbuf_t *nb) { (void)nb; return 0; }
int arp_rx(netbuf_t *nb) { (void)nb; return 0; }
int ipv4_rx(netbuf_t *nb) { (void)nb; return 0; }

static void test_backend_software_only(void) {
    net_backend_sim_t s;
    net_backend_sim_init(&s, NET_BACKEND_SIM_MODE_SOFTWARE_ONLY);
    assert(net_backend_sim_bind_start(&s) == 0);
    assert(virtio_adapter_is_ready(NULL));
    uint8_t frame[64]; memset(frame, 0, sizeof(frame));
    assert(net_backend_sim_tx(&s, frame, 10) == 0);
    assert(s.tx_accepted == 1);
    /* checksum offload not available: mode software-only */
    assert(s.mode == NET_BACKEND_SIM_MODE_SOFTWARE_ONLY);
    net_backend_sim_unbind(&s);
    printf("PASS: test_backend_software_only\n");
}

static void test_backend_checksum_supported_fallback(void) {
    net_backend_sim_t s;
    net_backend_sim_init(&s, NET_BACKEND_SIM_MODE_CHECKSUM_SUPPORTED);
    net_backend_sim_set_fault(&s, NET_BACKEND_SIM_FAULT_NONE);
    assert(net_backend_sim_bind_start(&s) == 0);
    /* product policy disables offload: software still verifies */
    s.checksum_policy_enabled = false;
    assert(virtio_adapter_is_ready(NULL));
    net_backend_sim_unbind(&s);
    printf("PASS: test_backend_checksum_supported_fallback\n");
}

static void test_backend_busy_backpressure(void) {
    net_backend_sim_t s;
    net_backend_sim_init(&s, NET_BACKEND_SIM_MODE_SOFTWARE_ONLY);
    assert(net_backend_sim_bind_start(&s) == 0);
    net_backend_sim_set_fault(&s, NET_BACKEND_SIM_FAULT_BUSY);
    uint8_t frame[16]; memset(frame, 0, sizeof(frame));
    /* first few TX busy */
    int rc1 = net_backend_sim_tx(&s, frame, 8);
    assert(rc1 != 0);
    net_backend_sim_clear_fault(&s);
    assert(net_backend_sim_tx(&s, frame, 8) == 0);
    net_backend_sim_unbind(&s);
    printf("PASS: test_backend_busy_backpressure\n");
}

static void test_backend_reset_stale_completion(void) {
    net_backend_sim_t s;
    net_backend_sim_init(&s, NET_BACKEND_SIM_MODE_SOFTWARE_ONLY);
    assert(net_backend_sim_bind_start(&s) == 0);
    uint8_t frame[16]; memset(frame, 0, sizeof(frame));
    assert(net_backend_sim_tx(&s, frame, 8) == 0);
    /* simulate reset */
    net_backend_sim_reset(&s);
    /* stale completion should be rejected */
    net_backend_sim_set_fault(&s, NET_BACKEND_SIM_FAULT_STALE_COMPLETION);
    net_backend_sim_poll(&s, 1);
    assert(s.stale_rejected >= 1);
    net_backend_sim_clear_fault(&s);
    net_backend_sim_unbind(&s);
    printf("PASS: test_backend_reset_stale_completion\n");
}

static void test_backend_invalid_completion(void) {
    net_backend_sim_t s;
    net_backend_sim_init(&s, NET_BACKEND_SIM_MODE_SOFTWARE_ONLY);
    assert(net_backend_sim_bind_start(&s) == 0);
    uint8_t frame[16]; memset(frame, 0, sizeof(frame));
    assert(net_backend_sim_tx(&s, frame, 8) == 0);
    net_backend_sim_set_fault(&s, NET_BACKEND_SIM_FAULT_INVALID_COMPLETION);
    net_backend_sim_poll(&s, 1);
    assert(s.failed_tx >= 1);
    net_backend_sim_clear_fault(&s);
    net_backend_sim_unbind(&s);
    printf("PASS: test_backend_invalid_completion\n");
}

static void test_backend_link_loss(void) {
    net_backend_sim_t s;
    net_backend_sim_init(&s, NET_BACKEND_SIM_MODE_SOFTWARE_ONLY);
    assert(net_backend_sim_bind_start(&s) == 0);
    net_backend_sim_set_fault(&s, NET_BACKEND_SIM_FAULT_LINK_LOSS);
    assert(!net_backend_sim_link_up(&s));
    uint8_t frame[16]; memset(frame, 0, sizeof(frame));
    assert(net_backend_sim_tx(&s, frame, 8) != 0);
    net_backend_sim_clear_fault(&s);
    assert(net_backend_sim_link_up(&s));
    net_backend_sim_unbind(&s);
    printf("PASS: test_backend_link_loss\n");
}

int main(void) {
    test_backend_software_only();
    test_backend_checksum_supported_fallback();
    test_backend_busy_backpressure();
    test_backend_reset_stale_completion();
    test_backend_invalid_completion();
    test_backend_link_loss();
    printf("ALL backend sim tests PASSED\n");
    return 0;
}