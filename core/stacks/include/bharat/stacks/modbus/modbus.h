#ifndef BHARAT_STACKS_MODBUS_H
#define BHARAT_STACKS_MODBUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Protocol framing limits (Modbus Application Protocol V1.1b3) */
#define BH_MODBUS_MAX_PDU          253u
#define BH_MODBUS_MAX_PDU_DATA     (BH_MODBUS_MAX_PDU - 1u)
#define BH_MODBUS_RTU_MIN_ADU      4u   /* unit(1) + fc(1) + crc(2) */
#define BH_MODBUS_RTU_MAX_ADU      256u /* unit(1) + pdu(253) + crc(2) */
#define BH_MODBUS_MBAP_LEN         7u   /* tx(2) + proto(2) + len(2) + unit(1) */
#define BH_MODBUS_TCP_MIN_ADU      8u   /* mbap(7) + fc(1) */
#define BH_MODBUS_TCP_MAX_ADU      260u /* mbap(7) + pdu(253) */
#define BH_MODBUS_TCP_STREAM_BUF_CAP (BH_MODBUS_TCP_MAX_ADU * 2u)

#define BH_MODBUS_TCP_PROTO_ID     0x0000u
#define BH_MODBUS_RTU_MAX_BAUD     10000000u
#define BH_MODBUS_RTU_STREAM_EVENT_CAP 4u
#define BH_MODBUS_MAX_COILS_READ   2000u
#define BH_MODBUS_MAX_REGS_READ    125u
#define BH_MODBUS_MAX_REGS_WRITE   123u

/* Function codes */
#define BH_MODBUS_FC_READ_COILS            0x01u
#define BH_MODBUS_FC_READ_DISCRETE_INPUTS  0x02u
#define BH_MODBUS_FC_READ_HOLDING_REGS     0x03u
#define BH_MODBUS_FC_READ_INPUT_REGS       0x04u
#define BH_MODBUS_FC_WRITE_SINGLE_COIL     0x05u
#define BH_MODBUS_FC_WRITE_SINGLE_REG      0x06u
#define BH_MODBUS_FC_WRITE_MULTIPLE_COILS  0x0Fu
#define BH_MODBUS_FC_WRITE_MULTIPLE_REGS   0x10u
#define BH_MODBUS_FC_EXCEPTION_BIT         0x80u

/* Standard exception codes */
#define BH_MODBUS_EX_ILLEGAL_FUNCTION      0x01u
#define BH_MODBUS_EX_ILLEGAL_DATA_ADDRESS  0x02u
#define BH_MODBUS_EX_ILLEGAL_DATA_VALUE    0x03u
#define BH_MODBUS_EX_SERVER_FAILURE        0x04u
#define BH_MODBUS_EX_SERVER_BUSY           0x06u

typedef enum {
    BH_MODBUS_OK = 0,
    BH_MODBUS_NEED_MORE = 1, /* TCP stream assembler: no complete frame yet */
    BH_MODBUS_ERR_INVALID_ARG = -1,
    BH_MODBUS_ERR_BAD_FRAME = -2,
    BH_MODBUS_ERR_BAD_CRC = -3,
    BH_MODBUS_ERR_BAD_LENGTH = -4,
    BH_MODBUS_ERR_BAD_PROTO_ID = -5,
    BH_MODBUS_ERR_BAD_UNIT_ID = -6,
    BH_MODBUS_ERR_BAD_TX_ID = -7,
    BH_MODBUS_ERR_TIMEOUT = -8,
    BH_MODBUS_ERR_TRANSPORT = -9,
    BH_MODBUS_ERR_EXCEPTION = -10,
    BH_MODBUS_ERR_READ_ONLY = -11,
    BH_MODBUS_ERR_BUFFER_TOO_SMALL = -12,
    BH_MODBUS_ERR_STREAM_FAULT = -13, /* TCP stream assembler latched a framing fault */
    BH_MODBUS_ERR_SESSION_FAULT = -14 /* TCP session is ambiguous and needs recovery */
} bh_modbus_status_t;

typedef enum {
    BH_MODBUS_MODE_RTU = 0,
    BH_MODBUS_MODE_TCP = 1
} bh_modbus_mode_t;

typedef struct {
    uint8_t fc;
    uint8_t data[BH_MODBUS_MAX_PDU_DATA];
    size_t data_len;
} bh_modbus_pdu_t;

typedef struct {
    uint16_t transaction_id;
    uint16_t protocol_id;
    uint16_t length;
    uint8_t unit_id;
} bh_modbus_tcp_header_t;

