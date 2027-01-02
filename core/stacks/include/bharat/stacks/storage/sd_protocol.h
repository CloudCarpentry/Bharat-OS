/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_STACKS_STORAGE_SD_PROTOCOL_H
#define BHARAT_STACKS_STORAGE_SD_PROTOCOL_H

/*
 * Portable SD card protocol foundation.
 *
 * This module owns pure protocol logic only: command framing, response
 * decoding, OCR/CID/CSD/SCR parsing, the bounded initialization state machine
 * and checked block read command sequencing. It performs no register access,
 * GPIO control, DMA or interrupt handling. All bus activity goes through the
 * injected transport callbacks and all waiting uses the injected monotonic
 * clock.
 *
 * The mandatory simulated transport mode is SPI. Native SD-mode command and
 * response semantics are kept separate in dedicated parsers and init states.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Build-time feature selection (default: enabled). */
#ifndef BH_STORAGE_ENABLE_SD
#define BH_STORAGE_ENABLE_SD 1
#endif

/* Configurable resource limits. */
#ifndef BH_SD_MAX_RETRIES
#define BH_SD_MAX_RETRIES 2U
#endif
#ifndef BH_SD_MAX_ACMD41_POLLS
#define BH_SD_MAX_ACMD41_POLLS 256U
#endif
#ifndef BH_SD_MAX_INIT_COMMANDS
#define BH_SD_MAX_INIT_COMMANDS 1024U
#endif
#ifndef BH_SD_DEFAULT_TIMEOUT_NS
#define BH_SD_DEFAULT_TIMEOUT_NS 1000000000ULL
#endif

#define BH_SD_BLOCK_SIZE 512U
#define BH_SD_MIN_BLOCK_SIZE 512U
#define BH_SD_MAX_BLOCK_SIZE 2048U

/* 2 TiB is the largest capacity SDXC can address with a 32-bit block LBA. */
#define BH_SD_MAX_CAPACITY_BYTES ((uint64_t)2ULL * 1024ULL * 1024ULL * 1024ULL * 1024ULL)
#define BH_SD_SDHC_MAX_BYTES ((uint64_t)32ULL * 1024ULL * 1024ULL * 1024ULL)

/* Standard SD voltage window bits 23:15 cover 2.7 V .. 3.6 V. */
#define BH_SD_VOLTAGE_WINDOW_ALL 0x00FF8000U
#define BH_SD_VOLTAGE_WINDOW_2V7_2V8 0x00008000U
#define BH_SD_VOLTAGE_WINDOW_3V2_3V3 0x00200000U

typedef enum {
    BH_SD_OK = 0,
    BH_SD_IN_PROGRESS = 1,
    BH_SD_ERR_INVALID_ARGUMENT = -1,
    BH_SD_ERR_DETACHED = -2,
    BH_SD_ERR_TIMEOUT = -3,
    BH_SD_ERR_CRC = -4,
    BH_SD_ERR_UNEXPECTED_RESPONSE = -5,
    BH_SD_ERR_ILLEGAL_COMMAND = -6,
    BH_SD_ERR_UNSUPPORTED = -7,
    BH_SD_ERR_IO = -8,
    BH_SD_ERR_OUT_OF_RANGE = -9,
    BH_SD_ERR_OVERFLOW = -10,
    BH_SD_ERR_BAD_METADATA = -11,
    BH_SD_ERR_READ_ONLY = -12,
    BH_SD_ERR_VOLTAGE = -13,
    BH_SD_ERR_RETRY_EXHAUSTED = -14,
    BH_SD_ERR_NOT_INITIALIZED = -15,
    BH_SD_ERR_DISABLED = -16,
    BH_SD_ERR_CARD_ERROR = -17
} bh_sd_status_t;

