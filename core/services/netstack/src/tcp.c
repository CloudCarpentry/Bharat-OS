#include "tcp.h"
#include "ipv4.h"
#include "checksum.h"
#include "socket_table.h"

/* Forward declare string operations for freestanding environment */
#include <bharat/runtime/freestanding_string.h>

static uint32_t g_tcp_isn = 0x10000000u;
static tcp_output_hook_t g_tcp_output_hook = NULL;
static void *g_tcp_output_ctx = NULL;

static uint32_t tcp_next_isn(void) {
    uint32_t isn = g_tcp_isn;
    g_tcp_isn += 64000u;
    return isn;
}

void tcp_set_isn_seed(uint32_t seed) {
    g_tcp_isn = seed;
}

void tcp_set_output_hook(tcp_output_hook_t hook, void *ctx) {
    g_tcp_output_hook = hook;
    g_tcp_output_ctx = ctx;
}

tcp_state_t tcp_get_state(int sock_id) {
    socket_t *sock = socket_get(sock_id);
    if (!sock) {
        return TCP_STATE_CLOSED;
    }
    return sock->tcp_state;
}

const char *tcp_state_name(tcp_state_t state) {
    switch (state) {
        case TCP_STATE_CLOSED:       return "CLOSED";
        case TCP_STATE_LISTEN:       return "LISTEN";
        case TCP_STATE_SYN_SENT:     return "SYN_SENT";
        case TCP_STATE_SYN_RECEIVED: return "SYN_RECEIVED";
        case TCP_STATE_ESTABLISHED:  return "ESTABLISHED";
        case TCP_STATE_FIN_WAIT_1:   return "FIN_WAIT_1";
        case TCP_STATE_FIN_WAIT_2:   return "FIN_WAIT_2";
        case TCP_STATE_CLOSE_WAIT:   return "CLOSE_WAIT";
        case TCP_STATE_CLOSING:      return "CLOSING";
        case TCP_STATE_LAST_ACK:     return "LAST_ACK";
        case TCP_STATE_TIME_WAIT:    return "TIME_WAIT";
        default:                     return "UNKNOWN";
    }
}

static uint32_t tcp_resolve_src_ip(socket_t *sock, uint32_t dst_ip) {
    if (sock && sock->local_ip != SOCK_ANY_IP) {
        return sock->local_ip;
    }
    return ipv4_get_source_ip(dst_ip);
}

static int tcp_emit_segment(uint32_t src_ip, uint16_t src_port,
                            uint32_t dst_ip, uint16_t dst_port,
                            uint32_t seq, uint32_t ack,
                            uint8_t flags, uint16_t window,
                            const uint8_t *data, uint16_t len) {
    if (src_ip == 0) {
        return -1;
    }
    if (len > 0 && !data) {
        return -1;
    }

    uint32_t total_len = sizeof(tcphdr_t) + (uint32_t)len;
    if (total_len > (NETBUF_MAX_SIZE - NETBUF_DEFAULT_HEADROOM) || total_len > 0xFFFFu) {
        return -1;
    }

    netbuf_t nb;
    netbuf_init(&nb);

    if (len > 0) {
        uint8_t *payload = netbuf_put(&nb, len);
        if (!payload) {
            return -1;
        }
        memcpy(payload, data, len);
    }

    tcphdr_t *tcph = (tcphdr_t *)netbuf_push(&nb, sizeof(tcphdr_t));
    if (!tcph) {
        return -1;
    }

    memset(tcph, 0, sizeof(tcphdr_t));
    tcph->source = bnet_htons(src_port);
    tcph->dest = bnet_htons(dst_port);
    tcph->seq = bnet_htonl(seq);
    tcph->ack_seq = (flags & TCP_FLAG_ACK) ? bnet_htonl(ack) : 0;
    tcph->doff = 5;
    tcph->fin = (flags & TCP_FLAG_FIN) ? 1u : 0u;
    tcph->syn = (flags & TCP_FLAG_SYN) ? 1u : 0u;
    tcph->rst = (flags & TCP_FLAG_RST) ? 1u : 0u;
    tcph->psh = (flags & TCP_FLAG_PSH) ? 1u : 0u;
    tcph->ack = (flags & TCP_FLAG_ACK) ? 1u : 0u;
    tcph->urg = (flags & TCP_FLAG_URG) ? 1u : 0u;
    tcph->window = bnet_htons(window);
    tcph->check = 0;
    tcph->urg_ptr = 0;

    tcph->check = net_csum_tcp_ipv4(tcph, total_len, src_ip, dst_ip);

    if (g_tcp_output_hook) {
        return g_tcp_output_hook(&nb, src_ip, dst_ip, g_tcp_output_ctx);
    }
    return ipv4_tx(&nb, dst_ip, IPPROTO_TCP);
}