/* Caller-supplied static register storage (no dynamic allocation). */
typedef struct {
    uint8_t *coils;
    uint16_t coil_count;
    const uint8_t *discrete_inputs;
    uint16_t discrete_count;
    uint16_t *holding_regs;
    uint16_t holding_count;
    const uint16_t *input_regs;
    uint16_t input_count;
    bool read_only;
} bh_modbus_reg_map_t;

/* Transport-independent I/O and monotonic clock contract.
 * now_ns must be monotonic nanoseconds (never a spin-count loop).
 * The last two callbacks are optional extensions appended for backward
 * compatibility with existing four-field initializers:
 * - send_deadline: when set, used instead of send so a send is bounded by the
 *   same transaction deadline as recv. When NULL, send is called.
 * - session_invalidate: called after an ambiguous TCP failure (timeout, bad
 *   MBAP header, wrong transaction ID, unexpected extra data, disconnect).
 *   It must close/discard connection state so the next send starts a clean
 *   connection or fails closed. Without it the client latches
 *   BH_MODBUS_ERR_SESSION_FAULT until bh_modbus_client_reset_session(). */
typedef struct {
    int (*send)(void *ctx, const uint8_t *buf, size_t len);
    int (*recv)(void *ctx, uint8_t *buf, size_t max_len, size_t *out_len, uint64_t deadline_ns);
    uint64_t (*now_ns)(void *ctx);
    void *ctx;
    int (*send_deadline)(void *ctx, const uint8_t *buf, size_t len, uint64_t deadline_ns);
    void (*session_invalidate)(void *ctx);
} bh_modbus_transport_t;

/* Modbus RTU serial configuration and character timing.
 * Standard t1.5/t3.5 rules: for baud > 19200 bps the fixed values are 750 us
 * and 1750 us. Otherwise timing derives from the configured character size:
 * start(1) + data(8) + parity(0/1) + stop bits(1/2). */
typedef enum {
    BH_MODBUS_PARITY_NONE = 0,
    BH_MODBUS_PARITY_ODD = 1,
    BH_MODBUS_PARITY_EVEN = 2
} bh_modbus_rtu_parity_t;

typedef struct {
    uint32_t baud_rate;
    bh_modbus_rtu_parity_t parity;
    uint8_t stop_bits;
} bh_modbus_rtu_config_t;

typedef struct {
    uint64_t t15_ns;
    uint64_t t35_ns;
} bh_modbus_rtu_timing_t;

/* Bounded Modbus RTU stream assembler.
 * Frames are delimited by t3.5 silence. Inter-character gaps above t1.5 reject
 * the partial frame. Invalid CRC, truncated, oversized and timing-violating
 * frames are queued as error events, and the stream recovers for later frames.
 * Fixed storage only; no dynamic allocation. */
typedef struct {
    bh_modbus_status_t status; /* BH_MODBUS_OK or rejection reason */
    uint8_t unit_id;
    bh_modbus_pdu_t pdu;
} bh_modbus_rtu_event_t;

typedef struct {
    bh_modbus_rtu_config_t config;
    bh_modbus_rtu_timing_t timing;
    uint8_t buf[BH_MODBUS_RTU_MAX_ADU];
    size_t buf_len;
    uint64_t last_byte_ns;
    bool have_last_byte;
    bool discarding;
    uint64_t frames_emitted;
    uint64_t frames_rejected;
    uint64_t crc_errors;
    uint64_t length_errors;
    uint64_t timing_errors;
    uint64_t oversized_errors;
    uint64_t events_dropped;
    uint64_t clock_errors;
    bh_modbus_rtu_event_t events[BH_MODBUS_RTU_STREAM_EVENT_CAP];
    size_t event_head;
    size_t event_tail;
    size_t event_count;
} bh_modbus_rtu_stream_t;

/* Bounded Modbus TCP stream assembler.
 * Accepts arbitrary byte fragments and emits complete, validated TCP ADUs.
 * No dynamic allocation. On a framing fault the stream latches an error and
 * discards buffered bytes; call bh_modbus_tcp_stream_reset() to recover. */
typedef struct {
    uint8_t buf[BH_MODBUS_TCP_STREAM_BUF_CAP];
    size_t head; /* index of first unconsumed byte */
    size_t tail; /* index after last buffered byte */
    uint32_t frames_emitted;
    uint32_t frames_rejected;
    bh_modbus_status_t fault;
} bh_modbus_tcp_stream_t;

typedef struct {
    bh_modbus_mode_t mode;
    bh_modbus_transport_t transport;
    uint16_t next_tx_id;
    uint64_t timeout_ns;
    uint8_t last_exception_code;
    bh_modbus_tcp_stream_t tcp_stream;
    bh_modbus_rtu_stream_t rtu_stream;
    bh_modbus_rtu_config_t rtu_config;
    bool rtu_stream_enabled;
    uint32_t session_faults;
    bool session_faulted;
} bh_modbus_client_t;