/* SD command indices used by the read-only initialization/read subset. */
typedef enum {
    BH_SD_CMD_GO_IDLE_STATE = 0,
    BH_SD_CMD_ALL_SEND_CID = 2,
    BH_SD_CMD_SEND_RELATIVE_ADDR = 3,
    BH_SD_CMD_SELECT_CARD = 7,
    BH_SD_CMD_SEND_IF_COND = 8,
    BH_SD_CMD_SEND_CSD = 9,
    BH_SD_CMD_SEND_CID = 10,
    BH_SD_CMD_STOP_TRANSMISSION = 12,
    BH_SD_CMD_SEND_STATUS = 13,
    BH_SD_CMD_SET_BLOCKLEN = 16,
    BH_SD_CMD_READ_SINGLE_BLOCK = 17,
    BH_SD_CMD_READ_MULTIPLE_BLOCK = 18,
    BH_SD_CMD_WRITE_SINGLE_BLOCK = 24,
    BH_SD_CMD_WRITE_MULTIPLE_BLOCK = 25,
    BH_SD_CMD_SEND_SCR = 51,
    BH_SD_CMD_APP_CMD = 55,
    BH_SD_CMD_READ_OCR = 58,
    BH_SD_CMD_ACMD41_SD_SEND_OP_COND = 41,
    BH_SD_CMD_ACMD51_SEND_SCR = 51
} bh_sd_cmd_index_t;

/* Convenience aliases. */
#define BH_SD_CMD_WRITE_BLOCK BH_SD_CMD_WRITE_SINGLE_BLOCK

typedef enum {
    BH_SD_MODE_SPI = 0,
    BH_SD_MODE_NATIVE = 1
} bh_sd_mode_t;

typedef enum {
    BH_SD_RTYPE_NONE = 0,
    BH_SD_RTYPE_R1,
    BH_SD_RTYPE_R1B,
    BH_SD_RTYPE_R2,
    BH_SD_RTYPE_R3,
    BH_SD_RTYPE_R6,
    BH_SD_RTYPE_R7
} bh_sd_rtype_t;

/* Decoded R1 card status. SPI and native bit layouts are decoded separately. */
typedef struct {
    uint32_t raw;
    bool idle;
    bool erase_reset;
    bool illegal_command;
    bool com_crc_error;
    bool erase_seq_error;
    bool address_error;
    bool parameter_error;
    bool out_of_range;
    bool write_protect;
    bool card_locked;
    bool ready_for_data;
    bool app_cmd;
    uint8_t state; /* native current state bits 12:9 */
    bool error;
} bh_sd_r1_t;

typedef struct {
    bh_sd_mode_t mode;
    bh_sd_rtype_t rtype;
    bh_sd_r1_t r1;
    bool has_payload;
    uint8_t payload[16]; /* R2: 16 bytes; R3/R6/R7: 4 bytes in payload[0..3] */
} bh_sd_response_t;

/*
 * Transport callback contract.
 *
 * command(): sends a 6-byte command frame (index + argument + CRC7/end bit)
 * and returns the raw response bytes for the active mode and rtype. A zero
 * length response means the card did not answer. The transport must not
 * interpret response fields.
 *
 * read_data(): reads one data block after a successful read command or ACMD51.
 * token_ok is false when the card returned an error token instead of 0xFE.
 * crc16 is the received little-endian CRC16 over data.
 *
 * card_present(): returns false when the card was removed.
 */
typedef struct {
    void *ctx;
    bh_sd_status_t (*command)(void *ctx,
                              const uint8_t frame[6],
                              uint8_t cmd_index,
                              bh_sd_rtype_t rtype,
                              uint8_t *response,
                              size_t response_cap,
                              size_t *response_len);
    bh_sd_status_t (*read_data)(void *ctx,
                                uint8_t *data,
                                size_t data_len,
                                bool *token_ok,
                                uint16_t *crc16);
    bh_sd_status_t (*write_data)(void *ctx,
                                 const uint8_t *data,
                                 size_t data_len,
                                 uint16_t crc16,
                                 uint8_t *response_token);
    bool (*card_present)(void *ctx);
} bh_sd_transport_ops_t;

/* Injected monotonic clock. */
typedef struct {
    uint64_t (*now_ns)(void *ctx);
    void *ctx;
} bh_sd_clock_t;

/* ---- Command framing and CRC helpers ---- */

