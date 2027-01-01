#pragma once

#include <stdint.h>
#include "net/netif.h"

#define DNS_SERVER_PORT    53u
#define DNS_MAX_NAME_LEN   255u
#define DNS_MAX_LABEL_LEN  63u
#define DNS_MAX_PACKET_LEN 512u
#define DNS_MAX_PENDING    8u
#define DNS_RETRY_TICKS    5u
#define DNS_MAX_RETRIES    3u

typedef void (*dns_callback_t)(const char *name, ipv4_addr_t *ip, void *arg);
typedef int (*dns_tx_fn_t)(const uint8_t *pkt, uint16_t len, ipv4_addr_t server_ip, void *ctx);
typedef int (*dns_rng_fn_t)(uint16_t *out_id, void *ctx);

typedef struct {
    uint16_t id;
    uint16_t flags;
    uint16_t qcount;
    uint16_t acount;
    uint16_t nscount;
    uint16_t arcount;
} dns_hdr_t;

int dns_client_init(ipv4_addr_t server_ip);
void dns_client_set_tx(dns_tx_fn_t tx_fn, void *ctx);
void dns_client_set_rng(dns_rng_fn_t rng_fn, void *ctx);
int dns_resolve(const char *name, dns_callback_t cb, void *arg);
/* Feed a response with its UDP source. Rejects wrong server IP, wrong source
 * port, mismatched transaction ID/question and malformed response structure. */
int dns_client_input_from(const uint8_t *pkt, uint16_t len,
                          ipv4_addr_t src_ip, uint16_t src_port);
/* Compatibility wrapper assuming the response came from the configured DNS
 * server on DNS_SERVER_PORT. */
int dns_client_input(const uint8_t *pkt, uint16_t len);
void dns_client_tick(void);
uint32_t dns_client_pending_count(void);
