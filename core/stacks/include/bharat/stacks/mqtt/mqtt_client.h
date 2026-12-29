#ifndef BHARAT_STACKS_MQTT_CLIENT_H
#define BHARAT_STACKS_MQTT_CLIENT_H

#include "bharat/stacks/mqtt/mqtt.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Bounded, transport-independent MQTT 3.1.1 client state machine
 * (BH-IND-003B, extended with subscriptions and incoming message dispatch by
 * BH-IND-003C).
 *
 * Freestanding C11: no malloc, no POSIX, no threads, no global mutable state,
 * no floating point, no busy-wait loops. The caller owns the client object,
 * the RX/TX byte buffers and provides time and transport callbacks.
 *
 * Supported behaviour:
 * - Clean-session CONNECT / CONNACK handshake.
 * - QoS 0 PUBLISH and QoS 1 PUBLISH with bounded pending packet tracking.
 * - PUBACK handling with non-zero, collision-free packet identifiers.
 * - Bounded topic subscription registry (SUBSCRIBE/SUBACK,
 *   UNSUBSCRIBE/UNSUBACK) with wildcard filter validation.
 * - Incoming QoS 0/1 PUBLISH dispatch with application acceptance callback and
 *   client-side PUBACK for accepted QoS 1 messages.
 * - Keepalive PINGREQ and bounded PINGRESP timeout.
 * - Partial writes, transport backpressure and bounded reconnect backoff.
 * - Explicit delivery outcome: PENDING, ACKNOWLEDGED, FAILED or UNCERTAIN.
 *
 * Clean sessions are always requested. Pending QoS 1 messages are never
 * replayed automatically after a lost connection: fully transmitted messages
 * without PUBACK become UNCERTAIN and unsent messages become FAILED. The
 * application decides whether to retry. Subscriptions are invalidated when a
 * connection ends; the application performs explicit resubscription after a
 * reconnect.
 *
 * QoS 2, persistent sessions, TLS, authentication and MQTT 5 are not
 * supported. */

#define BH_MQTT_CLIENT_MAX_PENDING 8u
#define BH_MQTT_CLIENT_MAX_SUBSCRIPTIONS 4u
#define BH_MQTT_SUBSCRIPTION_FILTER_MAX 64u

/* Transport status values returned by the caller callbacks. */
typedef enum {
    BH_MQTT_IO_OK = 0,
    BH_MQTT_IO_WOULD_BLOCK = 1, /* no progress now; retry on a later step */
    BH_MQTT_IO_CLOSED = -1,     /* peer closed the connection */
    BH_MQTT_IO_ERROR = -2       /* transport failure */
} bh_mqtt_io_status_t;

/* Caller-provided transport callbacks.
 * - connect: non-blocking open. Returns OK when connected, WOULD_BLOCK while
 *   connection setup is still in progress, CLOSED/ERROR on failure.
 * - close: closes the transport if open; the client only calls it when it
 *   considers the transport open. May be NULL when nothing must be closed.
 * - write: accepts 0..len bytes in *written and returns the progress status.
 *   A short write or WOULD_BLOCK means backpressure; the client retries later.
 * - read: accepts 0..cap bytes in *read_len. WOULD_BLOCK with *read_len == 0
 *   means no data is available now.
 * - now_ms: monotonic clock in milliseconds. No spin-count waits are used. */
typedef struct {
    void *ctx;
    bh_mqtt_io_status_t (*connect)(void *ctx);
    void (*close)(void *ctx);
    bh_mqtt_io_status_t (*write)(void *ctx,
                                 const uint8_t *data,
                                 size_t len,
                                 size_t *written);
    bh_mqtt_io_status_t (*read)(void *ctx,
                                uint8_t *data,
                                size_t cap,
                                size_t *read_len);
    uint64_t (*now_ms)(void *ctx);
} bh_mqtt_transport_t;

/* Application message acceptance result.
 * - ACCEPTED: the application owns the message; for QoS 1 the client queues
 *   PUBACK before consuming the packet.
 * - NO_CAPACITY: temporary backpressure. The client keeps the packet in the
 *   bounded stream buffer, does not PUBACK it, stops reading more RX data and
 *   retries the callback on later steps.
 * - REJECTED: the application refuses the message. The packet is consumed and
 *   never PUBACKed, so a broker may redeliver a QoS 1 message later. */
