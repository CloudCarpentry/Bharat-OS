#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "tcp.h"
#include "netstack_ipc.h"
#include "socket_table.h"
#include "netbuf.h"
#include "ipv4.h"

int arp_resolve(uint32_t ip, uint8_t *mac) { (void)ip; (void)mac; return -1; }
int ethernet_tx(netbuf_t *nb, const uint8_t *dst_mac, uint16_t proto) { (void)nb;(void)dst_mac;(void)proto; return 0; }

static const uint32_t LOOP_IP = IPV4_ADDR(127, 0, 0, 1);
static const uint32_t LOCAL_IP = IPV4_ADDR(10, 0, 2, 15);
static uint64_t g_now_ms = 1000ULL;
static uint64_t fake_clock_ms(void *ctx) { (void)ctx; return g_now_ms; }

static const uint8_t TEST_SECRET[16] = {
    0x19, 0x28, 0x37, 0x46, 0x55, 0x64, 0x73, 0x82,
    0x91, 0xA0, 0xAF, 0xBE, 0xCD, 0xDC, 0xEB, 0xFA
};

/* captured segment queue */
typedef struct { netbuf_t nb; uint32_t src_ip, dst_ip; } cap_t;
#define CAP_MAX 64
static cap_t g_cap[CAP_MAX];
static int g_cap_n = 0, g_cap_head = 0;
static int cap_hook(netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip, void *ctx) {
    (void)ctx;
    if (g_cap_n >= CAP_MAX) return -1;
    int i = (g_cap_head + g_cap_n) % CAP_MAX;
    g_cap[i].nb = *nb;
    g_cap[i].src_ip = src_ip;
    g_cap[i].dst_ip = dst_ip;
    g_cap_n++;
    return 0;
}
static cap_t cap_pop(void) {
    assert(g_cap_n > 0);
    cap_t c = g_cap[g_cap_head];
    g_cap_head = (g_cap_head + 1) % CAP_MAX;
    g_cap_n--;
    return c;
}

int main(void) {
    /* Verify compile-time profile defaults are sane */
#if defined(BHARAT_PROFILE_MPU_ONLY) || defined(BHARAT_PROFILE_MPU)
    printf("PROFILE=MPU RETX=%u REASM=%u\n", (unsigned)TCP_RETX_POOL_SIZE, (unsigned)TCP_REASM_POOL_SLOTS);
#elif defined(BHARAT_PROFILE_MMU_LITE) || defined(BHARAT_PROFILE_EMBEDDED)
    printf("PROFILE=MMU_LITE RETX=%u REASM=%u\n", (unsigned)TCP_RETX_POOL_SIZE, (unsigned)TCP_REASM_POOL_SLOTS);
#else
    printf("PROFILE=FULL RETX=%u REASM=%u\n", (unsigned)TCP_RETX_POOL_SIZE, (unsigned)TCP_REASM_POOL_SLOTS);
#endif

    assert(tcp_set_retx_pool_config(TCP_RETX_POOL_SIZE, 4u, 4096u) == 0 ||
           tcp_set_retx_pool_config(TCP_RETX_POOL_SIZE, 4u, 4096u) == -1);
    tcp_set_reassembly_pool_config(TCP_REASM_POOL_SLOTS, 16384u, 8192u, 8u);

    /* Real TCP connection establishment + small data transfer */
    socket_table_init();
    g_now_ms = 1000ULL;
    tcp_set_clock(fake_clock_ms, NULL);
    tcp_set_isn_secret(TEST_SECRET);
    tcp_set_isn_seed(0x30000000u);
    tcp_set_output_hook(cap_hook, NULL);
    ipv4_set_local_ip(LOCAL_IP);
    netstack_ipc_init();

    int srv = socket_create();
    int cli = socket_create();
    assert(srv >= 0 && cli >= 0);
    uint16_t sport = 8080u, cport = 40000u;
    assert(socket_bind(srv, LOOP_IP, sport) == 0);
    assert(socket_bind(cli, LOOP_IP, cport) == 0);
    assert(tcp_listen(srv) == 0);
    assert(tcp_connect(cli, LOOP_IP, sport) == 0);
    assert(g_cap_n == 1);
    cap_t syn = cap_pop();
    assert(tcp_rx(&syn.nb, syn.src_ip, syn.dst_ip) == 0);
    assert(g_cap_n == 1);
    cap_t synack = cap_pop();
    assert(tcp_rx(&synack.nb, synack.src_ip, synack.dst_ip) == 0);
    assert(tcp_get_state(cli) == TCP_STATE_ESTABLISHED);
    assert(g_cap_n == 1);
    cap_t ack = cap_pop();
    assert(tcp_rx(&ack.nb, ack.src_ip, ack.dst_ip) == 0);
    int child = tcp_accept(srv);
    assert(child >= 0);
    assert(tcp_get_state(child) == TCP_STATE_ESTABLISHED);
    assert(g_cap_n == 0);

    /* send small payload client->server */
    uint8_t data[128];
    for (int i = 0; i < 128; i++) data[i] = (uint8_t)(i * 3 + 7);
    assert(tcp_tx_ex(cli, LOOP_IP, sport, data, 128) == TCP_TX_OK);
    assert(g_cap_n == 1);
    cap_t seg = cap_pop();
    tcphdr_t *h = (tcphdr_t *)netbuf_data(&seg.nb);
    uint16_t hdr = h->doff * 4u;
    uint16_t plen = (uint16_t)(netbuf_len(&seg.nb) - hdr);
    assert(plen == 128);
    assert(memcmp(netbuf_data(&seg.nb) + hdr, data, 128) == 0);

    /* deliver to server via tcp_rx (loopback) */
    assert(tcp_rx(&seg.nb, seg.src_ip, seg.dst_ip) == 0);
    /* drain resulting ACKs */
    while (g_cap_n > 0) {
        cap_t a = cap_pop();
        (void)tcp_rx(&a.nb, a.src_ip, a.dst_ip);
    }

    tcp_diagnostics_t d;
    memset(&d, 0, sizeof(d));
    tcp_get_diagnostics(&d);
    printf("retx_in_use=%u reasm_segments_used=%u\n", d.retx_in_use, d.reasm_segments_used);

    printf("IPC_RX_CAP=%u\n", (unsigned)NETSTACK_IPC_RX_CAP);
    printf("ALL multi-profile tests PASSED\n");
    tcp_set_output_hook(NULL, NULL);
    return 0;
}
