#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>

#include "checksum.h"
#include "ipv4.h"
#include "netbuf.h"
#include "netstack_ipc.h"
#include "socket_table.h"
#include "tcp.h"
#include "udp.h"

int arp_resolve(uint32_t ip, uint8_t *mac) { (void)ip; (void)mac; return -1; }
int ethernet_tx(netbuf_t *nb, const uint8_t *dst_mac, uint16_t proto) {
    (void)nb; (void)dst_mac; (void)proto; return -1;
}

static const uint32_t LOOP_IP = IPV4_ADDR(127, 0, 0, 1);
static const uint32_t LOCAL_IP = IPV4_ADDR(10, 0, 2, 15);
static uint64_t g_now_ms = 1000ULL;
static uint64_t fake_clock_ms(void *ctx) { (void)ctx; return g_now_ms; }

static const uint8_t TEST_SECRET[16] = {
    0x19, 0x28, 0x37, 0x46, 0x55, 0x64, 0x73, 0x82,
    0x91, 0xA0, 0xAF, 0xBE, 0xCD, 0xDC, 0xEB, 0xFA
};

#define SIM_QUEUE_CAP 512u
static uint32_t g_total_bytes = 0u;
static uint32_t g_rx_count = 0u;

typedef struct {
    netbuf_t nb;
    uint32_t src_ip;
    uint32_t dst_ip;
    uint64_t deliver_at;
    uint32_t order;
} sim_event_t;

static sim_event_t g_sim_events[SIM_QUEUE_CAP];
static uint32_t g_sim_event_count = 0u;
static uint32_t g_sim_order_counter = 0u;
static uint32_t g_sim_rng_state = 0xC0FFEE01u;

typedef struct {
    int impair;
    uint32_t delay_ms;
    uint32_t jitter_ms;
    uint32_t data_loss_pct;
    uint32_t ack_loss_pct;
    uint32_t dup_pct;
    uint64_t max_sched[2];
    uint32_t dropped_data;
    uint32_t dropped_ack;
    uint32_t duplicated;
    uint32_t reordered;
} sim_config_t;
static sim_config_t g_sim;

static uint32_t sim_rand(void) {
    uint32_t x = g_sim_rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_sim_rng_state = x;
    return x;
}

static void sim_reset(uint64_t seed) {
    memset(&g_sim, 0, sizeof(g_sim));
    memset(g_sim_events, 0, sizeof(g_sim_events));
    g_sim_event_count = 0u;
    g_sim_order_counter = 0u;
    g_sim_rng_state = (uint32_t)seed;
    g_sim.delay_ms = 20u;
}

static int sim_schedule(const netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip,
                        uint64_t deliver_at) {
    if (g_sim_event_count >= SIM_QUEUE_CAP) {
        return -1;
    }
    sim_event_t *ev = &g_sim_events[g_sim_event_count++];
    ev->nb = *nb;
    ev->src_ip = src_ip;
    ev->dst_ip = dst_ip;
    ev->deliver_at = deliver_at;
    ev->order = ++g_sim_order_counter;
    return 0;
}

#define SIM_CPORT 40000u
#define SIM_SPORT 8080u
#define SIM_WINDOW 8192u

static uint32_t g_sim_cport = SIM_CPORT;
static uint32_t g_sim_sport = SIM_SPORT;

static uint8_t sim_pattern(uint32_t index) {
    return (uint8_t)((index * 37u + 11u) & 0xffu);
}

