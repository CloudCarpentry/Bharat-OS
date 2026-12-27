#ifndef BHARAT_STACKS_SCPI_H
#define BHARAT_STACKS_SCPI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bounded buffer and queue limits (zero dynamic allocation). */
#define BH_SCPI_MAX_CMD_LEN      128u
#define BH_SCPI_MAX_RESP_LEN     128u
#define BH_SCPI_MAX_ERR_QUEUE    16u
#define BH_SCPI_MAX_ERR_MSG      48u
#define BH_SCPI_MAX_SAMPLES      64u

/* Standard SCPI / IEEE 488.2 error codes */
#define BH_SCPI_ERR_NONE               0
#define BH_SCPI_ERR_COMMAND            (-100)
#define BH_SCPI_ERR_INVALID_CHAR       (-101)
#define BH_SCPI_ERR_SYNTAX             (-102)
#define BH_SCPI_ERR_UNDEFINED_HEADER   (-113)
#define BH_SCPI_ERR_DATA_OUT_OF_RANGE  (-222)
#define BH_SCPI_ERR_ILLEGAL_PARAM      (-224)
#define BH_SCPI_ERR_HARDWARE           (-240)
#define BH_SCPI_ERR_QUEUE_OVERFLOW     (-350)

/* Standard Event Status Register (ESR) bits */
#define BH_SCPI_ESR_OPC  (1u << 0)
#define BH_SCPI_ESR_QYE  (1u << 2)
#define BH_SCPI_ESR_DDE  (1u << 3)
#define BH_SCPI_ESR_EXE  (1u << 4)
#define BH_SCPI_ESR_CME  (1u << 5)

/* Measurement channels recorded by the virtual instrument */
typedef enum {
    BH_SCPI_CH_VOLTAGE_MV = 1,
    BH_SCPI_CH_CURRENT_MA = 2,
    BH_SCPI_CH_POWER_MW   = 3,
    BH_SCPI_CH_TEMP_DC    = 4
} bh_scpi_channel_t;

typedef struct {
    int32_t code;
    char msg[BH_SCPI_MAX_ERR_MSG];
} bh_scpi_error_t;

typedef struct {
    uint64_t timestamp_ns;
    int32_t value;
    uint32_t channel;
} bh_scpi_sample_t;

/* Transport-independent virtual instrument state (PSU / DMM simulation).
 * Uses fixed-point integers (mV, mA, mW, deci-Celsius) so it runs cleanly
 * in freestanding 32-bit and 64-bit targets without floating-point libc. */
typedef struct {
    const char *idn;
    uint32_t esr;
    uint64_t (*now_ns)(void *ctx);
    void *clock_ctx;

    /* Error FIFO queue */
    bh_scpi_error_t err_queue[BH_SCPI_MAX_ERR_QUEUE];
    size_t err_head;
    size_t err_tail;
    size_t err_count;

    /* Simulated instrument setpoints & state */
    int32_t target_voltage_mv;
    int32_t target_current_ma;
    int32_t load_resistance_ohm;
    int32_t ambient_temp_dc;
    bool output_enabled;

    /* Bounded measurement data recording ring buffer */
    bh_scpi_sample_t samples[BH_SCPI_MAX_SAMPLES];
    size_t sample_head;
    size_t sample_count;
} bh_scpi_instr_t;

/* Initialize a virtual instrument with caller-provided IDN string and clock. */
void bh_scpi_instr_init(bh_scpi_instr_t *instr,
                        const char *idn,
                        uint64_t (*now_ns)(void *ctx),
                        void *clock_ctx);

/* Reset instrument settings and clear transient measurements (*RST). */
void bh_scpi_instr_reset(bh_scpi_instr_t *instr);

/* Clear ESR and error queue (*CLS). */
void bh_scpi_instr_clear_status(bh_scpi_instr_t *instr);

/* Error queue helpers */
void bh_scpi_push_error(bh_scpi_instr_t *instr, int32_t code, const char *msg);
bool bh_scpi_pop_error(bh_scpi_instr_t *instr, bh_scpi_error_t *out_err);

/* Case-insensitive SCPI mnemonic matcher (accepts short or long form). */
bool bh_scpi_match_mnemonic(const char *token,
                            size_t token_len,
                            const char *short_form,
                            const char *long_form);

/* Record a measurement sample into the bounded ring buffer. */
void bh_scpi_record_sample(bh_scpi_instr_t *instr,
                           bh_scpi_channel_t channel,
                           int32_t value);

/* Retrieve sample by chronological index (0 = oldest retained sample). */
bool bh_scpi_get_sample(const bh_scpi_instr_t *instr,
                        size_t index,
                        bh_scpi_sample_t *out_sample);

/* Process one NUL-terminated SCPI command line (supports ';' compound commands).
 * Writes any query response(s) separated by ';' into out_resp.
 * Returns number of bytes written to out_resp (>= 0), or -1 on invalid args. */
int bh_scpi_process_line(bh_scpi_instr_t *instr,
                         const char *line,
                         char *out_resp,
                         size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_SCPI_H */
