#include "loopback.h"
#include "ipv4.h"

#define LOOPBACK_QUEUE_CAP 8u

static netbuf_t g_loopback_q[LOOPBACK_QUEUE_CAP];
static unsigned int g_loopback_head;
static unsigned int g_loopback_tail;
static unsigned int g_loopback_count;
static int g_loopback_deferred;

void loopback_set_deferred(int enable) {
    g_loopback_deferred = enable ? 1 : 0;
    g_loopback_head = 0u;
    g_loopback_tail = 0u;
    g_loopback_count = 0u;
}

unsigned int loopback_pending(void) {
    return g_loopback_count;
}

int loopback_tx(netbuf_t *nb) {
    if (!nb) {
        return -1;
    }
    if (!g_loopback_deferred) {
        return ipv4_rx(nb);
    }
    if (g_loopback_count >= LOOPBACK_QUEUE_CAP) {
        /* Explicit bounded failure; TCP reports it instead of dropping silently. */
        return -1;
    }
    g_loopback_q[g_loopback_tail] = *nb;
    g_loopback_tail = (g_loopback_tail + 1u) % LOOPBACK_QUEUE_CAP;
    g_loopback_count++;
    return 0;
}

int loopback_drain(unsigned int budget) {
    if (!g_loopback_deferred) {
        return 0;
    }
    int delivered = 0;
    while (budget > 0u && g_loopback_count > 0u) {
        netbuf_t nb = g_loopback_q[g_loopback_head];
        g_loopback_head = (g_loopback_head + 1u) % LOOPBACK_QUEUE_CAP;
        g_loopback_count--;
        budget--;
        (void)ipv4_rx(&nb);
        delivered++;
    }
    return delivered;
}