int tcp_send_rst(uint32_t src_ip, uint16_t src_port,
                 uint32_t dst_ip, uint16_t dst_port,
                 uint32_t seq, uint32_t ack, uint8_t has_ack) {
    uint8_t flags = TCP_FLAG_RST | (has_ack ? TCP_FLAG_ACK : 0u);
    return tcp_emit_segment(src_ip, src_port, dst_ip, dst_port,
                            seq, has_ack ? ack : 0u, flags, 0, NULL, 0);
}

static int tcp_send_ctrl(socket_t *sock, uint32_t dst_ip, uint16_t dst_port,
                         uint32_t seq, uint8_t flags) {
    uint32_t src_ip = tcp_resolve_src_ip(sock, dst_ip);
    if (src_ip == 0) {
        return -1;
    }
    return tcp_emit_segment(src_ip, sock->local_port, dst_ip, dst_port,
                            seq, sock->tcp_ack, flags, sock->tcp_window, NULL, 0);
}

/* RFC 793 section 3.9 segment sequence acceptability test. */
static int tcp_seq_acceptable(const socket_t *sock, uint32_t seg_seq, uint32_t seg_len) {
    uint32_t rcv_nxt = sock->tcp_ack;
    uint32_t rcv_wnd = sock->tcp_window;
    uint32_t rcv_end = rcv_nxt + rcv_wnd;

    if (seg_len == 0) {
        if (rcv_wnd == 0) {
            return seg_seq == rcv_nxt;
        }
        return tcp_seq_ge(seg_seq, rcv_nxt) && tcp_seq_lt(seg_seq, rcv_end);
    }

    if (rcv_wnd == 0) {
        return 0;
    }

    uint32_t seg_last = seg_seq + seg_len - 1u;
    int start_ok = tcp_seq_ge(seg_seq, rcv_nxt) && tcp_seq_lt(seg_seq, rcv_end);
    int end_ok = tcp_seq_ge(seg_last, rcv_nxt) && tcp_seq_lt(seg_last, rcv_end);
    return start_ok || end_ok;
}

static void tcp_enter_closed(socket_t *sock, uint8_t rst_received) {
    sock->tcp_state = TCP_STATE_CLOSED;
    sock->tcp_fin_sent = 0;
    sock->tcp_fin_received = 0;
    sock->tcp_rst_received = rst_received;
}

static int tcp_send_rst_for_segment(uint32_t local_ip, uint16_t local_port,
                                    uint32_t peer_ip, uint16_t peer_port,
                                    const tcphdr_t *tcph, uint32_t seg_seq,
                                    uint32_t seg_ack, uint32_t seg_len) {
    if (tcph->rst) {
        return 0;
    }
    if (tcph->ack) {
        return tcp_send_rst(local_ip, local_port, peer_ip, peer_port,
                            seg_ack, 0, 0);
    }
    return tcp_send_rst(local_ip, local_port, peer_ip, peer_port,
                        0, seg_seq + seg_len, 1);
}

int tcp_listen(int sock_id) {
    socket_t *sock = socket_get(sock_id);
    if (!sock || sock->local_port == 0) {
        return -1;
    }
    if (sock->tcp_state != TCP_STATE_CLOSED) {
        return -1;
    }
    sock->tcp_remote_ip = 0;
    sock->tcp_remote_port = 0;
    sock->tcp_fin_sent = 0;
    sock->tcp_fin_received = 0;
    sock->tcp_rst_received = 0;
    sock->tcp_state = TCP_STATE_LISTEN;
    return 0;
}