uint8_t bh_sd_crc7(const uint8_t *data, size_t len);
uint16_t bh_sd_crc16(const uint8_t *data, size_t len);
bool bh_sd_crc16_check(const uint8_t *data, size_t len, uint16_t received);
void bh_sd_command_encode(uint8_t index, uint32_t arg, uint8_t frame[6]);

/* ---- Response parsing (SPI and native layouts are separate) ---- */

bh_sd_status_t bh_sd_parse_spi_r1(uint8_t raw, bh_sd_r1_t *out);
bh_sd_status_t bh_sd_parse_native_r1(uint32_t raw, bh_sd_r1_t *out);
bh_sd_status_t bh_sd_parse_spi_response(uint8_t cmd_index,
                                        bh_sd_rtype_t rtype,
                                        const uint8_t *raw,
                                        size_t len,
                                        bh_sd_response_t *out);
bh_sd_status_t bh_sd_parse_native_response(uint8_t cmd_index,
                                           bh_sd_rtype_t rtype,
                                           const uint8_t *raw,
                                           size_t len,
                                           bh_sd_response_t *out);
bh_sd_status_t bh_sd_parse_response(bh_sd_mode_t mode,
                                    uint8_t cmd_index,
                                    bh_sd_rtype_t rtype,
                                    const uint8_t *raw,
                                    size_t len,
                                    bh_sd_response_t *out);

/* ---- Metadata parsers ---- */

typedef struct {
    uint32_t raw;
    bool busy;
    bool power_up_status;
    bool ccs;
    bool s18a;
    uint32_t voltage_window;
} bh_sd_ocr_t;

bh_sd_status_t bh_sd_parse_ocr(uint32_t raw, bh_sd_ocr_t *out);
bool bh_sd_ocr_voltage_supported(uint32_t raw, uint32_t host_window);

typedef struct {
    uint8_t raw[16];
    uint8_t manufacturer_id;
    uint16_t oem_id;
    char product_name[6];
    uint8_t product_revision;
    uint32_t serial_number;
    uint16_t manufacturing_year;
    uint8_t manufacturing_month;
    uint8_t crc7;
} bh_sd_cid_t;

bh_sd_status_t bh_sd_parse_cid(const uint8_t raw[16], bh_sd_cid_t *out);

typedef struct {
    uint8_t raw[16];
    uint8_t structure;
    uint8_t taac;
    uint8_t nsac;
    uint8_t tran_speed;
    uint16_t ccc;
    uint8_t read_bl_len;
    bool read_bl_partial;
    bool read_bl_misalign;
    bool write_bl_misalign;
    bool dsr_implemented;
    uint32_t c_size;
    uint32_t c_size_mult;
    bool erase_blk_en;
    uint32_t sector_size;
    uint8_t wp_grp_size;
    bool wp_grp_enable;
    uint8_t r2w_factor;
    uint8_t write_bl_len;
    bool write_bl_partial;
    bool permanent_write_protect;
    bool temporary_write_protect;
    uint8_t file_format;
    uint8_t crc7;

    /* Derived, checked values. */
    uint32_t block_size;
    uint64_t capacity_bytes;
    uint64_t capacity_blocks; /* in 512-byte logical blocks */
    bool byte_addressed;
    bool block_addressed;
    bool supports_read;
    bool supports_write;
    bool supports_erase;
    bool supports_app_cmd;
    bool supports_multi_block_read;
    bool supports_read_partial;
} bh_sd_csd_t;

bh_sd_status_t bh_sd_parse_csd(const uint8_t raw[16], bh_sd_csd_t *out);

typedef struct {
    uint8_t raw[8];
    uint8_t scr_structure;
    uint8_t sd_spec;
    uint8_t sd_security;
    uint8_t bus_width;
    bool wide_bus;
    bool spec3;
    bool data_stat_after_erase;
} bh_sd_scr_t;

bh_sd_status_t bh_sd_parse_scr(const uint8_t raw[8], bh_sd_scr_t *out);

/* ---- Initialization state machine ---- */

