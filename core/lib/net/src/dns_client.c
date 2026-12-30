#include "net/dns_client.h"
#include "net/byteorder.h"
#include <string.h>

#define DNS_FLAG_QR          0x8000u
#define DNS_FLAG_OPCODE_MASK 0x7800u
#define DNS_FLAG_TC          0x0200u
#define DNS_FLAG_RD          0x0100u
#define DNS_FLAG_RCODE       0x000Fu
#define DNS_TYPE_A           1u
#define DNS_CLASS_IN         1u
#define DNS_MAX_PTR_JUMPS    8u
#define DNS_MAX_ID_ATTEMPTS  16u
#define DNS_MAX_RETIRED      8u

typedef struct {
    uint8_t in_use;
    uint16_t id;
    char name[DNS_MAX_NAME_LEN + 1u];
    dns_callback_t cb;
    void *arg;
    uint32_t next_retry_tick;
    uint8_t retries;
    uint8_t query_pkt[DNS_MAX_PACKET_LEN];
    uint16_t query_len;
} dns_pending_t;

typedef struct {
    uint8_t in_use;
    uint16_t id;
    char name[DNS_MAX_NAME_LEN + 1u];
} dns_retired_t;

static ipv4_addr_t g_dns_server;
static dns_tx_fn_t g_dns_tx_fn = NULL;
static void *g_dns_tx_ctx = NULL;
static dns_rng_fn_t g_dns_rng_fn = NULL;
static void *g_dns_rng_ctx = NULL;
static uint32_t g_dns_ticks = 0u;
static dns_pending_t g_dns_pending[DNS_MAX_PENDING];
static dns_retired_t g_dns_retired[DNS_MAX_RETIRED];
static uint32_t g_dns_retired_next = 0u;

static uint16_t read_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static void write_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)((v >> 8) & 0xffu);
    p[1] = (uint8_t)(v & 0xffu);
}

static char to_lower_ascii(char ch) {
    if (ch >= 'A' && ch <= 'Z') {
        return (char)(ch + ('a' - 'A'));
    }
    return ch;
}

static int names_equal_ci(const char *a, const char *b) {
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (to_lower_ascii(a[i]) != to_lower_ascii(b[i])) {
            return 0;
        }
        i++;
    }
    return a[i] == '\0' && b[i] == '\0';
}

static int dns_normalize_name(const char *name, char *out, size_t out_cap) {
    size_t len;
    if (!name || !out || out_cap == 0u) {
        return -1;
    }
    len = strlen(name);
    if (len == 0u || len > DNS_MAX_NAME_LEN) {
        return -1;
    }
    if (len > 1u && name[len - 1u] == '.') {
        len--;
    }
    if (len == 0u || len > DNS_MAX_NAME_LEN || len + 1u > out_cap) {
        return -1;
    }
    memcpy(out, name, len);
    out[len] = '\0';
    return (int)len;
}

static int dns_id_is_pending(uint16_t id) {
    for (uint32_t i = 0; i < DNS_MAX_PENDING; i++) {
        if (g_dns_pending[i].in_use && g_dns_pending[i].id == id) {
            return 1;
        }
    }
    return 0;
}

static int dns_id_is_retired(uint16_t id, const char *name) {
    for (uint32_t i = 0; i < DNS_MAX_RETIRED; i++) {
        if (g_dns_retired[i].in_use &&
            g_dns_retired[i].id == id &&
            names_equal_ci(g_dns_retired[i].name, name)) {
            return 1;
        }
    }
    return 0;
}

static void dns_retire_id(uint16_t id, const char *name) {
    dns_retired_t *r = &g_dns_retired[g_dns_retired_next % DNS_MAX_RETIRED];
    g_dns_retired_next++;
    memset(r, 0, sizeof(*r));
    r->in_use = 1u;
    r->id = id;
    size_t len = strlen(name);
    if (len > DNS_MAX_NAME_LEN) {
        len = DNS_MAX_NAME_LEN;
    }
    memcpy(r->name, name, len);
    r->name[len] = '\0';
}

