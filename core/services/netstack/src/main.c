#include <stddef.h>
#include "socket_table.h"
#include "driver_virtio_adapter.h"
#include "bharat/component_version.h"
#include "bharat/buildinfo.h"
#include <bharat/runtime/runtime.h>
#include "ipv4.h"
#include "tcp.h"
#include <bharat/bh_native.h>
#include <bharat/uapi/time/time.h>

BHARAT_REGISTER_COMPONENT(
    BHARAT_COMPONENT_NAME,
    BHARAT_COMPONENT_KIND,
    BHARAT_COMPONENT_VERSION,
    BHARAT_COMPONENT_IFACE,
    0, /* abi version */
    BHARAT_COMPONENT_CHANNEL,
    BHARAT_GIT_SHA,
    BHARAT_GIT_DIRTY,
    BHARAT_BUILD_EPOCH,
    BHARAT_BUILD_TIME_UTC
);



extern int virtio_net_poll(void *device);

static uint64_t netstack_clock_ms(void *ctx) {
    (void)ctx;
    bh_time_t now_ns = 0;
    if (bh_time_get(BH_CLOCK_MONOTONIC, &now_ns) != 0) {
        return 0;
    }
    return (uint64_t)now_ns / 1000000ULL;
}

static void service_poll_drivers(int budget) {
    // Poll the virtio adapter for RX/TX events.
    // In a real implementation, we would pass the actual device pointer.
    (void)budget;
    virtio_net_poll(NULL);
}

static void service_run_timers(void) {
    // Process TCP retransmission and TIME_WAIT timers
    (void)tcp_timer_tick();
}

static void service_run_deferred_work(void) {
    // Process socket wakeups and callback dispatch
}

int main(void) {
    // Scaffold daemon phase 2

    // Initialize stack modules
    socket_table_init();
    tcp_set_clock(netstack_clock_ms, NULL);
    virtio_adapter_init();

    // Set standard QEMU User Networking IP (10.0.2.15)
    ipv4_set_local_ip(IPV4_ADDR(10, 0, 2, 15));

    while(1) {
        // Run bounded polling loop for driver, timers, or ARP timeouts in future
        service_poll_drivers(64); // Process up to 64 packets per loop
        service_run_timers();
        service_run_deferred_work();

        // In the stub environment, break to avoid 100% CPU usage
        // due to non-blocking stubs. In a real environment, we would
        // use a bounded sleep, yield, or wait on an event.
#ifdef BHARAT_PERSONALITY_NONE
        // Wait or yield if we can, but since this is phase 2, we actually want to poll.
        // We'll sleep briefly to avoid locking up.
        // For a bare-metal loop in stub mode, we just let it run.
#endif
    }

    return 0;
}
