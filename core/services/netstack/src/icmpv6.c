#include "icmpv6.h"
#include "ipv6.h"
#include "ipv6_route.h"
#include "ndp.h"
#include "checksum.h"
#include "netbuf.h"
#include <bharat/runtime/freestanding_string.h>

static uint32_t g_rate_limit = 10000;
static uint32_t g_resp_count = 0;

int icmpv6_set_rate_limit(uint32_t limit) {
    g_rate_limit = limit;
    return 0;
}

uint32_t icmpv6_get_rate_limit(void) {
    return g_rate_limit;
}

static int rate_ok(void) {
    if (g_resp_count >= g_rate_limit) return 0;
    g_resp_count++;
    return 1;
}

int icmpv6_rx(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst) {
    if (!nb || !src || !dst) return -1;
    if (netbuf_len(nb) < sizeof(icmpv6_hdr_t)) return -1;

    icmpv6_hdr_t *icmph = (icmpv6_hdr_t *)netbuf_data(nb);
    /* verify checksum */
    uint16_t orig = icmph->checksum;
    if (orig == 0) return -1;
    icmph->checksum = 0;
    uint32_t sum = ipv6_pseudo_csum_partial(src, dst, IPV6_NH_ICMPV6, netbuf_len(nb), 0);
    sum = net_csum_partial(icmph, netbuf_len(nb), sum);
    uint16_t calc = net_csum_finalize(sum);
    icmph->checksum = orig;
    if (calc != orig) return -1;

    if (icmph->type == ICMPV6_ECHO_REQUEST) {
        if (!rate_ok()) return -1;
        uint16_t id = bnet_ntohs(icmph->un.echo.id);
        uint16_t seq = bnet_ntohs(icmph->un.echo.sequence);
        return icmpv6_send_echo_reply(nb, src, dst, id, seq);
    }
    switch (icmph->type) {
        case 133: /* Router Solicitation */
            return ndp_process_rs(nb, src, dst);
        case 134: /* Router Advertisement */
            return ndp_process_ra(nb, src, dst);
        case 135: /* Neighbor Solicitation */
            return ndp_process_ns(nb, src, dst);
        case 136: /* Neighbor Advertisement */
            return ndp_process_na(nb, src, dst);
        case ICMPV6_PACKET_TOO_BIG: {
            /* Only validated ICMPv6 feedback is allowed to shrink a PMTU. */
            uint32_t mtu = bnet_ntohl(icmph->un.mtu);
            if (mtu < IPV6_MIN_MTU) return 0;
            const uint8_t *data = (const uint8_t *)netbuf_data(nb);
            size_t len = netbuf_len(nb);
            if (len < sizeof(icmpv6_hdr_t) + IPV6_HDR_LEN) return 0;
            const uint8_t *quoted = data + sizeof(icmpv6_hdr_t);
            if ((quoted[0] >> 4) != IPV6_VERSION) return 0;
            ipv6_addr_t quoted_dst;
            memcpy(quoted_dst.bytes, quoted + 24, 16);
            (void)ipv6_route_apply_ptb(ipv6_route_default_table(),
                                       &quoted_dst, 0u, mtu, 0u);
            return 0;
        }
        default:
            return 0;
    }
}

int icmpv6_send_echo_reply(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst,
                           uint16_t id, uint16_t seq) {
    if (!nb || !src || !dst) return -1;
    /* nb currently contains ICMPv6 header + payload (from rx after pull? Actually rx passed nb with header) */
    /* Build reply in same buffer: ensure header present */
    icmpv6_hdr_t *icmph = (icmpv6_hdr_t *)netbuf_data(nb);
    /* If nb was already pulled past header by caller? ipv6_rx pulled IP+ext, so data starts ICMP header */
    icmph->type = ICMPV6_ECHO_REPLY;
    icmph->code = 0;
    icmph->un.echo.id = bnet_htons(id);
    icmph->un.echo.sequence = bnet_htons(seq);

    icmph->checksum = 0;
    uint32_t sum = ipv6_pseudo_csum_partial(dst, src, IPV6_NH_ICMPV6, netbuf_len(nb), 0);
    /* note: reply src=dst(original), dst=src(original); pseudo uses src=reply src, dst=reply dst */
    /* correct: reply src = original dst, dst = original src */
    /* We'll recompute with proper order outside? Need fix: this function signature src=original src? Let's align: */
    /* Actually caller passes src=original src, dst=original dst. Reply should src=dst, dst=src. */
    /* We'll compute checksum with src=dst, dst=src. Redo: */
    icmph->checksum = 0;
    sum = ipv6_pseudo_csum_partial(dst, src, IPV6_NH_ICMPV6, netbuf_len(nb), 0);
    sum = net_csum_partial(icmph, netbuf_len(nb), sum);
    icmph->checksum = net_csum_finalize(sum);

    /* transmit back to original src */
    return ipv6_tx(nb, src, IPV6_NH_ICMPV6);
}

