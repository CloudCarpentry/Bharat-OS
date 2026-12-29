#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "ipv4.h"
#include "driver_virtio_adapter.h"
#include "netstack_runtime.h"
#include "netstack_transfer.h"
#include "netstack_transport.h"
#include "tcp.h"
#include "bharat/component_version.h"
#include "bharat/buildinfo.h"
#include <bharat/bh_native.h>
#include <bharat/ipc/ipc.h>
#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/services/service_ids.h>
#include <bharat/uapi/time/time.h>
#include <ipc_user.h>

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

#define NETSTACK_SERVICE_NAME "netstack"
#define NETSTACK_TIMER_WAIT_MAX_TICKS 10U

static uint64_t netstack_clock_ms(void *ctx) {
    (void)ctx;
    bh_time_t now_ns = 0;
    if (bh_time_get(BH_CLOCK_MONOTONIC, &now_ns) != 0) {
        return 0;
    }
    return (uint64_t)now_ns / 1000000ULL;
}

/* Trusted transfer-capability checker hook. Production must install a real
 * kernel memory-capability validator here; until then the default fails
 * closed (no transfer buffer can be registered). */
static int32_t netstack_transfer_cap_check_default(void *ctx, uint32_t cap_handle,
                                                   uint64_t owner_id, uint32_t rights) {
    (void)ctx;
    (void)cap_handle;
    (void)owner_id;
    (void)rights;
    return NETSTACK_IPC_ERR_DENIED;
}

int main(void) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    netstack_service_identity_t identity;
    if (netstack_runtime_identity_from_startup(startup, &identity) != 0) {
        bharat_runtime_log("NETSTACK: FAILED_MISSING_IDENTITY\n");
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_STATUS_ERR_PERM);
        return 1;
    }

    netstack_runtime_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.identity = identity;
    cfg.deferred_loopback = true;
    /* No authorized device-manager backend has been bound in this service.
     * Poll and readiness callbacks still fail closed while unbound. */
    cfg.external_backend.ctx = NULL;
    cfg.external_backend.poll = virtio_adapter_poll;
    cfg.external_backend.is_ready = virtio_adapter_is_ready;

    netstack_runtime_t runtime;
    if (netstack_runtime_init(&runtime, &cfg) != 0) {
        bharat_runtime_log("NETSTACK: FAILED_INIT\n");
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_STATUS_ERR_INTERNAL);
        return 1;
    }

    tcp_set_clock(netstack_clock_ms, NULL);
    {
        netstack_transfer_cap_check_t check = {
            .ctx = NULL,
            .check = netstack_transfer_cap_check_default,
        };
        netstack_transfer_init(&check);
    }

    netstack_native_service_t service;
    netstack_native_init(&service, &identity);

    /* Keep prior QEMU user-net local address for future driver integration. */
    (void)ipv4_set_local_ip(IPV4_ADDR(10, 0, 2, 15));

    uint32_t send_cap = 0u;
    uint32_t receive_cap = 0u;
    if (ipc_endpoint_create(&send_cap, &receive_cap) != 0) {
        bharat_runtime_log("NETSTACK: FAILED_ENDPOINT\n");
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_STATUS_ERR_NO_MEMORY);
        return 1;
    }
    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0) != 0) {
        return 1;
    }
    if (namesvc_register(NETSTACK_SERVICE_NAME, BHARAT_SERVICE_NETSTACK,
                         send_cap, NETSTACK_COMPACT_ABI_DRAFT, 0) != NAMESVC_STATUS_OK) {
        bharat_runtime_log("NETSTACK: FAILED_NAMESVC\n");
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_IPC_STATUS_ERR_ENDPOINT);
        return 1;
    }

    bharat_runtime_log("NETSTACK: READY\n");
    if (!netstack_runtime_external_ready(&runtime)) {
        bharat_runtime_log("NETSTACK: EXTERNAL_NETWORK_BLOCKED\n");
    }
    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) != 0) {
        return 1;
    }

    bharat_ipc_answer_t answer;
    memset(&answer, 0, sizeof(answer));
    uint8_t req_buf[BHARAT_IPC_CONTRACT_PAYLOAD_MAX];

    for (;;) {
        bharat_ipc_msg_header_t header;
        bh_ipc_receive_envelope_v1_t envelope;
        memset(&header, 0, sizeof(header));
        memset(&envelope, 0, sizeof(envelope));
        memset(req_buf, 0, sizeof(req_buf));

        uint64_t wait_ms = netstack_runtime_next_wait_ms(&runtime);
        uint64_t ticks = UINT64_MAX;
        if (wait_ms != UINT64_MAX) {
            if (wait_ms == 0ULL) {
                ticks = 1U;
            } else if (wait_ms > NETSTACK_TIMER_WAIT_MAX_TICKS) {
                ticks = NETSTACK_TIMER_WAIT_MAX_TICKS;
            } else {
                ticks = wait_ms;
            }
        }

        int32_t recv_st = bharat_ipc_answer_and_recv(
            &answer, receive_cap, &header, req_buf,
            (uint32_t)sizeof(req_buf), ticks, &envelope);
        memset(&answer, 0, sizeof(answer));

        (void)netstack_runtime_step(&runtime, 16U);

        if (recv_st != BHARAT_IPC_STATUS_OK) {
            if (recv_st == BHARAT_IPC_STATUS_NOTIFIED) {
                continue;
            }
            /* Timeout or transient receive failure: loop resumes with a
             * bounded wait, never an unbounded spin. */
            continue;
        }

        netstack_compact_req_t creq;
        memset(&creq, 0, sizeof(creq));
        if (header.payload_size == (uint32_t)sizeof(creq)) {
            memcpy(&creq, req_buf, sizeof(creq));
        }
        netstack_compact_resp_t cresp;
        (void)netstack_native_dispatch(&service, &envelope, &header, &creq, &cresp);

        if (envelope.authority_cap != 0u) {
            (void)bharat_ipc_endpoint_close(envelope.authority_cap);
        }
        if (envelope.reply_send_cap == 0u) {
            continue;
        }
        answer = (bharat_ipc_answer_t){
            .reply_cap = (bharat_ipc_endpoint_t)envelope.reply_send_cap,
            .header = {
                .header_version = BHARAT_IPC_HEADER_VERSION_V1,
                .service_id = BHARAT_SERVICE_NETSTACK,
                .interface_version = NETSTACK_COMPACT_ABI_DRAFT,
                .opcode = header.opcode,
                .message_id = header.message_id,
                .status = cresp.status,
                .payload_size = (uint32_t)sizeof(cresp),
            },
            .payload = &cresp,
        };
    }

    return 0;
}