int tcp_connect(int sock_id, uint32_t dst_ip, uint16_t dst_port) {
    socket_t *sock = socket_get(sock_id);
    if (!sock || sock->local_port == 0 || dst_ip == 0 || dst_port == 0) {
        return -1;
    }
    if (sock->tcp_state != TCP_STATE_CLOSED) {
        return -1;
    }

    uint32_t src_ip = tcp_resolve_src_ip(sock, dst_ip);
    if (src_ip == 0) {
        return -1;
    }

    uint32_t iss = tcp_next_isn();
    sock->tcp_remote_ip = dst_ip;
    sock->tcp_remote_port = dst_port;
    sock->tcp_iss = iss;
    sock->tcp_irs = 0;
    sock->tcp_snd_una = iss;
    sock->tcp_seq = iss + 1u;
    sock->tcp_ack = 0;
    sock->tcp_fin_sent = 0;
    sock->tcp_fin_received = 0;
    sock->tcp_rst_received = 0;
    sock->tcp_state = TCP_STATE_SYN_SENT;

    int res = tcp_emit_segment(src_ip, sock->local_port, dst_ip, dst_port,
                               iss, 0, TCP_FLAG_SYN, sock->tcp_window, NULL, 0);
    if (res != 0) {
        sock->tcp_state = TCP_STATE_CLOSED;
        sock->tcp_remote_ip = 0;
        sock->tcp_remote_port = 0;
        sock->tcp_seq = iss;
        return -1;
    }

    return 0;
}

int tcp_close(int sock_id) {
    socket_t *sock = socket_get(sock_id);
    if (!sock) {
        return -1;
    }

    switch (sock->tcp_state) {
        case TCP_STATE_CLOSED:
            return 0;
        case TCP_STATE_LISTEN:
        case TCP_STATE_SYN_SENT:
            tcp_enter_closed(sock, 0);
            return 0;
        case TCP_STATE_SYN_RECEIVED:
        case TCP_STATE_ESTABLISHED: {
            tcp_state_t prev_state = sock->tcp_state;
            uint32_t fin_seq = sock->tcp_seq;
            sock->tcp_seq = fin_seq + 1u;
            sock->tcp_fin_sent = 1;
            sock->tcp_state = TCP_STATE_FIN_WAIT_1;
            int res = tcp_send_ctrl(sock, sock->tcp_remote_ip, sock->tcp_remote_port,
                                    fin_seq, TCP_FLAG_FIN | TCP_FLAG_ACK);
            if (res != 0) {
                sock->tcp_seq = fin_seq;
                sock->tcp_fin_sent = 0;
                sock->tcp_state = prev_state;
                return -1;
            }
            return 0;
        }
        case TCP_STATE_CLOSE_WAIT: {
            uint32_t fin_seq = sock->tcp_seq;
            sock->tcp_seq = fin_seq + 1u;
            sock->tcp_fin_sent = 1;
            sock->tcp_state = TCP_STATE_LAST_ACK;
            int res = tcp_send_ctrl(sock, sock->tcp_remote_ip, sock->tcp_remote_port,
                                    fin_seq, TCP_FLAG_FIN | TCP_FLAG_ACK);
            if (res != 0) {
                sock->tcp_seq = fin_seq;
                sock->tcp_fin_sent = 0;
                sock->tcp_state = TCP_STATE_CLOSE_WAIT;
                return -1;
            }
            return 0;
        }
        case TCP_STATE_FIN_WAIT_1:
        case TCP_STATE_FIN_WAIT_2:
        case TCP_STATE_CLOSING:
        case TCP_STATE_LAST_ACK:
        case TCP_STATE_TIME_WAIT:
        default:
            return -1;
    }
}