/* Explicit byte-order helpers */
static inline uint16_t bh_modbus_get_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline void bh_modbus_put_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)((v >> 8) & 0xFFu);
    p[1] = (uint8_t)(v & 0xFFu);
}

static inline uint16_t bh_modbus_get_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline void bh_modbus_put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

/* Modbus RTU CRC-16 (polynomial 0xA001, init 0xFFFF, LSB-first). */
uint16_t bh_modbus_crc16(const uint8_t *data, size_t len);

/* RTU framing */
bh_modbus_status_t bh_modbus_rtu_encode(uint8_t unit_id,
                                        const bh_modbus_pdu_t *pdu,
                                        uint8_t *out_buf,
                                        size_t out_cap,
                                        size_t *out_len);

bh_modbus_status_t bh_modbus_rtu_decode(const uint8_t *buf,
                                        size_t len,
                                        uint8_t *out_unit_id,
                                        bh_modbus_pdu_t *out_pdu);

/* RTU character timing helpers and bounded stream assembly. */
bh_modbus_status_t bh_modbus_rtu_timing(const bh_modbus_rtu_config_t *config,
                                        bh_modbus_rtu_timing_t *out_timing);
bh_modbus_status_t bh_modbus_rtu_stream_init(bh_modbus_rtu_stream_t *stream,
                                             const bh_modbus_rtu_config_t *config);
bh_modbus_status_t bh_modbus_rtu_stream_reset(bh_modbus_rtu_stream_t *stream);
bh_modbus_status_t bh_modbus_rtu_stream_feed(bh_modbus_rtu_stream_t *stream,
                                             const uint8_t *data,
                                             size_t len,
                                             uint64_t now_ns);
bh_modbus_status_t bh_modbus_rtu_stream_advance(bh_modbus_rtu_stream_t *stream,
                                                uint64_t now_ns);
bh_modbus_status_t bh_modbus_rtu_stream_next(bh_modbus_rtu_stream_t *stream,
                                             uint8_t *out_unit_id,
                                             bh_modbus_pdu_t *out_pdu);

/* TCP MBAP framing */
bh_modbus_status_t bh_modbus_tcp_encode(uint16_t transaction_id,
                                        uint8_t unit_id,
                                        const bh_modbus_pdu_t *pdu,
                                        uint8_t *out_buf,
                                        size_t out_cap,
                                        size_t *out_len);

bh_modbus_status_t bh_modbus_tcp_decode(const uint8_t *buf,
                                        size_t len,
                                        bh_modbus_tcp_header_t *out_hdr,
                                        bh_modbus_pdu_t *out_pdu);

/* Bounded Modbus TCP stream assembly (transport independent, zero allocation).
 * Contract:
 * - init/reset clear buffered bytes, statistics and any latched fault.
 * - feed appends a fragment. It never consumes or discards bytes. If the
 *   fragment does not fit in the bounded buffer, it returns
 *   BH_MODBUS_ERR_BUFFER_TOO_SMALL and leaves the stream unchanged: drain
 *   complete frames first or feed a smaller fragment.
 * - next validates the MBAP header as early as possible. Returns BH_MODBUS_OK
 *   with one decoded frame and consumes it, or BH_MODBUS_NEED_MORE while an
 *   incomplete frame is buffered. A bad protocol ID or impossible/oversized
 *   declared length latches BH_MODBUS_ERR_STREAM_FAULT and discards buffered
 *   bytes; only reset recovers. */
bh_modbus_status_t bh_modbus_tcp_stream_init(bh_modbus_tcp_stream_t *stream);
bh_modbus_status_t bh_modbus_tcp_stream_reset(bh_modbus_tcp_stream_t *stream);
bh_modbus_status_t bh_modbus_tcp_stream_feed(bh_modbus_tcp_stream_t *stream,
                                             const uint8_t *data,
                                             size_t len);
bh_modbus_status_t bh_modbus_tcp_stream_next(bh_modbus_tcp_stream_t *stream,
                                             bh_modbus_tcp_header_t *out_hdr,
                                             bh_modbus_pdu_t *out_pdu);

/* Register-map server PDU handler (zero allocation, read-only enforcement). */
void bh_modbus_encode_exception(uint8_t fc, uint8_t ex_code, bh_modbus_pdu_t *out_resp);

bh_modbus_status_t bh_modbus_server_handle_pdu(bh_modbus_reg_map_t *map,
                                               const bh_modbus_pdu_t *req,
                                               bh_modbus_pdu_t *resp);