int icmpv6_send_dest_unreachable(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst,
                                 uint8_t code) {
    if (!src || !dst) return -1;
    netbuf_t reply;
    netbuf_init(&reply);
    /* payload: original packet truncated to 1232? keep small: 8 bytes? IPv6 min */
    /* We'll include up to 64 bytes of original */
    size_t orig_len = nb ? netbuf_len(nb) : 0;
    size_t copy_len = orig_len;
    if (copy_len > 64) copy_len = 64;
    /* Build ICMPv6 header */
    icmpv6_hdr_t *icmph = (icmpv6_hdr_t *)netbuf_push(&reply, sizeof(icmpv6_hdr_t));
    if (!icmph) return -1;
    icmph->type = ICMPV6_DEST_UNREACH;
    icmph->code = code;
    icmph->un.reserved = 0;
    /* append original payload */
    if (copy_len > 0 && nb) {
        uint8_t *p = netbuf_put(&reply, (uint16_t)copy_len);
        if (p) memcpy(p, netbuf_data(nb), copy_len);
    }
    /* checksum */
    icmph->checksum = 0;
    /* reply src = dst (us? actually src param is original src? Need convention: src=original src, dst=original dst/us). 
       We'll assume src=original source, dst=original destination (this node). Reply src=dst, dst=src. */
    uint32_t sum = ipv6_pseudo_csum_partial(dst, src, IPV6_NH_ICMPV6, netbuf_len(&reply), 0);
    sum = net_csum_partial(netbuf_data(&reply), netbuf_len(&reply), sum);
    icmph->checksum = net_csum_finalize(sum);

    if (!rate_ok()) return -1;
    return ipv6_tx(&reply, src, IPV6_NH_ICMPV6);
}

int icmpv6_send_packet_too_big(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst,
                               uint32_t mtu) {
    if (!src || !dst) return -1;
    netbuf_t reply;
    netbuf_init(&reply);
    size_t copy_len = nb ? netbuf_len(nb) : 0;
    if (copy_len > 64) copy_len = 64;
    icmpv6_hdr_t *icmph = (icmpv6_hdr_t *)netbuf_push(&reply, sizeof(icmpv6_hdr_t));
    if (!icmph) return -1;
    icmph->type = ICMPV6_PACKET_TOO_BIG;
    icmph->code = 0;
    icmph->un.mtu = bnet_htonl(mtu);
    if (copy_len > 0 && nb) {
        uint8_t *p = netbuf_put(&reply, (uint16_t)copy_len);
        if (p) memcpy(p, netbuf_data(nb), copy_len);
    }
    icmph->checksum = 0;
    uint32_t sum = ipv6_pseudo_csum_partial(dst, src, IPV6_NH_ICMPV6, netbuf_len(&reply), 0);
    sum = net_csum_partial(netbuf_data(&reply), netbuf_len(&reply), sum);
    icmph->checksum = net_csum_finalize(sum);
    if (!rate_ok()) return -1;
    return ipv6_tx(&reply, src, IPV6_NH_ICMPV6);
}

int icmpv6_send_time_exceeded(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst,
                              uint8_t code) {
    if (!src || !dst) return -1;
    netbuf_t reply;
    netbuf_init(&reply);
    size_t copy_len = nb ? netbuf_len(nb) : 0;
    if (copy_len > 64) copy_len = 64;
    icmpv6_hdr_t *icmph = (icmpv6_hdr_t *)netbuf_push(&reply, sizeof(icmpv6_hdr_t));
    if (!icmph) return -1;
    icmph->type = ICMPV6_TIME_EXCEEDED;
    icmph->code = code;
    icmph->un.reserved = 0;
    if (copy_len > 0 && nb) {
        uint8_t *p = netbuf_put(&reply, (uint16_t)copy_len);
        if (p) memcpy(p, netbuf_data(nb), copy_len);
    }
    icmph->checksum = 0;
    uint32_t sum = ipv6_pseudo_csum_partial(dst, src, IPV6_NH_ICMPV6, netbuf_len(&reply), 0);
    sum = net_csum_partial(netbuf_data(&reply), netbuf_len(&reply), sum);
    icmph->checksum = net_csum_finalize(sum);
    if (!rate_ok()) return -1;
    return ipv6_tx(&reply, src, IPV6_NH_ICMPV6);
}

int icmpv6_send_parameter_problem(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst,
                                  uint32_t pointer) {
    if (!src || !dst) return -1;
    netbuf_t reply;
    netbuf_init(&reply);
    size_t copy_len = nb ? netbuf_len(nb) : 0;
    if (copy_len > 64) copy_len = 64;
    icmpv6_hdr_t *icmph = (icmpv6_hdr_t *)netbuf_push(&reply, sizeof(icmpv6_hdr_t));
    if (!icmph) return -1;
    icmph->type = ICMPV6_PARAM_PROBLEM;
    icmph->code = 0;
    icmph->un.pointer = bnet_htonl(pointer);
    if (copy_len > 0 && nb) {
        uint8_t *p = netbuf_put(&reply, (uint16_t)copy_len);
        if (p) memcpy(p, netbuf_data(nb), copy_len);
    }
    icmph->checksum = 0;
    uint32_t sum = ipv6_pseudo_csum_partial(dst, src, IPV6_NH_ICMPV6, netbuf_len(&reply), 0);
    sum = net_csum_partial(netbuf_data(&reply), netbuf_len(&reply), sum);
    icmph->checksum = net_csum_finalize(sum);
    if (!rate_ok()) return -1;
    return ipv6_tx(&reply, src, IPV6_NH_ICMPV6);
}