/* Encode a dotted hostname into RFC 1035 wire labels. Returns bytes written or -1. */
static int dns_encode_qname(const char *name, uint8_t *out, uint16_t out_cap) {
    if (!name || name[0] == '\0') {
        return -1;
    }

    size_t total = 0u;
    const char *p = name;
    while (*p != '\0') {
        if (*p == '.') {
            return -1; /* Reject leading or consecutive dots */
        }
        const char *label_start = p;
        size_t label_len = 0u;
        while (*p != '\0' && *p != '.') {
            char ch = *p;
            int valid = (ch >= 'a' && ch <= 'z') ||
                        (ch >= 'A' && ch <= 'Z') ||
                        (ch >= '0' && ch <= '9') ||
                        (ch == '-') || (ch == '_');
            if (!valid) {
                return -1;
            }
            label_len++;
            p++;
            if (label_len > DNS_MAX_LABEL_LEN) {
                return -1;
            }
        }
        if (total + 1u + label_len >= out_cap || total + 1u + label_len >= DNS_MAX_NAME_LEN) {
            return -1;
        }
        out[total++] = (uint8_t)label_len;
        memcpy(out + total, label_start, label_len);
        total += label_len;

        if (*p == '.') {
            p++;
            if (*p == '\0') {
                break; /* Allow single trailing root dot */
            }
        }
    }

    if (total == 0u || total >= out_cap) {
        return -1;
    }
    out[total++] = 0u; /* Root terminator */
    return (int)total;
}

/*
 * Decode a DNS name with strict bounds and compression-pointer loop protection.
 * Sets *next_pos to the offset immediately after the name field in the wire buffer.
 */
static int dns_decode_name(const uint8_t *pkt, uint16_t pkt_len, uint16_t start_pos,
                           char *out, uint16_t out_cap, uint16_t *next_pos) {
    if (!pkt || !next_pos || start_pos >= pkt_len) {
        return -1;
    }

    uint16_t pos = start_pos;
    uint16_t out_pos = 0u;
    uint8_t jumped = 0u;
    uint8_t jumps = 0u;

    while (1) {
        if (pos >= pkt_len) {
            return -1;
        }
        uint8_t len = pkt[pos];
        if (len == 0u) {
            if (!jumped) {
                *next_pos = (uint16_t)(pos + 1u);
            }
            break;
        }
        if ((len & 0xC0u) == 0xC0u) {
            if ((uint16_t)(pos + 1u) >= pkt_len) {
                return -1;
            }
            if (++jumps > DNS_MAX_PTR_JUMPS) {
                return -1; /* Prevent compression pointer loops */
            }
            uint16_t target = (uint16_t)(((uint16_t)(len & 0x3Fu) << 8) | pkt[pos + 1u]);
            if (target >= pkt_len || target == pos) {
                return -1;
            }
            if (!jumped) {
                *next_pos = (uint16_t)(pos + 2u);
                jumped = 1u;
            }
            pos = target;
            continue;
        }
        if ((len & 0xC0u) != 0u || len > DNS_MAX_LABEL_LEN) {
            return -1; /* Reserved label type or invalid length */
        }
        pos++;
        if (len > (uint16_t)(pkt_len - pos)) {
            return -1;
        }
        if (out && out_cap > 0u) {
            if (out_pos > 0u) {
                if (out_pos + 1u >= out_cap) {
                    return -1;
                }
                out[out_pos++] = '.';
            }
            if ((uint32_t)out_pos + len >= out_cap) {
                return -1;
            }
            for (uint16_t i = 0; i < len; i++) {
                if (pkt[pos + i] == 0u) {
                    return -1; /* Embedded NUL must not truncate name matching */
                }
            }
            memcpy(out + out_pos, pkt + pos, len);
            out_pos = (uint16_t)(out_pos + len);
        }
        pos = (uint16_t)(pos + len);
    }

    if (out && out_cap > 0u) {
        out[out_pos] = '\0';
    }
    return 0;
}

int dns_client_init(ipv4_addr_t server_ip) {
    g_dns_server = server_ip;
    g_dns_ticks = 0u;
    memset(g_dns_pending, 0, sizeof(g_dns_pending));
    memset(g_dns_retired, 0, sizeof(g_dns_retired));
    g_dns_retired_next = 0u;
    return 0;
}

void dns_client_set_tx(dns_tx_fn_t tx_fn, void *ctx) {
    g_dns_tx_fn = tx_fn;
    g_dns_tx_ctx = ctx;
}

void dns_client_set_rng(dns_rng_fn_t rng_fn, void *ctx) {
    g_dns_rng_fn = rng_fn;
    g_dns_rng_ctx = ctx;
}

