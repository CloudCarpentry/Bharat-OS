#pragma once

#include "net/netif.h"
#include <stdint.h>
#include <stdbool.h>

#define DHCP_SERVER_PORT        67u
#define DHCP_CLIENT_PORT        68u
#define DHCP_MAGIC_COOKIE       0x63825363u
#define DHCP_HEADER_LEN         236u
#define DHCP_MIN_PACKET_LEN     240u
#define DHCP_MAX_PACKET_LEN     576u
#define DHCP_DEFAULT_RETRY_TICKS 5u
#define DHCP_MAX_RETRIES        5u

/* DHCP message types (Option 53, RFC 2132) */
#define DHCP_MSG_DISCOVER 1u
#define DHCP_MSG_OFFER    2u
#define DHCP_MSG_REQUEST  3u
#define DHCP_MSG_DECLINE  4u
#define DHCP_MSG_ACK      5u
#define DHCP_MSG_NAK      6u
#define DHCP_MSG_RELEASE  7u

typedef enum {
    DHCP_STATE_INIT = 0,
    DHCP_STATE_SELECTING,
    DHCP_STATE_REQUESTING,
    DHCP_STATE_BOUND,
    DHCP_STATE_RENEWING,
    DHCP_STATE_REBINDING
} dhcp_state_t;

typedef int (*dhcp_tx_fn_t)(const uint8_t *pkt, uint16_t len, void *ctx);
typedef int (*dhcp_rng_fn_t)(uint32_t *out_xid, void *ctx);

typedef struct {
    netif_t *ni;
    dhcp_state_t state;
    uint32_t xid;
    ipv4_addr_t offered_ip;
    ipv4_addr_t offered_mask;
    ipv4_addr_t offered_gw;
    ipv4_addr_t dns_server;
    ipv4_addr_t server_ip;
    uint32_t lease_time;
    uint32_t t1;
    uint32_t t2;
    uint32_t ticks;
    uint32_t state_enter_tick;
    uint32_t next_retry_tick;
    uint8_t retries;
    uint8_t max_retries;
    dhcp_tx_fn_t tx_fn;
    void *tx_ctx;
    dhcp_rng_fn_t rng_fn;
    void *rng_ctx;
} dhcp_client_t;

void dhcp_client_init(dhcp_client_t *c, netif_t *ni);
void dhcp_client_set_tx(dhcp_client_t *c, dhcp_tx_fn_t tx_fn, void *ctx);
void dhcp_client_set_rng(dhcp_client_t *c, dhcp_rng_fn_t rng_fn, void *ctx);
int dhcp_client_start(dhcp_client_t *c);
void dhcp_client_stop(dhcp_client_t *c);
void dhcp_client_tick(dhcp_client_t *c);
int dhcp_client_input(dhcp_client_t *c, const uint8_t *pkt, uint16_t len);