typedef enum {
    BH_MQTT_RX_ACCEPTED = 0,
    BH_MQTT_RX_NO_CAPACITY = 1,
    BH_MQTT_RX_REJECTED = 2
} bh_mqtt_rx_result_t;

/* Decoded message view passed to the application callback. The topic and
 * payload point into the client RX buffer and are valid only during the
 * callback. Copy any data that must outlive the callback. The callback must
 * not call mutating client functions and must not recurse into the client. */
typedef struct {
    const char *topic;
    size_t topic_len;
    const uint8_t *payload;
    size_t payload_len;
    uint8_t qos;
    bool dup;
    bool retain;
    uint16_t packet_id; /* 0 for QoS 0 */
} bh_mqtt_rx_message_t;

typedef bh_mqtt_rx_result_t (*bh_mqtt_message_cb_t)(void *ctx,
                                                    const bh_mqtt_rx_message_t *msg);

typedef struct {
    const bh_mqtt_transport_t *transport;
    const char *client_id;        /* 1..23 ASCII [0-9A-Za-z] bytes; copied */
    size_t client_id_len;
    uint16_t keep_alive_s;        /* 0 disables keepalive */
    uint16_t initial_packet_id;   /* 1..65535; 0 means 1 */
    uint32_t max_packet_size;     /* >= 5, <= rx_cap and <= tx_cap */
    uint32_t connect_timeout_ms;  /* must be > 0 */
    uint32_t pingresp_timeout_ms; /* must be > 0 when keep_alive_s > 0 */
    uint32_t reconnect_initial_ms;/* > 0 when reconnects are allowed */
    uint32_t reconnect_max_ms;    /* >= reconnect_initial_ms */
    uint8_t max_reconnect_attempts; /* 0 disables automatic reconnect */
    uint8_t max_pending;          /* 1..BH_MQTT_CLIENT_MAX_PENDING */
    uint8_t *rx_buffer;           /* caller-owned incoming byte buffer */
    size_t rx_cap;
    uint8_t *tx_buffer;           /* caller-owned outgoing byte buffer */
    size_t tx_cap;
    void *app_ctx;                /* opaque pointer for on_message */
    bh_mqtt_message_cb_t on_message; /* optional incoming message callback */
    uint8_t max_subscriptions;    /* 0 disables, up to BH_MQTT_CLIENT_MAX_SUBSCRIPTIONS */
} bh_mqtt_client_config_t;

typedef enum {
    BH_MQTT_CLIENT_DISCONNECTED = 0,
    BH_MQTT_CLIENT_CONNECTING = 1,
    BH_MQTT_CLIENT_CONNECTED = 2,
    BH_MQTT_CLIENT_DISCONNECTING = 3,
    BH_MQTT_CLIENT_FAULTED = 4
} bh_mqtt_client_state_t;

typedef enum {
    BH_MQTT_DELIVERY_PENDING = 0,      /* queued or awaiting PUBACK */
    BH_MQTT_DELIVERY_ACKNOWLEDGED = 1, /* PUBACK received */
    BH_MQTT_DELIVERY_FAILED = 2,       /* not fully transmitted on close */
    BH_MQTT_DELIVERY_UNCERTAIN = 3     /* fully transmitted, no PUBACK */
} bh_mqtt_delivery_state_t;

typedef struct {
    uint16_t packet_id;
    uint8_t state; /* bh_mqtt_delivery_state_t */
    bool used;
    bool transmitted; /* all bytes handed to transport->write */
} bh_mqtt_pending_entry_t;

typedef enum {
    BH_MQTT_SUBSCRIPTION_PENDING = 0,       /* SUBSCRIBE awaiting SUBACK */
    BH_MQTT_SUBSCRIPTION_ACTIVE = 1,        /* SUBACK granted */
    BH_MQTT_SUBSCRIPTION_REJECTED = 2,      /* SUBACK 0x80 or refused result */
    BH_MQTT_SUBSCRIPTION_UNSUBSCRIBING = 3, /* UNSUBSCRIBE awaiting UNSUBACK */
    BH_MQTT_SUBSCRIPTION_INTERRUPTED = 4,   /* transaction cut by connection end */
    BH_MQTT_SUBSCRIPTION_STALE = 5          /* active subscription invalidated */
} bh_mqtt_subscription_state_t;

/* Caller-owned registry entry (stored inside bh_mqtt_client_t). The filter is
 * copied into the fixed filter buffer; maximum stored filter length is
 * BH_MQTT_SUBSCRIPTION_FILTER_MAX bytes. */