int tcp_abort(int sock_id) {
    socket_t *sock = socket_get(sock_id);
    if (!sock) {
        return -1;
    }

    switch (sock->tcp_state) {
        case TCP_STATE_SYN_RECEIVED:
        case TCP_STATE_ESTABLISHED:
        case TCP_STATE_FIN_WAIT_1:
        case TCP_STATE_FIN_WAIT_2:
        case TCP_STATE_CLOSE_WAIT:
        case TCP_STATE_CLOSING:
        case TCP_STATE_LAST_ACK:
            if (sock->tcp_remote_ip != 0 && sock->tcp_remote_port != 0) {
                uint32_t src_ip = tcp_resolve_src_ip(sock, sock->tcp_remote_ip);
                if (src_ip != 0) {
                    (void)tcp_send_rst(src_ip, sock->local_port,
                                       sock->tcp_remote_ip, sock->tcp_remote_port,
                                       sock->tcp_seq, 0, 0);
                }
            }
            break;
        default:
            break;
    }

    tcp_enter_closed(sock, 0);
    return 0;
}

static int tcp_rx_listen(socket_t *sock, const tcphdr_t *tcph,
                         uint32_t src_ip, uint16_t src_port,
                         uint32_t dst_ip, uint32_t seg_seq,
                         uint32_t seg_ack, uint16_t seg_wnd) {
    if (tcph->rst) {
        return 0;
    }
    if (tcph->ack) {
        (void)tcp_send_rst(dst_ip, sock->local_port, src_ip, src_port,
                           seg_ack, 0, 0);
        return 0;
    }
    if (!tcph->syn) {
        return 0;
    }

    uint32_t iss = tcp_next_isn();
    sock->tcp_remote_ip = src_ip;
    sock->tcp_remote_port = src_port;
    sock->tcp_irs = seg_seq;
    sock->tcp_ack = seg_seq + 1u;
    sock->tcp_iss = iss;
    sock->tcp_snd_una = iss;
    sock->tcp_seq = iss + 1u;
    sock->tcp_peer_window = seg_wnd;
    sock->tcp_fin_sent = 0;
    sock->tcp_fin_received = 0;
    sock->tcp_rst_received = 0;
    sock->tcp_state = TCP_STATE_SYN_RECEIVED;

    int res = tcp_emit_segment(dst_ip, sock->local_port, src_ip, src_port,
                               iss, sock->tcp_ack, TCP_FLAG_SYN | TCP_FLAG_ACK,
                               sock->tcp_window, NULL, 0);
    if (res != 0) {
        sock->tcp_state = TCP_STATE_LISTEN;
        sock->tcp_remote_ip = 0;
        sock->tcp_remote_port = 0;
        sock->tcp_seq = iss;
        return res;
    }

    return 0;
}

static int tcp_rx_syn_sent(socket_t *sock, const tcphdr_t *tcph,
                           uint32_t src_ip, uint16_t src_port,
                           uint32_t dst_ip, uint32_t seg_seq,
                           uint32_t seg_ack, uint16_t seg_wnd) {
    if (sock->tcp_remote_ip != 0 &&
        (src_ip != sock->tcp_remote_ip || src_port != sock->tcp_remote_port)) {
        return 0;
    }

    int ack_ok = 0;
    if (tcph->ack) {
        if (tcp_seq_le(seg_ack, sock->tcp_iss) || tcp_seq_gt(seg_ack, sock->tcp_seq)) {
            if (!tcph->rst) {
                (void)tcp_send_rst(dst_ip, sock->local_port, src_ip, src_port,
                                   seg_ack, 0, 0);
            }
            return 0;
        }
        ack_ok = 1;
    }

    if (tcph->rst) {
        /* RFC 793: only accept RST in SYN_SENT when accompanied by an acceptable ACK. */
        if (ack_ok) {
            tcp_enter_closed(sock, 1);
        }
        return 0;
    }

    if (!tcph->syn) {
        return 0;
    }

    sock->tcp_irs = seg_seq;
    sock->tcp_ack = seg_seq + 1u;
    sock->tcp_peer_window = seg_wnd;

    if (ack_ok) {
        sock->tcp_snd_una = seg_ack;
        sock->tcp_state = TCP_STATE_ESTABLISHED;
        return tcp_emit_segment(dst_ip, sock->local_port, src_ip, src_port,
                                sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                                sock->tcp_window, NULL, 0);
    }

    /* Simultaneous open: SYN received without ACK -> SYN_RECEIVED, reply SYN|ACK. */
    sock->tcp_state = TCP_STATE_SYN_RECEIVED;
    return tcp_emit_segment(dst_ip, sock->local_port, src_ip, src_port,
                            sock->tcp_iss, sock->tcp_ack, TCP_FLAG_SYN | TCP_FLAG_ACK,
                            sock->tcp_window, NULL, 0);
}

