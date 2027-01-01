#ifndef NETSTACK_IPC_H
#define NETSTACK_IPC_H

#include <stdint.h>

/* Fixed-width wire contract for capability-checked socket IPC.
 * Zero raw pointers, zero architecture-dependent long/size_t fields. */

#define NETSTACK_IPC_MAX_PAYLOAD 256u
#ifndef NETSTACK_IPC_RX_CAP
#if defined(BHARAT_PROFILE_MPU_ONLY) || defined(BHARAT_PROFILE_MPU)
#define NETSTACK_IPC_RX_CAP 128u
#elif defined(BHARAT_PROFILE_MMU_LITE) || defined(BHARAT_PROFILE_EMBEDDED)
#define NETSTACK_IPC_RX_CAP 256u
#elif defined(BHARAT_PROFILE_EDGE)
#define NETSTACK_IPC_RX_CAP 512u
#else
#define NETSTACK_IPC_RX_CAP 512u
#endif
#endif
/* Bounded UDP receive queue: whole datagrams, never byte streams. */
#define NETSTACK_IPC_UDP_QUEUE_DEPTH 4u
#define NETSTACK_PRIV_PORT_LIMIT 1024u

/* Operations */
#define NETSTACK_OP_SOCKET_CREATE  1u
#define NETSTACK_OP_SOCKET_BIND    2u
#define NETSTACK_OP_SOCKET_LISTEN  3u
#define NETSTACK_OP_SOCKET_ACCEPT  4u
#define NETSTACK_OP_SOCKET_CONNECT 5u
#define NETSTACK_OP_SOCKET_SEND    6u
#define NETSTACK_OP_SOCKET_RECV    7u
#define NETSTACK_OP_SOCKET_CLOSE   8u

/* Protocols */
#define NETSTACK_PROTO_UDP 17u
#define NETSTACK_PROTO_TCP 6u

/* Capability rights bitmask (verified by caller's capability token) */
#define NETSTACK_RIGHT_CREATE    (1u << 0)
#define NETSTACK_RIGHT_BIND      (1u << 1)
#define NETSTACK_RIGHT_CONNECT   (1u << 2)
#define NETSTACK_RIGHT_SEND      (1u << 3)
#define NETSTACK_RIGHT_RECV      (1u << 4)
#define NETSTACK_RIGHT_CLOSE     (1u << 5)
#define NETSTACK_RIGHT_PRIV_PORT (1u << 6)

/* Status codes. Values below -5 extend the existing status field without
 * changing any request/response wire layout or opcode. */
#define NETSTACK_IPC_OK             0
#define NETSTACK_IPC_ERR_INVALID   (-1)
#define NETSTACK_IPC_ERR_DENIED    (-2)
#define NETSTACK_IPC_ERR_NO_MEM    (-3)
#define NETSTACK_IPC_ERR_AGAIN     (-4) /* would block / connecting / send backpressure */
#define NETSTACK_IPC_ERR_STATE     (-5) /* closed, not established, or local shutdown */
#define NETSTACK_IPC_ERR_TIMEOUT   (-6) /* connect or retransmission timed out */
#define NETSTACK_IPC_ERR_REFUSED   (-7) /* connect failed before establishment */
#define NETSTACK_IPC_ERR_RESET     (-8) /* peer reset */
#define NETSTACK_IPC_ERR_EOF       (-9) /* orderly peer FIN after buffered data drained */
#define NETSTACK_IPC_ERR_TRANSPORT (-10) /* local transmit path failure */

/* Connection progress uses repeated NETSTACK_OP_SOCKET_CONNECT calls:
 * first call starts the handshake, later calls return AGAIN while connecting,
 * OK when established, or a failure status (REFUSED/TIMEOUT/RESET/STATE). */

typedef struct {
    uint32_t opcode;
    int32_t  sock_id;
    uint32_t cap_generation;
    uint32_t proto;
    uint32_t addr;
    uint16_t port;
    uint16_t data_len;
    uint8_t  data[NETSTACK_IPC_MAX_PAYLOAD];
} netstack_ipc_req_t;

typedef struct {
    int32_t  status;
    int32_t  sock_id;
    uint32_t cap_generation;
    uint32_t peer_addr;
    uint16_t peer_port;
    uint16_t data_len;
    uint8_t  data[NETSTACK_IPC_MAX_PAYLOAD];
} netstack_ipc_resp_t;

_Static_assert(sizeof(netstack_ipc_req_t) == 280u, "netstack_ipc_req_t wire size changed");
_Static_assert(sizeof(netstack_ipc_resp_t) == 276u, "netstack_ipc_resp_t wire size changed");

/* Caller identity and capability rights MUST come from the kernel-delivered
 * message envelope, never from fields inside req. */
typedef struct {
    /* Full 64-bit kernel-authenticated process identity. Never truncate. */
    uint64_t caller_id;
    uint32_t cap_rights;
} netstack_ipc_caller_t;

void netstack_ipc_init(void);

/* Configure bounded TCP receive-buffer capacity. Capacity must not exceed
 * NETSTACK_IPC_RX_CAP. A value of 0 makes the receive buffer exhausted. */
int netstack_ipc_set_rx_capacity(uint32_t capacity);
uint32_t netstack_ipc_get_rx_capacity(void);
int netstack_ipc_set_rx_buffer_capacity(uint32_t capacity);
uint32_t netstack_ipc_get_rx_buffer_capacity(void);
int netstack_ipc_set_receive_buffer_capacity(uint32_t capacity);
uint32_t netstack_ipc_get_receive_buffer_capacity(void);

int32_t netstack_ipc_handle(const netstack_ipc_caller_t *caller,
                            const netstack_ipc_req_t *req,
                            netstack_ipc_resp_t *resp);

/* Lightweight bounded close-lifecycle diagnostics, read-only snapshot. */
typedef struct {
    uint32_t sockets_active;      /* IPC metadata slots in use */
    uint32_t sockets_closing;     /* handles closed, protocol teardown active */
    uint32_t close_ok;            /* cumulative successful close requests */
    uint32_t close_deferred;      /* cumulative closes that retained the slot */
    uint32_t close_backpressure;  /* cumulative close failures (retx pool full) */
    uint32_t close_denied;        /* cumulative denied/stale close requests */
} netstack_ipc_diagnostics_t;

void netstack_ipc_get_diagnostics(netstack_ipc_diagnostics_t *out);

#endif /* NETSTACK_IPC_H */