/* Simulated read-only industrial meter register map.
 * Existing register addresses 0..7 keep their meaning. Registers 8 and 9 are
 * explicit additions. Scaling: 1 LSB = 0.1 V (V_dV), 1 mA (I_mA), 1 W (P_W),
 * 0.01 power factor (PF_c), 0.01 Hz (Freq_cHz), 0.1 degC signed two's complement
 * (Temp_dC), 1 VA (S_VA). P_W and S_VA saturate at 0xFFFF and report flags in
 * input register 9. */
#define BH_MODBUS_METER_INPUT_COUNT      10u
#define BH_MODBUS_METER_REG_VOLTAGE_DV   0u
#define BH_MODBUS_METER_REG_CURRENT_MA   1u
#define BH_MODBUS_METER_REG_ACTIVE_W     2u
#define BH_MODBUS_METER_REG_PF_CENTI     3u
#define BH_MODBUS_METER_REG_FREQ_CHZ     4u
#define BH_MODBUS_METER_REG_TEMP_DC      5u
#define BH_MODBUS_METER_REG_STATUS       6u
#define BH_MODBUS_METER_REG_ENERGY_KWH   7u
#define BH_MODBUS_METER_REG_APPARENT_VA  8u
#define BH_MODBUS_METER_REG_CALC_FLAGS   9u

#define BH_MODBUS_METER_CALC_P_SATURATED  0x0001u
#define BH_MODBUS_METER_CALC_S_SATURATED  0x0002u
#define BH_MODBUS_METER_CALC_PF_CLAMPED   0x0004u

#define BH_MODBUS_METER_STATUS_MAINS_OK   0x0001u
#define BH_MODBUS_METER_STATUS_OVERTEMP   0x0002u
#define BH_MODBUS_METER_STATUS_ALARM      0x0004u

typedef struct {
    uint16_t input_regs[BH_MODBUS_METER_INPUT_COUNT];
    uint16_t holding_regs[4]; /* Rated V_dV, Rated I_mA, Poll ms, Unit mode */
    uint8_t discrete[1];      /* bit0: mains_ok, bit1: overtemp, bit2: alarm */
    uint8_t coils[1];
    bh_modbus_reg_map_t map;
} bh_modbus_meter_sim_t;

static inline uint16_t bh_modbus_encode_temp_dc(int16_t temp_dc) {
    if (temp_dc < 0) {
        return (uint16_t)(0x10000u - (uint32_t)(-(int32_t)temp_dc));
    }
    return (uint16_t)temp_dc;
}

static inline int16_t bh_modbus_decode_temp_dc(uint16_t raw) {
    if (raw <= 0x7FFFu) {
        return (int16_t)raw;
    }
    return (int16_t)(-(int32_t)(0x10000u - (uint32_t)raw));
}

void bh_modbus_meter_sim_init(bh_modbus_meter_sim_t *sim,
                              uint16_t voltage_dv,
                              uint16_t current_ma,
                              uint16_t freq_chz,
                              int16_t temp_dc);

void bh_modbus_meter_sim_init_ex(bh_modbus_meter_sim_t *sim,
                                 uint16_t voltage_dv,
                                 uint16_t current_ma,
                                 uint16_t freq_chz,
                                 int16_t temp_dc,
                                 uint16_t pf_centi);

/* Transport-independent client API */
bh_modbus_status_t bh_modbus_client_init(bh_modbus_client_t *client,
                                         bh_modbus_mode_t mode,
                                         const bh_modbus_transport_t *transport,
                                         uint64_t timeout_ns);

/* Extended initializer. For RTU mode, passing a non-NULL rtu_config enables
 * the bounded RTU stream path (partial reads, t1.5/t3.5 framing). Passing NULL
 * preserves the legacy complete-ADU-per-recv RTU behavior. TCP ignores it. */
bh_modbus_status_t bh_modbus_client_init_ex(bh_modbus_client_t *client,
                                            bh_modbus_mode_t mode,
                                            const bh_modbus_transport_t *transport,
                                            uint64_t timeout_ns,
                                            const bh_modbus_rtu_config_t *rtu_config);

/* Explicit recovery after a latched TCP session fault. Resets the stream,
 * clears session_faulted, and invokes transport.session_invalidate if set. */
bh_modbus_status_t bh_modbus_client_reset_session(bh_modbus_client_t *client);

bh_modbus_status_t bh_modbus_client_read_regs(bh_modbus_client_t *client,
                                              uint8_t unit_id,
                                              uint8_t fc,
                                              uint16_t start_addr,
                                              uint16_t quantity,
                                              uint16_t *out_regs);

bh_modbus_status_t bh_modbus_client_read_bits(bh_modbus_client_t *client,
                                              uint8_t unit_id,
                                              uint8_t fc,
                                              uint16_t start_addr,
                                              uint16_t quantity,
                                              uint8_t *out_bits,
                                              size_t out_bytes_cap);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_MODBUS_H */