uint32_t dns_client_pending_count(void) {
    uint32_t count = 0u;
    for (uint32_t i = 0; i < DNS_MAX_PENDING; i++) {
        if (g_dns_pending[i].in_use) {
            count++;
        }
    }
    return count;
}

int dns_resolve(const char *name, dns_callback_t cb, void *arg) {
    if (!name || !cb || g_dns_server.addr == 0u || !g_dns_tx_fn || !g_dns_rng_fn) {
        return -1; /* Fail closed without server, callback, TX hook, or ID RNG */
    }

    size_t name_len = strlen(name);
    if (name_len == 0u || name_len > DNS_MAX_NAME_LEN) {
        return -1;
    }

    char normalized[DNS_MAX_NAME_LEN + 1u];
    if (dns_normalize_name(name, normalized, sizeof(normalized)) < 0) {
        return -1;
    }

    dns_pending_t *slot = NULL;
    for (uint32_t i = 0; i < DNS_MAX_PENDING; i++) {
        if (!g_dns_pending[i].in_use) {
            slot = &g_dns_pending[i];
            break;
        }
    }
    if (!slot) {
        return -1;
    }

    uint8_t pkt[DNS_MAX_PACKET_LEN];
    memset(pkt, 0, sizeof(pkt));
    write_be16(pkt + 2, DNS_FLAG_RD);
    write_be16(pkt + 4, 1u); /* QDCOUNT = 1 */

    int qlen = dns_encode_qname(name, pkt + 12u, (uint16_t)(DNS_MAX_PACKET_LEN - 16u));
    if (qlen < 0) {
        return -1;
    }

    uint16_t pos = (uint16_t)(12u + (uint16_t)qlen);
    write_be16(pkt + pos, DNS_TYPE_A);
    pos += 2u;
    write_be16(pkt + pos, DNS_CLASS_IN);
    pos += 2u;

    uint16_t tx_id = 0u;
    uint8_t have_id = 0u;
    for (uint32_t attempt = 0; attempt < DNS_MAX_ID_ATTEMPTS; attempt++) {
        uint16_t candidate = 0u;
        if (g_dns_rng_fn(&candidate, g_dns_rng_ctx) != 0) {
            return -1; /* Entropy unavailable: fail closed */
        }
        if (candidate == 0u ||
            dns_id_is_pending(candidate) ||
            dns_id_is_retired(candidate, normalized)) {
            continue;
        }
        tx_id = candidate;
        have_id = 1u;
        break;
    }
    if (!have_id) {
        return -1; /* Entropy did not provide a fresh usable transaction ID */
    }
    write_be16(pkt + 0, tx_id);

    memset(slot, 0, sizeof(*slot));
    slot->in_use = 1u;
    slot->id = tx_id;
    size_t norm_len = strlen(normalized);
    memcpy(slot->name, normalized, norm_len);
    slot->name[norm_len] = '\0';
    slot->cb = cb;
    slot->arg = arg;
    slot->retries = 0u;
    slot->next_retry_tick = g_dns_ticks + DNS_RETRY_TICKS;
    memcpy(slot->query_pkt, pkt, pos);
    slot->query_len = pos;

    if (g_dns_tx_fn(pkt, pos, g_dns_server, g_dns_tx_ctx) != 0) {
        slot->in_use = 0u;
        return -1;
    }

    return 0;
}

