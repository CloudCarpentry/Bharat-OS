#ifndef NETSTACK_LOOPBACK_H
#define NETSTACK_LOOPBACK_H

#include "netbuf.h"

/* Transmit a packet to the loopback interface.
   In the default (synchronous) mode this feeds the packet straight back into
   IPv4 RX. In deferred mode (used by the service loop) it queues a bounded
   copy so packet RX never re-enters the TCP state machine synchronously. */
int loopback_tx(netbuf_t *nb);

/* Enable/disable deferred loopback delivery. Disabling clears queued packets.
   Deferred mode is opt-in so existing synchronous host tests keep behavior. */
void loopback_set_deferred(int enable);

/* Deliver at most `budget` queued loopback packets. Returns the number
   delivered, or -1 if deferred mode is not active. Bounded: never loops
   without limit even when RX generates more loopback traffic. */
int loopback_drain(unsigned int budget);

/* Number of packets waiting in the deferred queue (0 in sync mode). */
unsigned int loopback_pending(void);

#endif // NETSTACK_LOOPBACK_H
