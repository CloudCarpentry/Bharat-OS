#ifndef NETSTACK_NDP_H
#define NETSTACK_NDP_H

#include <stdint.h>
#include <stddef.h>
#include "netbuf.h"
#include "ipv6.h"

#define NDP_STATE_INCOMPLETE 0
#define NDP_STATE_REACHABLE  1
#define NDP_STATE_STALE      2
#define NDP_STATE_DELAY      3
#define NDP_STATE_PROBE      4

#define NDP_CACHE_SIZE 32
#define NDP_PREFIX_SIZE 8
#define NDP_MAX_RA_PREFIXES 4

#define NDP_REACHABLE_TIME_MS 30000u
#define NDP_RETRANS_TIMER_MS 1000u
#define NDP_DELAY_FIRST_PROBE_MS 5000u

typedef struct {
    ipv6_addr_t addr;
    uint8_t mac[6];
    uint8_t state;
    uint32_t last_update_ms;
    uint8_t probes;
    uint8_t valid;
} ndp_neighbor_entry_t;

typedef struct {
    ipv6_addr_t prefix;
    uint8_t prefix_len;
    uint32_t valid_lifetime;
    uint32_t preferred_lifetime;
    uint32_t expire_ms;
    uint8_t valid;
} ndp_prefix_t;

/* Neighbor cache */
int ndp_init(void);
int ndp_neighbor_lookup(const ipv6_addr_t *addr, uint8_t *mac_out);
int ndp_neighbor_add(const ipv6_addr_t *addr, const uint8_t *mac, uint8_t state);
int ndp_neighbor_remove(const ipv6_addr_t *addr);
int ndp_neighbor_set_state(const ipv6_addr_t *addr, uint8_t state);
int ndp_neighbor_count(void);
void ndp_cache_flush(void);
void ndp_cache_age(uint32_t now_ms);

/* Bounded message validation and extraction helpers shared by the
 * integrated path and the simulated network. */
int ndp_validate_message(const uint8_t *data, size_t len);
int ndp_message_target(const uint8_t *data, size_t len, ipv6_addr_t *target_out);
int ndp_message_option_mac(const uint8_t *data, size_t len, uint8_t opt_type,
                           uint8_t mac_out[6]);

/* Message processing */
int ndp_process_ns(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst);
int ndp_process_na(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst);
int ndp_process_rs(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst);
int ndp_process_ra(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst);

/* Message generation */
int ndp_send_ns(const ipv6_addr_t *target, const ipv6_addr_t *src);
int ndp_send_na(const ipv6_addr_t *target, const uint8_t *mac, int solicited);
int ndp_send_rs(void);

/* DAD */
int ndp_dad_start(const ipv6_addr_t *addr);
int ndp_dad_is_duplicate(const ipv6_addr_t *addr);

/* Prefix */
int ndp_prefix_add(const ndp_prefix_t *p);
int ndp_prefix_validate(const ndp_prefix_t *p);
int ndp_prefix_count(void);

/* SLAAC */
int ndp_slaac_generate(const ipv6_addr_t *prefix, uint8_t prefix_len,
                       const uint8_t mac[6], ipv6_addr_t *out_addr);

#endif /* NETSTACK_NDP_H */
