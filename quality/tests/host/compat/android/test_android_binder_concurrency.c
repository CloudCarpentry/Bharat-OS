#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <time.h>
#include <pthread.h>
#include <sched.h>
#include "binder_protocol_host_support.h"

/* Mock for bh_translation_event_record in host test environments */
void bh_translation_event_record(int event) {
    (void)event;
}

#define CONC_MAX_ATTEMPTS 20000000
#define CONC_MAX_CLIENTS 4
#define CONC_MAX_WORKERS 2

typedef struct {
    bp_ctx_t server;
    bp_user_t server_user;
    android_binder_handle_t service;
} server_env_t;

typedef struct {
    server_env_t* env;
    bp_ctx_t client;
    bp_user_t user;
    uint32_t thread_id;
    uint32_t pid;
    uint32_t cycles;
    int errors;
} client_thread_t;

typedef struct {
    server_env_t* env;
    bp_user_t user;
    uint32_t thread_id;
    int total;
    int* handled;
    int errors;
} server_worker_t;

/*
 * Server workers share one Binder process context but each worker thread has
 * its own userspace read/write buffers. Route user-copy callbacks to the
 * calling thread's arena through a thread-local pointer that the protocol
 * lock protects during each callback.
 */
static __thread bp_user_t* g_thread_user;

static int tls_copy_from(void* user, void* dst, uint64_t addr, size_t n) {
    (void)user;
    if (!g_thread_user) {
        return -1;
    }
    return bp_copy_from_cb(g_thread_user, dst, addr, n);
}

static int tls_copy_to(void* user, uint64_t addr, const void* src, size_t n) {
    (void)user;
    if (!g_thread_user) {
        return -1;
    }
    return bp_copy_to_cb(g_thread_user, addr, src, n);
}

static void reset_all(void) {
    android_binder_dist_reset();
    android_binder_protocol_reset();
}

static int setup_server(server_env_t* env, uint32_t service_id) {
    reset_all();
    memset(env, 0, sizeof(*env));
    bp_user_init(&env->server_user, 0x700000000ULL);
    memset(&env->service, 0, sizeof(env->service));
    if (android_binder_node_register(service_id, 0, 60,
                                     ANDROID_SEC_SID_SYSTEM_SERVER,
                                     &env->service) != 0) {
        return -1;
    }
    if (bp_ctx_init(&env->server, &env->server_user, ANDROID_BINDER_ABI_X86_64,
                    ANDROID_BINDER_DOMAIN_BINDER, 60, 6000,
                    ANDROID_SEC_SID_SYSTEM_SERVER, 0) != 0) {
        return -1;
    }
    if (android_binder_protocol_set_service(&env->server.proto,
                                            &env->service) != 0) {
        return -1;
    }
    env->server.proto.copy.from_user = tls_copy_from;
    env->server.proto.copy.to_user = tls_copy_to;
    env->server.proto.copy.user = NULL;
    return 0;
}

static int retry_send(bp_ctx_t* c, uint32_t thread_id, uint32_t handle,
                      uint32_t code, const void* payload,
                      uint32_t payload_size, bp_bwr_t* out) {
    bp_writer_t w;
    for (int attempt = 0; attempt < CONC_MAX_ATTEMPTS; attempt++) {
        bp_writer_init(&w, c->user, c->abi);
        if (bp_writer_add_txn(&w, 0, handle, code, 0U, 0U, 0U,
                              payload, payload_size) != 0) {
            return -1000;
        }
        int rc = bp_ioctl_write_read_thread(c, thread_id, &w, 512, out);
        if (rc != ANDROID_BINDER_PROTO_ERR_BUSY) {
            return rc;
        }
        sched_yield();
    }
    return ANDROID_BINDER_PROTO_ERR_BUSY;
}

static int retry_read(bp_ctx_t* c, uint32_t thread_id, uint32_t read_size,
                      bp_bwr_t* out) {
    for (int attempt = 0; attempt < CONC_MAX_ATTEMPTS; attempt++) {
        int rc = bp_ioctl_write_read_thread(c, thread_id, NULL, read_size, out);
        if (rc != ANDROID_BINDER_PROTO_ERR_BUSY) {
            return rc;
        }
        sched_yield();
    }
    return ANDROID_BINDER_PROTO_ERR_BUSY;
}