static int sim_hook(netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip, void *ctx) {
    (void)ctx;
    if (!nb || netbuf_len(nb) < sizeof(tcphdr_t)) {
        return -1;
    }
    tcphdr_t *h = (tcphdr_t *)netbuf_data(nb);
    if (h->doff < 5u) {
        return -1;
    }
    uint16_t src_port = bnet_ntohs(h->source);
    uint16_t dst_port = bnet_ntohs(h->dest);
    uint16_t hdr_len = (uint16_t)(h->doff * 4u);
    if (netbuf_len(nb) < hdr_len) {
        return -1;
    }
    uint16_t payload_len = (uint16_t)(netbuf_len(nb) - hdr_len);
    int ack_only = (payload_len == 0u && h->ack && !h->syn && !h->fin && !h->rst);
    int dir = -1;
    if (src_port == g_sim_cport && dst_port == g_sim_sport) {
        dir = 0;
    } else if (src_port == g_sim_sport && dst_port == g_sim_cport) {
        dir = 1;
    } else {
        return -1;
    }

    if (g_sim.impair) {
        if (ack_only) {
            if (g_sim.ack_loss_pct > 0u && (sim_rand() % 100u) < g_sim.ack_loss_pct) {
                g_sim.dropped_ack++;
                return 0;
            }
        } else {
            if (g_sim.data_loss_pct > 0u && (sim_rand() % 100u) < g_sim.data_loss_pct) {
                g_sim.dropped_data++;
                return 0;
            }
        }
    }

    uint32_t delay = g_sim.delay_ms;
    if (g_sim.jitter_ms > 0u) {
        delay += sim_rand() % (g_sim.jitter_ms + 1u);
    }
    uint64_t deliver_at = g_now_ms + delay;
    if (g_sim.impair && deliver_at < g_sim.max_sched[dir]) {
        g_sim.reordered++;
    } else {
        g_sim.max_sched[dir] = deliver_at;
    }

    if (sim_schedule(nb, src_ip, dst_ip, deliver_at) != 0) {
        return -1;
    }

    if (g_sim.impair && g_sim.dup_pct > 0u &&
        (sim_rand() % 100u) < g_sim.dup_pct) {
        uint32_t dup_delay = 5u + (sim_rand() % 15u);
        if (sim_schedule(nb, src_ip, dst_ip, deliver_at + dup_delay) != 0) {
            return -1;
        }
        g_sim.duplicated++;
    }
    return 0;
}

static int sim_deliver_due(uint64_t now_ms) {
    int delivered = 0;
    for (;;) {
        int idx = -1;
        uint64_t best_time = UINT64_MAX;
        uint32_t best_order = UINT32_MAX;
        for (uint32_t i = 0; i < g_sim_event_count; i++) {
            const sim_event_t *ev = &g_sim_events[i];
            if (ev->deliver_at > now_ms) {
                continue;
            }
            if (ev->deliver_at < best_time ||
                (ev->deliver_at == best_time && ev->order < best_order)) {
                idx = (int)i;
                best_time = ev->deliver_at;
                best_order = ev->order;
            }
        }
        if (idx < 0) {
            break;
        }
        sim_event_t ev = g_sim_events[idx];
        g_sim_event_count--;
        g_sim_events[idx] = g_sim_events[g_sim_event_count];
        assert(tcp_rx(&ev.nb, ev.src_ip, ev.dst_ip) == 0);
        delivered++;
    }
    return delivered;
}

static int sim_next_time(uint64_t now_ms, uint64_t *out) {
    uint64_t next = UINT64_MAX;
    for (uint32_t i = 0; i < g_sim_event_count; i++) {
        if (g_sim_events[i].deliver_at < next) {
            next = g_sim_events[i].deliver_at;
        }
    }
    uint64_t timer_deadline = 0;
    if (tcp_next_timer_deadline(&timer_deadline) && timer_deadline < next) {
        next = timer_deadline;
    }
    if (next == UINT64_MAX) {
        return 0;
    }
    if (next <= now_ms) {
        next = now_ms + 1u;
    }
    *out = next;
    return 1;
}

static uint32_t sim_server_deliver(int id, uint32_t src_ip, uint16_t src_port,
                                   const uint8_t *data, uint16_t len,
                                   uint32_t *out_window) {
    (void)id; (void)src_ip; (void)src_port;
    for (uint32_t i = 0; i < (uint32_t)len; i++) {
        assert(g_rx_count < g_total_bytes);
        assert(data[i] == sim_pattern(g_rx_count));
        g_rx_count++;
    }
    *out_window = SIM_WINDOW;
    return len;
}

