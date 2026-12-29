#ifndef NETSTACK_RUNTIME_H
#define NETSTACK_RUNTIME_H

#include <stdint.h>
#include <stdbool.h>
#include <bharat/uapi/init/bootstrap.h>
#include "netstack_auth.h"

/* Native netstack service startup and bounded event-loop runtime.
 *
 * Startup reports basic service initialization readiness only. External
 * network readiness is tracked separately and stays false until a bound real
 * backend reports initialized link readiness. */
#define NETSTACK_LOOP_MAX_BUDGET 64u

typedef struct {
    void *ctx;
    void (*poll)(void *ctx, uint32_t budget);
    /* Optional explicit readiness query. When NULL, a poll callback alone is
     * treated as ready for legacy host fixtures; production binds a backend
     * that supplies this callback and verifies its own initialized/link state. */
    bool (*is_ready)(void *ctx);
} netstack_runtime_backend_t;

typedef struct {
    netstack_service_identity_t identity;
    bool deferred_loopback;
    netstack_runtime_backend_t external_backend; /* poll == NULL: no external backend */
} netstack_runtime_config_t;

typedef struct {
    netstack_service_identity_t identity;
    bool initialized;
    bool external_ready;
    netstack_runtime_backend_t external_backend;
    uint32_t step_count;
    uint32_t total_packets;
} netstack_runtime_t;

/* Build trusted service identity from boot startup data. Fails closed when
 * startup identity is absent or incomplete. service_incarnation_id is 0
 * because the current startup ABI does not supply it (documented blocker). */
int netstack_runtime_identity_from_startup(const struct bharat_user_startup *startup,
                                           netstack_service_identity_t *out_identity);

/* Initialize socket table, IPC metadata, loopback mode and identity checks.
 * Fails explicitly if identity is missing/invalid or a backend advertises
 * availability without a poll callback. Does not report READY. */
int netstack_runtime_init(netstack_runtime_t *rt,
                          const netstack_runtime_config_t *config);

/* Process one bounded iteration: bounded deferred loopback work, bounded
 * external backend poll when a backend is bound, and due TCP timers.
 * Returns the number of work items processed, or a negative netstack status. */
int32_t netstack_runtime_step(netstack_runtime_t *rt, uint32_t packet_budget);

/* Milliseconds until the next TCP timer deadline, or UINT64_MAX when none. */
uint64_t netstack_runtime_next_wait_ms(const netstack_runtime_t *rt);

bool netstack_runtime_external_ready(const netstack_runtime_t *rt);

#endif /* NETSTACK_RUNTIME_H */