static int retry_init(bp_ctx_t* c, bp_user_t* u, uint32_t pid) {
    for (int attempt = 0; attempt < CONC_MAX_ATTEMPTS; attempt++) {
        bp_user_init(u, 0x100000000ULL + (uint64_t)pid * 0x1000000ULL);
        int rc = bp_ctx_init(c, u, ANDROID_BINDER_ABI_X86_64,
                             ANDROID_BINDER_DOMAIN_BINDER, pid,
                             1600U + pid, ANDROID_SEC_SID_APP, 0);
        if (rc != ANDROID_BINDER_PROTO_ERR_BUSY) {
            return rc;
        }
        sched_yield();
    }
    return ANDROID_BINDER_PROTO_ERR_BUSY;
}

static int retry_bind(android_binder_protocol_t* proto,
                      android_binder_handle_t* service) {
    for (int attempt = 0; attempt < CONC_MAX_ATTEMPTS; attempt++) {
        int rc = android_binder_protocol_bind_handle(proto, 1U, service);
        if (rc != ANDROID_BINDER_PROTO_ERR_BUSY) {
            return rc;
        }
        sched_yield();
    }
    return ANDROID_BINDER_PROTO_ERR_BUSY;
}

static int retry_close(android_binder_protocol_t* proto) {
    for (int attempt = 0; attempt < CONC_MAX_ATTEMPTS; attempt++) {
        int rc = android_binder_protocol_close(proto);
        if (rc != ANDROID_BINDER_PROTO_ERR_BUSY) {
            return rc;
        }
        sched_yield();
    }
    return ANDROID_BINDER_PROTO_ERR_BUSY;
}

static int retry_read_user(bp_ctx_t* c, bp_user_t* u, uint32_t thread_id,
                           uint32_t read_size, bp_bwr_t* out) {
    for (int attempt = 0; attempt < CONC_MAX_ATTEMPTS; attempt++) {
        int rc = bp_ctx_user_ioctl_write_read_thread(c, u, thread_id, NULL,
                                                     read_size, out);
        if (rc != ANDROID_BINDER_PROTO_ERR_BUSY) {
            return rc;
        }
        sched_yield();
    }
    return ANDROID_BINDER_PROTO_ERR_BUSY;
}

static int retry_reply_user(bp_ctx_t* c, bp_user_t* u, uint32_t thread_id,
                            uint32_t code, const void* payload,
                            uint32_t payload_size, bp_bwr_t* out) {
    bp_writer_t w;
    for (int attempt = 0; attempt < CONC_MAX_ATTEMPTS; attempt++) {
        bp_writer_init(&w, u, c->abi);
        if (bp_writer_add_txn(&w, 1, 0U, code, 0U, 0U, 0U,
                              payload, payload_size) != 0) {
            return -1000;
        }
        /* Read one completion so a reply write does not consume the next
         * queued transaction into an ignored read buffer. */
        int rc = bp_ctx_user_ioctl_write_read_thread(c, u, thread_id,
                                                     &w, 4, out);
        if (rc != ANDROID_BINDER_PROTO_ERR_BUSY) {
            return rc;
        }
        sched_yield();
    }
    return ANDROID_BINDER_PROTO_ERR_BUSY;
}


static int retry_free_buffer(bp_ctx_t* c, bp_user_t* u, uint32_t thread_id,
                             uint64_t addr) {
    for (int attempt = 0; attempt < CONC_MAX_ATTEMPTS; attempt++) {
        int rc = bp_ctx_user_free_buffer(c, u, thread_id, addr, NULL);
        if (rc != ANDROID_BINDER_PROTO_ERR_BUSY) {
            return rc;
        }
        sched_yield();
    }
    return ANDROID_BINDER_PROTO_ERR_BUSY;
}