static void sim_pump_send(int client, uint32_t *sent_off) {
    while (*sent_off < g_total_bytes) {
        socket_t *sock = socket_get(client);
        if (!sock || sock->tcp_state != TCP_STATE_ESTABLISHED) {
            return;
        }
        uint32_t unacked = sock->tcp_seq - sock->tcp_snd_una;
        uint32_t avail = (sock->tcp_peer_window > unacked)
                             ? (uint32_t)(sock->tcp_peer_window - unacked)
                             : 0u;
        if (avail == 0u) {
            return;
        }
        uint16_t chunk = 1000u;
        if ((uint32_t)chunk > avail) {
            chunk = (uint16_t)avail;
        }
        if ((uint32_t)chunk > g_total_bytes - *sent_off) {
            chunk = (uint16_t)(g_total_bytes - *sent_off);
        }
        if (chunk == 0u) {
            return;
        }
        uint8_t buf[1000];
        for (uint32_t i = 0; i < (uint32_t)chunk; i++) {
            buf[i] = sim_pattern(*sent_off + i);
        }
        tcp_tx_status_t st = tcp_tx_ex(client, LOOP_IP, SIM_SPORT, buf, chunk);
        if (st == TCP_TX_OK) {
            *sent_off += chunk;
        } else if (st == TCP_TX_ERR_BACKPRESSURE) {
            return;
        } else {
            assert(0 && "unexpected TCP send status during simulation");
        }
    }
}

static int run_transfer(uint32_t total, int impair, uint32_t seed,
                        const char *label) {
    g_total_bytes = total;
    g_rx_count = 0u;

    socket_table_init();
    g_now_ms = 1000ULL;
    tcp_set_clock(fake_clock_ms, NULL);
    tcp_set_isn_seed(0x50000000u);
    tcp_set_isn_secret(TEST_SECRET);
    tcp_set_output_hook(sim_hook, NULL);
    ipv4_set_local_ip(LOCAL_IP);
    netstack_ipc_init();
    sim_reset(seed);
    g_sim.impair = impair;
    if (impair) {
        g_sim.delay_ms = 20u;
        g_sim.jitter_ms = 15u;
        g_sim.data_loss_pct = 15u;
        g_sim.ack_loss_pct = 15u;
        g_sim.dup_pct = 12u;
    } else {
        g_sim.delay_ms = 5u;
        g_sim.jitter_ms = 0u;
        g_sim.data_loss_pct = 0u;
        g_sim.ack_loss_pct = 0u;
        g_sim.dup_pct = 0u;
    }

    int srv = socket_create();
    int cli = socket_create();
    assert(srv >= 0 && cli >= 0);
    assert(socket_bind(srv, LOOP_IP, SIM_SPORT) == 0);
    assert(socket_bind(cli, LOOP_IP, SIM_CPORT) == 0);
    assert(socket_set_tcp_rx_deliver(srv, sim_server_deliver) == 0);
    assert(tcp_listen(srv) == 0);
    assert(tcp_connect(cli, LOOP_IP, SIM_SPORT) == 0);

    int conn = -1;
    for (int steps = 0; steps < 200 && conn < 0; steps++) {
        (void)sim_deliver_due(g_now_ms);
        (void)tcp_timer_poll(g_now_ms);
        if (tcp_get_state(cli) == TCP_STATE_ESTABLISHED &&
            tcp_accept_pending(srv) > 0u) {
            conn = tcp_accept(srv);
        }
        uint64_t next = 0;
        if (conn < 0) {
            assert(sim_next_time(g_now_ms, &next));
            g_now_ms = next;
        }
    }
    assert(tcp_get_state(cli) == TCP_STATE_ESTABLISHED);
    assert(conn >= 0 && tcp_get_state(conn) == TCP_STATE_ESTABLISHED);

    assert(tcp_set_retx_config(cli, TCP_INITIAL_RTO_MS, 8u) == 0);
    assert(tcp_set_retx_config(conn, TCP_INITIAL_RTO_MS, 8u) == 0);
    tcp_diagnostics_reset();
    g_rx_count = 0u;

    uint32_t sent_off = 0u;
    uint64_t start_ms = g_now_ms;
    int steps = 0;
    int max_steps = (total >= 10u * 1024u * 1024u) ? 200000 : 50000;
    while (g_rx_count < total && steps < max_steps) {
        (void)sim_deliver_due(g_now_ms);
        if (g_rx_count >= total) {
            break;
        }
        sim_pump_send(cli, &sent_off);
        (void)tcp_timer_poll(g_now_ms);
        if (g_rx_count >= total) {
            break;
        }
        uint64_t next = 0;
        if (!sim_next_time(g_now_ms, &next)) {
            break;
        }
        g_now_ms = next;
        steps++;
    }

    for (int drain = 0; drain < 500; drain++) {
        (void)sim_deliver_due(g_now_ms);
        (void)tcp_timer_poll(g_now_ms);
        if (g_sim_event_count == 0u) {
            socket_t *cs = socket_get(cli);
            if (cs && cs->tcp_seq == cs->tcp_snd_una &&
                tcp_retx_queue_count(cli) == 0u) {
                break;
            }
        }
        uint64_t next = 0;
        if (!sim_next_time(g_now_ms, &next)) {
            break;
        }
        g_now_ms = next;
    }

    int ok = 1;
    if (sent_off != total) { printf("  FAIL sent %u != %u\n", sent_off, total); ok = 0; }
    if (g_rx_count != total) { printf("  FAIL rx %u != %u\n", g_rx_count, total); ok = 0; }

    tcp_diagnostics_t td;
    tcp_get_diagnostics(&td);
    uint64_t dt = (g_now_ms > start_ms) ? (g_now_ms - start_ms) : 1ull;
    uint64_t goodput = ((uint64_t)total * 1000ull) / dt;
    printf("SUSTAINED %s: bytes=%u sim_ms=%llu goodput_Bps=%llu "
           "drops_data=%u drops_ack=%u dup=%u reorder=%u retx=%u "
           "rtt_samples=%u peak_inflight=%u retx_in_use=%u steps=%d\n",
           label, total, (unsigned long long)dt, (unsigned long long)goodput,
           g_sim.dropped_data, g_sim.dropped_ack, g_sim.duplicated,
           g_sim.reordered, td.retransmissions, td.rtt_samples,
           td.peak_inflight_bytes, td.retx_in_use, steps);

    if (td.retx_in_use != 0u) {
        printf("  WARN retx_in_use=%u after transfer\n", td.retx_in_use);
    }

    tcp_set_output_hook(NULL, NULL);
    return ok ? 0 : 1;
}