typedef struct {
    bool used;
    uint8_t state; /* bh_mqtt_subscription_state_t */
    uint8_t requested_qos;
    uint8_t granted_qos;
    uint16_t packet_id; /* pending transaction id, 0 when none */
    uint16_t filter_len;
    char filter[BH_MQTT_SUBSCRIPTION_FILTER_MAX];
} bh_mqtt_subscription_entry_t;

typedef struct {
    uint16_t packet_id;
    uint64_t end_offset; /* absolute TX byte count when packet ended */
} bh_mqtt_tx_marker_t;

/* Client session state. The object is caller-owned and contains the bounded
 * pending table (BH_MQTT_CLIENT_MAX_PENDING entries) and TX markers. The RX
 * byte buffer, TX byte buffer and stream state are also caller-owned. */
typedef struct {
    bh_mqtt_transport_t transport;
    char client_id[BH_MQTT_CLIENT_ID_MAX_LEN];
    size_t client_id_len;
    uint16_t keep_alive_s;
    uint16_t initial_packet_id;
    uint16_t next_packet_id;
    uint32_t max_packet_size;
    uint32_t connect_timeout_ms;
    uint32_t pingresp_timeout_ms;
    uint32_t reconnect_initial_ms;
    uint32_t reconnect_max_ms;
    uint8_t max_reconnect_attempts;
    uint8_t max_pending;
    uint8_t max_subscriptions;
    uint8_t state; /* bh_mqtt_client_state_t */
    bool initialized;
    bool transport_open;
    bool connect_sent;
    bool ping_pending;
    bool reconnect_pending;
    bool in_callback;
    bool rx_blocked;
    uint8_t reconnect_attempts;
    bh_mqtt_status_t last_error;
    uint64_t next_reconnect_ms;
    uint64_t deadline_ms;
    uint64_t ping_deadline_ms;
    uint64_t last_tx_ms;
    uint64_t tx_enqueued_total;
    uint64_t tx_written_total;
    uint8_t *rx_buffer;
    size_t rx_cap;
    bh_mqtt_stream_t stream;
    uint8_t *tx_buffer;
    size_t tx_cap;
    size_t tx_head;
    size_t tx_tail;
    bh_mqtt_pending_entry_t pending[BH_MQTT_CLIENT_MAX_PENDING];
    bh_mqtt_tx_marker_t markers[BH_MQTT_CLIENT_MAX_PENDING];
    size_t marker_count;
    void *app_ctx;
    bh_mqtt_message_cb_t on_message;
    bh_mqtt_subscription_entry_t subscriptions[BH_MQTT_CLIENT_MAX_SUBSCRIPTIONS];
} bh_mqtt_client_t;

/* Initialize the client to DISCONNECTED and validate the configuration. The
 * transport callbacks and client ID are copied into the client object. */
bh_mqtt_status_t bh_mqtt_client_init(bh_mqtt_client_t *client,
                                      const bh_mqtt_client_config_t *config);

/* Close the transport, clear buffers and delivery slots, and return to
 * DISCONNECTED. The configuration (callbacks, buffers, limits) is kept. */
bh_mqtt_status_t bh_mqtt_client_reset(bh_mqtt_client_t *client);

/* Start a connection attempt from DISCONNECTED or FAULTED. Automatic reconnect
 * scheduling is cancelled and the attempt counter is reset. Progress happens
 * in bh_mqtt_client_step(). */
bh_mqtt_status_t bh_mqtt_client_start(bh_mqtt_client_t *client);

/* Drive the state machine once: connect, flush TX, read RX, handle packets,
 * keepalive, deadlines and reconnect scheduling. The time callback is called
 * once per step. Returns BH_MQTT_OK unless the client entered FAULTED or an
 * internal encode failed; inspect state and last_error after each step. */
bh_mqtt_status_t bh_mqtt_client_step(bh_mqtt_client_t *client);

/* Request a graceful DISCONNECT. In CONNECTED the DISCONNECT packet is queued
 * after bytes already in the TX buffer; the client moves to DISCONNECTING and
 * closes when the buffer is flushed. Pending deliveries that do not have a
 * PUBACK become UNCERTAIN or FAILED when the transport closes. */
bh_mqtt_status_t bh_mqtt_client_disconnect(bh_mqtt_client_t *client);

