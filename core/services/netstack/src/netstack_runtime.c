#include "netstack_runtime.h"
#include "loopback.h"
#include "netstack_ipc.h"
#include "socket_table.h"
#include "tcp.h"
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/services/service_ids.h>
#include <bharat/runtime/freestanding_string.h>

int netstack_runtime_identity_from_startup(const struct bharat_user_startup *startup,
                                           netstack_service_identity_t *out_identity) {
    if (!startup || !out_identity) {
        return -1;
    }
    if (startup->bootstrap.boot_session_id == 0ULL ||
        startup->bootstrap.self_process_cap == 0u) {
        return -1;
    }
    memset(out_identity, 0, sizeof(*out_identity));
    out_identity->boot_session_id = startup->bootstrap.boot_session_id;
    out_identity->service_incarnation_id = 0ULL; /* not in startup ABI */
    out_identity->service_id = BHARAT_SERVICE_NETSTACK;
    return 0;
}

int netstack_runtime_init(netstack_runtime_t *rt,
                          const netstack_runtime_config_t *config) {
    if (!rt || !config) {
        return -1;
    }
    memset(rt, 0, sizeof(*rt));
    if (config->identity.service_id != BHARAT_SERVICE_NETSTACK ||
        config->identity.boot_session_id == 0ULL) {
        return -1;
    }
    if (config->external_backend.poll == NULL &&
        (config->external_backend.ctx != NULL || config->external_backend.is_ready != NULL)) {
        return -1;
    }

    socket_table_init();
    netstack_ipc_init();
    tcp_retx_reset_all();
    loopback_set_deferred(config->deferred_loopback ? 1 : 0);

    rt->identity = config->identity;
    rt->external_backend = config->external_backend;
    rt->external_ready = config->external_backend.poll != NULL &&
                         (config->external_backend.is_ready == NULL ||
                          config->external_backend.is_ready(config->external_backend.ctx));
    rt->initialized = true;
    return 0;
}

int32_t netstack_runtime_step(netstack_runtime_t *rt, uint32_t packet_budget) {
    if (!rt || !rt->initialized) {
        return NETSTACK_IPC_ERR_STATE;
    }
    if (packet_budget > NETSTACK_LOOP_MAX_BUDGET) {
        packet_budget = NETSTACK_LOOP_MAX_BUDGET;
    }

    int32_t work = 0;

    /* Bounded deferred loopback delivery first so TCP state progresses. */
    int drained = loopback_drain(packet_budget);
    if (drained > 0) {
        work += drained;
        rt->total_packets += (uint32_t)drained;
    }

    /* External backend poll is optional and bounded; never claim readiness
     * when no real backend is bound. */
    if (rt->external_backend.poll) {
        rt->external_backend.poll(rt->external_backend.ctx, packet_budget);
        rt->external_ready = rt->external_backend.is_ready == NULL ||
                             rt->external_backend.is_ready(rt->external_backend.ctx);
    }

    /* Run due TCP retransmission and TIME_WAIT timers. */
    int timer_events = tcp_timer_tick();
    if (timer_events > 0) {
        work += timer_events;
    }

    rt->step_count++;
    return work;
}

uint64_t netstack_runtime_next_wait_ms(const netstack_runtime_t *rt) {
    if (!rt || !rt->initialized) {
        return UINT64_MAX;
    }
    uint64_t timer_wait = tcp_next_wait_ms();
    if (rt->external_ready) {
        /* Poll an active network backend on a finite cadence instead of blocking
         * forever on IPC, without busy-spinning. */
        const uint64_t backend_poll_ms = 1ULL;
        if (timer_wait == UINT64_MAX || timer_wait > backend_poll_ms) {
            timer_wait = backend_poll_ms;
        }
    }
    return timer_wait;
}

bool netstack_runtime_external_ready(const netstack_runtime_t *rt) {
    return rt && rt->initialized && rt->external_ready;
}