static void* server_worker_main(void* arg) {
    server_worker_t* w = (server_worker_t*)arg;
    g_thread_user = &w->user;
    bp_bwr_t bwr;
    bp_event_t ev[BP_MAX_EVENTS];
    uint8_t reply[4];

    while (__atomic_load_n(w->handled, __ATOMIC_ACQUIRE) < w->total) {
        int rc = retry_read_user(&w->env->server, &w->user, w->thread_id,
                                 512, &bwr);
        if (rc != ANDROID_BINDER_PROTO_OK) {
            w->errors++;
            break;
        }
        if (bwr.read_consumed == 0U) {
            sched_yield();
            continue;
        }
        int n = bp_user_parse_events(&w->user, w->env->server.abi,
                                     (uint32_t)bwr.read_consumed, ev,
                                     BP_MAX_EVENTS);
        if (n < 0) {
            w->errors++;
            break;
        }
        for (int _fi = 0; _fi < n; _fi++) {
            if (ev[_fi].data_buffer) {
                (void)retry_free_buffer(&w->env->server, &w->user,
                                        w->thread_id,
                                        ev[_fi].data_buffer);
            }
        }
        for (int i = 0; i < n; i++) {
            if (ev[i].cmd != ANDROID_BINDER_BR_TRANSACTION_64) {
                continue;
            }
            uint32_t reply_code = ev[i].code ^ 0xFFFFU;
            reply[0] = (uint8_t)(reply_code & 0xffU);
            reply[1] = (uint8_t)((reply_code >> 8) & 0xffU);
            reply[2] = (uint8_t)((reply_code >> 16) & 0xffU);
            reply[3] = (uint8_t)((reply_code >> 24) & 0xffU);
            rc = retry_reply_user(&w->env->server, &w->user, w->thread_id,
                                  reply_code, reply, sizeof(reply), &bwr);
            if (rc != ANDROID_BINDER_PROTO_OK) {
                w->errors++;
                break;
            }
            __atomic_fetch_add(w->handled, 1, __ATOMIC_RELEASE);
        }
    }
    return NULL;
}

static void* client_thread_main(void* arg) {
    client_thread_t* c = (client_thread_t*)arg;
    int rc = retry_init(&c->client, &c->user, c->pid);
    if (rc != ANDROID_BINDER_PROTO_OK) {
        c->errors++;
        return NULL;
    }
    rc = retry_bind(&c->client.proto, &c->env->service);
    if (rc != ANDROID_BINDER_PROTO_OK) {
        c->errors++;
        (void)retry_close(&c->client.proto);
        return NULL;
    }

    bp_bwr_t bwr;
    bp_event_t ev[BP_MAX_EVENTS];
    for (uint32_t i = 0; i < c->cycles; i++) {
        uint32_t code = 0x1000U + c->thread_id * 0x100U + i;
        uint8_t payload[4];
        payload[0] = (uint8_t)(code & 0xffU);
        payload[1] = (uint8_t)((code >> 8) & 0xffU);
        payload[2] = 0x5AU;
        payload[3] = (uint8_t)c->thread_id;
        rc = retry_send(&c->client, ANDROID_BINDER_PROTO_PRIMARY_THREAD_ID,
                        1U, code, payload, sizeof(payload), &bwr);
        if (rc != ANDROID_BINDER_PROTO_OK) {
            c->errors++;
            break;
        }
        int n = bp_parse_events(&c->client, (uint32_t)bwr.read_consumed, ev,
                                BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) retry_free_buffer(&c->client, &c->user, ANDROID_BINDER_PROTO_PRIMARY_THREAD_ID, ev[_fi].data_buffer);
        if (n != 1 || ev[0].cmd != ANDROID_BINDER_BR_TRANSACTION_COMPLETE) {
            c->errors++;
            break;
        }

        int got_reply = 0;
        for (int attempt = 0;
             attempt < 1000000 && got_reply == 0;
             attempt++) {
            rc = retry_read(&c->client, ANDROID_BINDER_PROTO_PRIMARY_THREAD_ID,
                            512, &bwr);
            if (rc != ANDROID_BINDER_PROTO_OK) {
                c->errors++;
                break;
            }
            if (bwr.read_consumed == 0U) {
                sched_yield();
                continue;
            }
            n = bp_parse_events(&c->client, (uint32_t)bwr.read_consumed, ev,
                                BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) retry_free_buffer(&c->client, &c->user, ANDROID_BINDER_PROTO_PRIMARY_THREAD_ID, ev[_fi].data_buffer);
            if (n < 0) {
                c->errors++;
                break;
            }
            for (int e = 0; e < n; e++) {
                if (ev[e].cmd == ANDROID_BINDER_BR_REPLY_64) {
                    uint32_t expected = code ^ 0xFFFFU;
                    if (ev[e].code != expected ||
                        ev[e].payload_size != 4U ||
                        bp_get32(ev[e].payload) != expected) {
                        c->errors++;
                        break;
                    }
                    got_reply = 1;
                }
            }
        }
        if (c->errors != 0 || got_reply == 0) {
            if (got_reply == 0 && c->errors == 0) {
                c->errors++;
            }
            break;
        }
    }
    rc = retry_close(&c->client.proto);
    if (rc != ANDROID_BINDER_PROTO_OK) {
        c->errors++;
    }
    return NULL;
}