int dns_client_input_from(const uint8_t *pkt, uint16_t len,
                          ipv4_addr_t src_ip, uint16_t src_port) {
    if (!pkt || len < 12u || g_dns_server.addr == 0u) {
        return -1;
    }
    /* Reject spoofed, unsolicited or stale source endpoints before matching. */
    if (src_ip.addr != g_dns_server.addr || src_port != DNS_SERVER_PORT) {
        return -1;
    }

    uint16_t tx_id = read_be16(pkt + 0);
    uint16_t flags = read_be16(pkt + 2);
    uint16_t qcount = read_be16(pkt + 4);
    uint16_t acount = read_be16(pkt + 6);
    uint16_t nscount = read_be16(pkt + 8);
    uint16_t arcount = read_be16(pkt + 10);

    if ((flags & DNS_FLAG_QR) == 0u ||
        (flags & DNS_FLAG_OPCODE_MASK) != 0u ||
        (flags & DNS_FLAG_TC) != 0u ||
        qcount != 1u) {
        return -1;
    }

    uint16_t pos = 12u;
    char qname[DNS_MAX_NAME_LEN + 1u];
    if (dns_decode_name(pkt, len, pos, qname, sizeof(qname), &pos) != 0) {
        return -1;
    }
    if ((uint16_t)(len - pos) < 4u) {
        return -1;
    }
    uint16_t qtype = read_be16(pkt + pos);
    uint16_t qclass = read_be16(pkt + pos + 2u);
    pos += 4u;
    if (qtype != DNS_TYPE_A || qclass != DNS_CLASS_IN) {
        return -1;
    }

    dns_pending_t *match = NULL;
    for (uint32_t i = 0; i < DNS_MAX_PENDING; i++) {
        if (g_dns_pending[i].in_use &&
            g_dns_pending[i].id == tx_id &&
            names_equal_ci(g_dns_pending[i].name, qname)) {
            match = &g_dns_pending[i];
            break;
        }
    }
    if (!match) {
        return -1; /* Unsolicited, mismatched or stale response */
    }

    uint32_t rr_count = (uint32_t)acount + (uint32_t)nscount + (uint32_t)arcount;
    if (rr_count > (uint32_t)((len - pos) / 11u)) {
        return -1; /* Declared records cannot fit in the packet */
    }

    int have_answer = 0;
    ipv4_addr_t answer_ip;
    memset(&answer_ip, 0, sizeof(answer_ip));
    uint16_t rcode = (uint16_t)(flags & DNS_FLAG_RCODE);

    for (uint32_t i = 0; i < rr_count; i++) {
        if (dns_decode_name(pkt, len, pos, NULL, 0u, &pos) != 0) {
            return -1;
        }
        if ((uint16_t)(len - pos) < 10u) {
            return -1;
        }
        uint16_t rtype = read_be16(pkt + pos);
        uint16_t rclass = read_be16(pkt + pos + 2u);
        uint16_t rdlen = read_be16(pkt + pos + 8u);
        pos += 10u;
        if (rdlen > (uint16_t)(len - pos)) {
            return -1;
        }
        if (rcode == 0u && i < acount && !have_answer &&
            rtype == DNS_TYPE_A && rclass == DNS_CLASS_IN && rdlen == 4u) {
            memcpy(&answer_ip.addr, pkt + pos, 4);
            have_answer = 1;
        }
        pos = (uint16_t)(pos + rdlen);
    }
    if (pos != len) {
        return -1; /* Trailing bytes or section length mismatch */
    }

    dns_callback_t cb = match->cb;
    void *arg = match->arg;
    char orig_name[DNS_MAX_NAME_LEN + 1u];
    memcpy(orig_name, match->name, sizeof(orig_name));
    dns_retire_id(match->id, match->name);
    memset(match, 0, sizeof(*match));

    if (rcode != 0u || !have_answer) {
        cb(orig_name, NULL, arg);
    } else {
        cb(orig_name, &answer_ip, arg);
    }
    return 0;
}

int dns_client_input(const uint8_t *pkt, uint16_t len) {
    return dns_client_input_from(pkt, len, g_dns_server, DNS_SERVER_PORT);
}

void dns_client_tick(void) {
    g_dns_ticks++;
    for (uint32_t i = 0; i < DNS_MAX_PENDING; i++) {
        dns_pending_t *slot = &g_dns_pending[i];
        if (!slot->in_use || g_dns_ticks < slot->next_retry_tick) {
            continue;
        }
        if (slot->retries >= DNS_MAX_RETRIES) {
            dns_callback_t cb = slot->cb;
            void *arg = slot->arg;
            char name_copy[DNS_MAX_NAME_LEN + 1u];
            memcpy(name_copy, slot->name, sizeof(name_copy));
            uint16_t id = slot->id;
            dns_retire_id(id, name_copy);
            memset(slot, 0, sizeof(*slot));
            if (cb) {
                cb(name_copy, NULL, arg);
            }
            continue;
        }
        slot->retries++;
        slot->next_retry_tick = g_dns_ticks + (DNS_RETRY_TICKS << slot->retries);
        if (g_dns_tx_fn) {
            (void)g_dns_tx_fn(slot->query_pkt, slot->query_len, g_dns_server, g_dns_tx_ctx);
        }
    }
}