typedef enum {
    BH_SD_STATE_UNINITIALIZED = 0,
    BH_SD_STATE_RESET,
    BH_SD_STATE_IF_COND,
    BH_SD_STATE_ACMD41,
    BH_SD_STATE_READ_OCR,
    BH_SD_STATE_NATIVE_CID,
    BH_SD_STATE_NATIVE_RCA,
    BH_SD_STATE_NATIVE_SELECT,
    BH_SD_STATE_READ_CSD,
    BH_SD_STATE_READ_CID,
    BH_SD_STATE_SET_BLOCKLEN,
    BH_SD_STATE_CHECK_STATUS,
    BH_SD_STATE_READY,
    BH_SD_STATE_FAILED
} bh_sd_init_state_t;

typedef struct {
    bh_sd_mode_t mode;
    uint32_t host_voltage_window;
    uint32_t max_retries;
    uint32_t max_acmd41_polls;
    uint32_t max_init_commands;
    uint64_t init_timeout_ns;
    uint64_t io_timeout_ns;
    bool verify_crc;
    bool enable_cmd18;
    bool enable_cmd25;
} bh_sd_config_t;

void bh_sd_config_default(bh_sd_config_t *cfg);

typedef struct {
    bh_sd_transport_ops_t transport;
    bh_sd_clock_t clock;
    bh_sd_config_t config;
    bh_sd_mode_t mode;
    bh_sd_init_state_t state;
    bh_sd_status_t last_error;

    bool detached;
    bool ready;
    bool cmd8_ok;
    bool block_addressed;
    bool is_sdhc;
    bool is_sdxc;
    bool write_protected;
    bool temporary_write_protect;

    uint32_t init_commands;
    uint32_t acmd41_polls;
    uint32_t retry_events;
    uint64_t init_start_ns;

    uint32_t block_size;
    uint64_t capacity_bytes;
    uint64_t capacity_blocks;
    uint16_t rca;

    bh_sd_ocr_t ocr;
    bh_sd_cid_t cid;
    bh_sd_csd_t csd;
} bh_sd_card_t;

/* Bind transport, clock and configuration. The card starts in RESET state. */
bh_sd_status_t bh_sd_card_init(bh_sd_card_t *card,
                               const bh_sd_transport_ops_t *transport,
                               const bh_sd_clock_t *clock,
                               const bh_sd_config_t *config);

/* Advance the bounded initialization state machine by one step. Returns
 * BH_SD_IN_PROGRESS until the card is ready or an error is reached. */
bh_sd_status_t bh_sd_init_step(bh_sd_card_t *card);

/* Run the bounded state machine to completion. Uses injected monotonic time
 * and the configured command/attempt limits. */
bh_sd_status_t bh_sd_init(bh_sd_card_t *card);

/* Mark the card as detached. All further operations fail closed. */
void bh_sd_card_mark_detached(bh_sd_card_t *card);

bool bh_sd_card_is_ready(const bh_sd_card_t *card);

/* Read card status with CMD13. */
bh_sd_status_t bh_sd_card_status(bh_sd_card_t *card, bh_sd_r1_t *out_status);

/* Read SCR with CMD55 + ACMD51. */
bh_sd_status_t bh_sd_card_read_scr(bh_sd_card_t *card, bh_sd_scr_t *out_scr);

/* Checked block reads. The card must be READY and the range must fit. */
bh_sd_status_t bh_sd_read_blocks(bh_sd_card_t *card,
                                 uint64_t lba,
                                 uint32_t count,
                                 void *buf);
bh_sd_status_t bh_sd_read_block(bh_sd_card_t *card, uint64_t lba, void *buf);

/* Checked block writes. The card must be READY, writable and the range must
 * fit. Multi-block writes use CMD25 when enabled and supported. */
bh_sd_status_t bh_sd_write_blocks(bh_sd_card_t *card,
                                  uint64_t lba,
                                  uint32_t count,
                                  const void *buf);
bh_sd_status_t bh_sd_write_block(bh_sd_card_t *card, uint64_t lba, const void *buf);

/* Overflow-safe address translation for CMD17/CMD18. */
bh_sd_status_t bh_sd_translate_block_address(const bh_sd_card_t *card,
                                             uint64_t lba,
                                             uint32_t *out_arg);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_STORAGE_SD_PROTOCOL_H */