static double run_scenario(const char* name, uint32_t num_clients,
                           uint32_t num_workers, uint32_t cycles_per_client,
                           uint32_t service_id) {
    server_env_t env;
    assert(setup_server(&env, service_id) == 0);

    int total = (int)(num_clients * cycles_per_client);
    int handled = 0;

    if (num_workers > 1U) {
        uint32_t mt = num_workers;
        g_thread_user = &env.server_user;
        bp_put32(env.server_user.mem + 0x90U, mt);
        assert(android_binder_protocol_ioctl(
                   &env.server.proto, ANDROID_BINDER_CMD_SET_MAX_THREADS,
                   env.server_user.base + 0x90U) == 0);
        for (uint32_t i = 1; i < num_workers; i++) {
            uint32_t token = 0U;
            assert(android_binder_protocol_thread_register(
                       &env.server.proto, i + 1U, &token) == 0);
        }
    }

    server_worker_t workers[CONC_MAX_WORKERS];
    pthread_t worker_threads[CONC_MAX_WORKERS];
    for (uint32_t i = 0; i < num_workers; i++) {
        memset(&workers[i], 0, sizeof(workers[i]));
        bp_user_init(&workers[i].user,
                     0x900000000ULL + (uint64_t)i * 0x10000000ULL);
        workers[i].env = &env;
        workers[i].thread_id =
            i == 0U ? ANDROID_BINDER_PROTO_PRIMARY_THREAD_ID : i + 1U;
        workers[i].total = total;
        workers[i].handled = &handled;
    }

    client_thread_t clients[CONC_MAX_CLIENTS];
    pthread_t client_threads[CONC_MAX_CLIENTS];

    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);

    for (uint32_t i = 0; i < num_workers; i++) {
        assert(pthread_create(&worker_threads[i], NULL, server_worker_main,
                              &workers[i]) == 0);
    }
    for (uint32_t i = 0; i < num_clients; i++) {
        memset(&clients[i], 0, sizeof(clients[i]));
        clients[i].env = &env;
        clients[i].thread_id = i + 1U;
        clients[i].pid = 400U + i;
        clients[i].cycles = cycles_per_client;
        assert(pthread_create(&client_threads[i], NULL, client_thread_main,
                              &clients[i]) == 0);
    }

    for (uint32_t i = 0; i < num_clients; i++) {
        assert(pthread_join(client_threads[i], NULL) == 0);
    }
    for (uint32_t i = 0; i < num_workers; i++) {
        assert(pthread_join(worker_threads[i], NULL) == 0);
    }
    clock_gettime(CLOCK_MONOTONIC, &end);

    for (uint32_t i = 0; i < num_clients; i++) {
        if (clients[i].errors != 0) {
            printf("    client %u errors=%d\n", i, clients[i].errors);
        }
        assert(clients[i].errors == 0);
    }
    for (uint32_t i = 0; i < num_workers; i++) {
        assert(workers[i].errors == 0);
    }
    assert(handled == total);
    assert(retry_close(&env.server.proto) == 0);
    assert(android_binder_protocol_active_context_count() == 0U);

    uint64_t elapsed_ns =
        (uint64_t)(end.tv_sec - start.tv_sec) * 1000000000ULL +
        (uint64_t)(end.tv_nsec - start.tv_nsec);
    if (elapsed_ns == 0U) {
        elapsed_ns = 1U;
    }
    double seconds = (double)elapsed_ns / 1e9;
    double cycles_per_sec = (double)total / seconds;
    double us_per_tx = (double)elapsed_ns / (double)total / 1000.0;
    printf("  %s: clients=%u workers=%u tx=%d elapsed_ns=%llu "
           "tx_per_sec=%.0f us_per_tx=%.2f\n",
           name, num_clients, num_workers, total,
           (unsigned long long)elapsed_ns, cycles_per_sec, us_per_tx);
    return cycles_per_sec;
}

int main(void) {
    printf("Running test_android_binder_concurrency (host pthread serialization suite)...\n");
    printf("  Synchronization contract: bounded non-blocking protocol try-lock;\n");
    printf("  a collision returns BUSY and the host test retries.\n");

    double t1 = run_scenario("multi-client/single-worker", 4U, 1U, 40U, 800U);
    double t2 = run_scenario("multi-client/multi-worker", 2U, 2U, 60U, 801U);
    printf("  concurrent host throughput snapshot: %.0f and %.0f tx/sec\n", t1, t2);

    printf("test_android_binder_concurrency passed!\n");
    return 0;
}