int main(void) {
    int failures = 0;

#if defined(BHARAT_PROFILE_MPU_ONLY) || defined(BHARAT_PROFILE_MPU)
    const char *profile = "MPU";
#elif defined(BHARAT_PROFILE_MMU_LITE) || defined(BHARAT_PROFILE_EMBEDDED)
    const char *profile = "MMU_LITE";
#else
    const char *profile = "FULL";
#endif
    printf("PROFILE=%s\n", profile);

    uint32_t sizes[3];
    int nsize = 0;
    sizes[nsize++] = 64u * 1024u;
    sizes[nsize++] = 1024u * 1024u;
#if !(defined(BHARAT_PROFILE_MPU_ONLY) || defined(BHARAT_PROFILE_MPU))
    sizes[nsize++] = 10u * 1024u * 1024u;
#endif

    char label[64];
    for (int i = 0; i < nsize; i++) {
        uint32_t total = sizes[i];
        snprintf(label, sizeof(label), "%s_clean_%u", profile, total);
        if (run_transfer(total, 0, 0xC0FFEE01u, label) != 0) failures++;
        snprintf(label, sizeof(label), "%s_lossy_%u", profile, total);
        if (run_transfer(total, 1, 0xC0FFEE01u + (uint32_t)i * 7919u, label) != 0) failures++;
    }

    snprintf(label, sizeof(label), "%s_second_conn", profile);
    if (run_transfer(64u * 1024u, 0, 0xC0FFEE01u + 1, label) != 0) failures++;

    if (failures != 0) {
        printf("SUSTAINED: %d scenario(s) FAILED\n", failures);
        return 1;
    }
    printf("ALL sustained tests PASSED\n");
    return 0;
}
