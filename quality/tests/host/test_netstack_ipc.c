#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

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

static uint64_t g_now_ms = 1000ULL;
static uint64_t test_clock_ms(void *ctx) { (void)ctx; return g_now_ms; }

static const uint8_t TEST_SECRET[16] = {
    0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0xF6, 0x07, 0x18,
    0x29, 0x3A, 0x4B, 0x5C, 0x6D, 0x7E, 0x8F, 0x90
};

static void inject_udp_rx(uint32_t src_ip, uint16_t src_port,
                          uint32_t dst_ip, uint16_t dst_port,
                          const uint8_t *data, uint16_t len) {
    netbuf_t nb;
    netbuf_init(&nb);
    uint8_t *p = netbuf_put(&nb, len);
    assert(p != NULL);
    memcpy(p, data, len);
    uint16_t udp_len = (uint16_t)(sizeof(udphdr_t) + len);
    udphdr_t *uh = (udphdr_t *)netbuf_push(&nb, sizeof(udphdr_t));
    uh->source = bnet_htons(src_port);
    uh->dest = bnet_htons(dst_port);
    uh->len = bnet_htons(udp_len);
    uh->check = 0;
    uh->check = net_csum_udp_ipv4(uh, udp_len, src_ip, dst_ip);
    assert(udp_rx(&nb, src_ip, dst_ip) == 0);
}

int main(void) {
    socket_table_init();
    tcp_retx_reset_all();
    tcp_set_clock(test_clock_ms, NULL);
    tcp_set_isn_secret(TEST_SECRET);
    netstack_ipc_init();
    ipv4_set_local_ip(IPV4_ADDR(10, 0, 2, 15));

    const uint32_t ALL_RIGHTS =
        NETSTACK_RIGHT_CREATE | NETSTACK_RIGHT_BIND | NETSTACK_RIGHT_CONNECT |
        NETSTACK_RIGHT_SEND | NETSTACK_RIGHT_RECV | NETSTACK_RIGHT_CLOSE;

    netstack_ipc_caller_t alice = { .caller_id = 10u, .cap_rights = ALL_RIGHTS };
    netstack_ipc_caller_t bob   = { .caller_id = 20u, .cap_rights = ALL_RIGHTS };
    netstack_ipc_caller_t norights = { .caller_id = 30u, .cap_rights = 0u };
    netstack_ipc_caller_t invalid = { .caller_id = 0u, .cap_rights = ALL_RIGHTS };

    netstack_ipc_req_t req;
    netstack_ipc_resp_t resp;

    /* 1. Deny callers without identity or CREATE right */
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_CREATE;
    req.proto = NETSTACK_PROTO_UDP;
    assert(netstack_ipc_handle(&invalid, &req, &resp) == NETSTACK_IPC_ERR_DENIED);
    assert(netstack_ipc_handle(&norights, &req, &resp) == NETSTACK_IPC_ERR_DENIED);

    /* 2. Alice creates & binds a UDP socket on loopback */
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_OK);
    int32_t sid = resp.sock_id;
    uint32_t gen = resp.cap_generation;
    assert(sid >= 0 && gen > 0);

    /* Privileged port (<1024) denied without NETSTACK_RIGHT_PRIV_PORT */
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_BIND;
    req.sock_id = sid;
    req.cap_generation = gen;
    req.addr = IPV4_ADDR(127, 0, 0, 1);
    req.port = 80u;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_DENIED);

    /* Ephemeral port succeeds */
    req.port = 5000u;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_OK);

    /* Create loopback peer socket owned by Bob on port 6000 */
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_CREATE;
    req.proto = NETSTACK_PROTO_UDP;
    assert(netstack_ipc_handle(&bob, &req, &resp) == NETSTACK_IPC_OK);
    int32_t bob_sid = resp.sock_id;
    uint32_t bob_gen = resp.cap_generation;
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_BIND;
    req.sock_id = bob_sid;
    req.cap_generation = bob_gen;
    req.addr = IPV4_ADDR(127, 0, 0, 1);
    req.port = 6000u;
    assert(netstack_ipc_handle(&bob, &req, &resp) == NETSTACK_IPC_OK);

    /* 3. Cross-caller hijack and stale generation denied */
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_SEND;
    req.sock_id = sid;
    req.cap_generation = gen;
    req.addr = IPV4_ADDR(127, 0, 0, 1);
    req.port = 6000u;
    req.data_len = 4u;
    memcpy(req.data, "PING", 4);
    assert(netstack_ipc_handle(&bob, &req, &resp) == NETSTACK_IPC_ERR_DENIED);

    req.cap_generation = gen + 1u; /* wrong generation */
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_DENIED);

    /* Oversized payload rejected */
    req.cap_generation = gen;
    req.data_len = NETSTACK_IPC_MAX_PAYLOAD + 1u;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_INVALID);

    /* Valid loopback send succeeds and delivers directly to Bob's socket */
    req.data_len = 4u;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_OK);

    /* 4. Alice cannot read Bob's socket; Bob receives PING */
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_RECV;
    req.sock_id = bob_sid;
    req.cap_generation = bob_gen;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_DENIED);
    assert(netstack_ipc_handle(&bob, &req, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 4u && memcmp(resp.data, "PING", 4) == 0);
    assert(resp.peer_port == 5000u);

    /* Direct RX injection into Alice's socket; Bob cannot read Alice's socket */
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_RECV;
    req.sock_id = sid;
    req.cap_generation = gen;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_AGAIN);

    const uint8_t reply[] = "PONG!";
    inject_udp_rx(IPV4_ADDR(127, 0, 0, 1), 6000u,
                  IPV4_ADDR(127, 0, 0, 1), 5000u, reply, 5u);

    assert(netstack_ipc_handle(&bob, &req, &resp) == NETSTACK_IPC_ERR_DENIED);
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_OK);
    assert(resp.data_len == 5u && memcmp(resp.data, "PONG!", 5) == 0);
    assert(resp.peer_port == 6000u);

    /* TCP-only listen rejected on UDP socket */
    memset(&req, 0, sizeof(req));
    req.opcode = NETSTACK_OP_SOCKET_LISTEN;
    req.sock_id = sid;
    req.cap_generation = gen;
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_INVALID);

    /* Bob cannot close Alice's socket */
    req.opcode = NETSTACK_OP_SOCKET_CLOSE;
    assert(netstack_ipc_handle(&bob, &req, &resp) == NETSTACK_IPC_ERR_DENIED);

    /* Alice closes; reuse of old generation is denied */
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_OK);
    assert(netstack_ipc_handle(&alice, &req, &resp) == NETSTACK_IPC_ERR_STATE);

    printf("ALL test_netstack_ipc tests PASSED\n");
    return 0;
}