int tcp_rx(netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip) {
    if (!nb || netbuf_len(nb) < sizeof(tcphdr_t)) {
        return -1; // Runt packet
    }

    tcphdr_t *tcph = (tcphdr_t *)netbuf_data(nb);
    if (tcph->doff < 5) {
        return -1; // Invalid data offset (header smaller than 20 bytes)
    }

    uint16_t header_len = (uint16_t)(tcph->doff * 4u);
    if (netbuf_len(nb) < header_len) {
        return -1; // Truncated header
    }

    // Verify Checksum
    if (nb->flags & NETBUF_F_RX_L4_CSUM_BAD) {
        return -1;
    }
    if (!(nb->flags & NETBUF_F_RX_L4_CSUM_OK)) {
        uint16_t orig_check = tcph->check;
        tcph->check = 0;

        uint16_t calc_check = net_csum_tcp_ipv4(tcph, netbuf_len(nb), src_ip, dst_ip);

        if (orig_check != calc_check) {
            tcph->check = orig_check;
            return -1; // Checksum failed
        }
        tcph->check = orig_check;
    }

    // Reject illegal simultaneous control flag combinations
    if ((tcph->syn && tcph->rst) || (tcph->syn && tcph->fin) || (tcph->fin && tcph->rst)) {
        return -1;
    }

    uint16_t src_port = bnet_ntohs(tcph->source);
    uint16_t dst_port = bnet_ntohs(tcph->dest);
    uint32_t seg_seq = bnet_ntohl(tcph->seq);
    uint32_t seg_ack = bnet_ntohl(tcph->ack_seq);
    uint16_t seg_wnd = bnet_ntohs(tcph->window);
    uint16_t payload_len = (uint16_t)(netbuf_len(nb) - header_len);
    uint32_t seg_len = (uint32_t)payload_len + (tcph->syn ? 1u : 0u) + (tcph->fin ? 1u : 0u);

    // Look up socket
    socket_t *sock = socket_lookup(dst_ip, dst_port);
    if (!sock) {
        (void)tcp_send_rst_for_segment(dst_ip, dst_port, src_ip, src_port,
                                       tcph, seg_seq, seg_ack, seg_len);
        return -1;
    }

    if (sock->tcp_state == TCP_STATE_CLOSED) {
        (void)tcp_send_rst_for_segment(dst_ip, dst_port, src_ip, src_port,
                                       tcph, seg_seq, seg_ack, seg_len);
        return -1;
    }

    if (sock->tcp_state == TCP_STATE_LISTEN) {
        return tcp_rx_listen(sock, tcph, src_ip, src_port, dst_ip, seg_seq, seg_ack, seg_wnd);
    }

    if (sock->tcp_state == TCP_STATE_SYN_SENT) {
        return tcp_rx_syn_sent(sock, tcph, src_ip, src_port, dst_ip, seg_seq, seg_ack, seg_wnd);
    }

    /* Synchronized states: check peer tuple if bound to a peer. */
    if (sock->tcp_remote_ip != 0 &&
        (src_ip != sock->tcp_remote_ip || src_port != sock->tcp_remote_port)) {
        (void)tcp_send_rst_for_segment(dst_ip, dst_port, src_ip, src_port,
                                       tcph, seg_seq, seg_ack, seg_len);
        return 0;
    }

    /* Simultaneous open completion: peer's SYN|ACK arrives while we are in SYN_RECEIVED. */
    if (sock->tcp_state == TCP_STATE_SYN_RECEIVED && tcph->syn && tcph->ack &&
        seg_seq == sock->tcp_irs && payload_len == 0 && !tcph->fin) {
        if (tcp_seq_gt(seg_ack, sock->tcp_snd_una) && tcp_seq_le(seg_ack, sock->tcp_seq)) {
            sock->tcp_snd_una = seg_ack;
            sock->tcp_peer_window = seg_wnd;
            sock->tcp_state = TCP_STATE_ESTABLISHED;
            return tcp_emit_segment(dst_ip, dst_port, src_ip, src_port,
                                    sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                                    sock->tcp_window, NULL, 0);
        }
        (void)tcp_send_rst(dst_ip, dst_port, src_ip, src_port, seg_ack, 0, 0);
        return 0;
    }

    /* Step 1: Sequence number acceptability check. */
    if (!tcp_seq_acceptable(sock, seg_seq, seg_len)) {
        if (!tcph->rst) {
            (void)tcp_emit_segment(dst_ip, dst_port, src_ip, src_port,
                                   sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                                   sock->tcp_window, NULL, 0);
        }
        return 0;
    }

    /* Step 2: RST bit. */
    if (tcph->rst) {
        tcp_enter_closed(sock, 1);
        return 0;
    }

    /* Step 3: Unexpected SYN in synchronized state. */
    if (tcph->syn) {
        (void)tcp_send_rst_for_segment(dst_ip, dst_port, src_ip, src_port,
                                       tcph, seg_seq, seg_ack, seg_len);
        tcp_enter_closed(sock, 1);
        return 0;
    }

    /* Step 4: ACK bit is mandatory in synchronized states. */
    if (!tcph->ack) {
        return 0;
    }

    /* Step 5: ACK processing. */
    if (sock->tcp_state == TCP_STATE_SYN_RECEIVED) {
        if (tcp_seq_gt(seg_ack, sock->tcp_snd_una) && tcp_seq_le(seg_ack, sock->tcp_seq)) {
            sock->tcp_snd_una = seg_ack;
            sock->tcp_peer_window = seg_wnd;
            sock->tcp_state = TCP_STATE_ESTABLISHED;
        } else {
            (void)tcp_send_rst(dst_ip, dst_port, src_ip, src_port, seg_ack, 0, 0);
            return 0;
        }
    } else if (sock->tcp_state == TCP_STATE_TIME_WAIT) {
        if (tcph->fin) {
            (void)tcp_emit_segment(dst_ip, dst_port, src_ip, src_port,
                                   sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                                   sock->tcp_window, NULL, 0);
        }
        return 0;
    } else {
        if (tcp_seq_gt(seg_ack, sock->tcp_seq)) {
            /* ACK for data we have not sent yet: send dup ACK and drop. */
            (void)tcp_emit_segment(dst_ip, dst_port, src_ip, src_port,
                                   sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                                   sock->tcp_window, NULL, 0);
            return 0;
        }
        if (tcp_seq_gt(seg_ack, sock->tcp_snd_una)) {
            sock->tcp_snd_una = seg_ack;
            sock->tcp_peer_window = seg_wnd;
        } else if (seg_ack == sock->tcp_snd_una) {
            sock->tcp_peer_window = seg_wnd;
        }

        if (sock->tcp_fin_sent && sock->tcp_snd_una == sock->tcp_seq) {
            if (sock->tcp_state == TCP_STATE_FIN_WAIT_1) {
                sock->tcp_state = TCP_STATE_FIN_WAIT_2;
            } else if (sock->tcp_state == TCP_STATE_CLOSING) {
                sock->tcp_state = TCP_STATE_TIME_WAIT;
            } else if (sock->tcp_state == TCP_STATE_LAST_ACK) {
                tcp_enter_closed(sock, 0);
                return 0;
            }
        }
    }

    /* Step 6: Segment payload processing. */
    netbuf_pull(nb, header_len);
    int need_ack = 0;

    if (payload_len > 0 &&
        (sock->tcp_state == TCP_STATE_ESTABLISHED ||
         sock->tcp_state == TCP_STATE_FIN_WAIT_1 ||
         sock->tcp_state == TCP_STATE_FIN_WAIT_2)) {
        uint32_t seg_end = seg_seq + payload_len;
        if (tcp_seq_le(seg_seq, sock->tcp_ack) && tcp_seq_gt(seg_end, sock->tcp_ack)) {
            uint32_t overlap = sock->tcp_ack - seg_seq;
            uint16_t deliver_len = (uint16_t)(payload_len - overlap);
            const uint8_t *deliver_ptr = netbuf_data(nb) + overlap;

            sock->tcp_ack += deliver_len;
            need_ack = 1;

            if (sock->rx_callback) {
                sock->rx_callback(sock->id, src_ip, src_port, deliver_ptr, deliver_len);
            }
        } else if (tcp_seq_gt(seg_seq, sock->tcp_ack)) {
            /* Out-of-order segment: do not deliver or advance RCV.NXT; send dup ACK. */
            need_ack = 1;
        }
    }

    /* Step 7: FIN bit processing (only when FIN sits exactly at RCV.NXT). */
    int sent_fin_ack = 0;
    if (tcph->fin && (seg_seq + payload_len == sock->tcp_ack)) {
        if (sock->tcp_state == TCP_STATE_ESTABLISHED ||
            sock->tcp_state == TCP_STATE_FIN_WAIT_1 ||
            sock->tcp_state == TCP_STATE_FIN_WAIT_2) {
            sock->tcp_ack += 1u;
            sock->tcp_fin_received = 1;

            if (sock->tcp_state == TCP_STATE_ESTABLISHED) {
                sock->tcp_state = TCP_STATE_CLOSE_WAIT;
            } else if (sock->tcp_state == TCP_STATE_FIN_WAIT_1) {
                if (sock->tcp_fin_sent && sock->tcp_snd_una == sock->tcp_seq) {
                    sock->tcp_state = TCP_STATE_TIME_WAIT;
                } else {
                    sock->tcp_state = TCP_STATE_CLOSING;
                }
            } else if (sock->tcp_state == TCP_STATE_FIN_WAIT_2) {
                sock->tcp_state = TCP_STATE_TIME_WAIT;
            }

            (void)tcp_emit_segment(dst_ip, dst_port, src_ip, src_port,
                                   sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                                   sock->tcp_window, NULL, 0);
            sent_fin_ack = 1;
        } else if (sock->tcp_state == TCP_STATE_CLOSE_WAIT ||
                   sock->tcp_state == TCP_STATE_CLOSING ||
                   sock->tcp_state == TCP_STATE_LAST_ACK) {
            (void)tcp_emit_segment(dst_ip, dst_port, src_ip, src_port,
                                   sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                                   sock->tcp_window, NULL, 0);
            sent_fin_ack = 1;
        }
    }

    if (need_ack && !sent_fin_ack) {
        (void)tcp_emit_segment(dst_ip, dst_port, src_ip, src_port,
                               sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                               sock->tcp_window, NULL, 0);
    }

    return 0;
}

int tcp_tx(int sock_id, uint32_t dst_ip, uint16_t dst_port, const uint8_t *data, uint16_t len) {
    socket_t *sock = socket_get(sock_id);
    if (!sock) {
        return -1;
    }

    // Only allow payload transmission in ESTABLISHED or half-closed CLOSE_WAIT
    if (sock->tcp_state != TCP_STATE_ESTABLISHED &&
        sock->tcp_state != TCP_STATE_CLOSE_WAIT) {
        return -1;
    }

    if (len > 0 && !data) {
        return -1;
    }

    uint32_t src_ip = tcp_resolve_src_ip(sock, dst_ip);
    if (src_ip == 0) {
        return -1;
    }

    uint8_t flags = TCP_FLAG_ACK | ((len > 0) ? TCP_FLAG_PSH : 0u);
    uint32_t seg_seq = sock->tcp_seq;
    sock->tcp_seq = seg_seq + len;
    int res = tcp_emit_segment(src_ip, sock->local_port, dst_ip, dst_port,
                               seg_seq, sock->tcp_ack, flags,
                               sock->tcp_window, data, len);
    if (res != 0) {
        sock->tcp_seq = seg_seq;
    }

    return res;
}