/* Queue a QoS 0 PUBLISH (no delivery tracking, not retried). Requires
 * CONNECTED and enough free space in the TX buffer. */
bh_mqtt_status_t bh_mqtt_client_publish_qos0(bh_mqtt_client_t *client,
                                              const bh_mqtt_publish_t *publish);

/* Queue a QoS 1 PUBLISH. Requires CONNECTED. The packet is copied into the
 * caller-owned TX buffer now; the caller may reuse the payload immediately.
 * A non-zero packet identifier not used by any live pending slot is allocated.
 * Returns BH_MQTT_ERR_EXHAUSTED when all pending slots are in use and
 * BH_MQTT_ERR_BUFFER_TOO_SMALL when the encoded packet does not fit. */
bh_mqtt_status_t bh_mqtt_client_publish_qos1(bh_mqtt_client_t *client,
                                              const bh_mqtt_publish_t *publish,
                                              uint16_t *out_packet_id);

/* Queue a SUBSCRIBE for one topic filter with requested QoS 0 or 1. Requires
 * CONNECTED. Returns a non-zero packet identifier used by the pending
 * subscription; this identifier shares the client-originated packet-id space
 * with QoS 1 PUBLISH and UNSUBSCRIBE transactions. The entry becomes ACTIVE
 * only after a successful SUBACK, REJECTED on SUBACK 0x80, and INTERRUPTED if
 * the connection ends first. Returns BH_MQTT_ERR_EXHAUSTED when the bounded
 * subscription registry has no free slot. */
bh_mqtt_status_t bh_mqtt_client_subscribe(bh_mqtt_client_t *client,
                                           const char *filter,
                                           size_t filter_len,
                                           uint8_t requested_qos,
                                           uint16_t *out_packet_id);

/* Queue an UNSUBSCRIBE for an ACTIVE subscription. Requires CONNECTED. The
 * entry becomes UNSUBSCRIBING until UNSUBACK; on UNSUBACK the slot is freed.
 * Returns BH_MQTT_ERR_NOT_FOUND when no matching active subscription exists. */
bh_mqtt_status_t bh_mqtt_client_unsubscribe(bh_mqtt_client_t *client,
                                             const char *filter,
                                             size_t filter_len,
                                             uint16_t *out_packet_id);

/* Inspect a subscription registry entry by filter. Returns
 * BH_MQTT_ERR_NOT_FOUND when the filter is not present. */
bh_mqtt_status_t bh_mqtt_client_subscription_state(const bh_mqtt_client_t *client,
                                                    const char *filter,
                                                    size_t filter_len,
                                                    bh_mqtt_subscription_state_t *out_state,
                                                    uint8_t *out_granted_qos);

/* Free a terminal subscription entry (REJECTED, INTERRUPTED or STALE) so its
 * slot can be reused. Returns BH_MQTT_ERR_INVALID_STATE for PENDING, ACTIVE or
 * UNSUBSCRIBING entries. */
bh_mqtt_status_t bh_mqtt_client_subscription_clear(bh_mqtt_client_t *client,
                                                    const char *filter,
                                                    size_t filter_len);

bh_mqtt_status_t bh_mqtt_client_subscription_counts(const bh_mqtt_client_t *client,
                                                     uint16_t *out_active,
                                                     uint16_t *out_pending,
                                                     uint16_t *out_rejected,
                                                     uint16_t *out_interrupted,
                                                     uint16_t *out_stale);

/* Delivery inspection. Terminal entries stay in their slots until the caller
 * releases them, so packet identifiers are not reused while an outcome is
 * unreleased. */
bh_mqtt_status_t bh_mqtt_client_delivery_state(const bh_mqtt_client_t *client,
                                                uint16_t packet_id,
                                                bh_mqtt_delivery_state_t *out_state);
bh_mqtt_status_t bh_mqtt_client_delivery_release(bh_mqtt_client_t *client,
                                                  uint16_t packet_id);
bh_mqtt_status_t bh_mqtt_client_delivery_counts(const bh_mqtt_client_t *client,
                                                 uint16_t *out_pending,
                                                 uint16_t *out_acknowledged,
                                                 uint16_t *out_failed,
                                                 uint16_t *out_uncertain);

bh_mqtt_client_state_t bh_mqtt_client_get_state(const bh_mqtt_client_t *client);
bh_mqtt_status_t bh_mqtt_client_get_last_error(const bh_mqtt_client_t *client);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_MQTT_CLIENT_H */
