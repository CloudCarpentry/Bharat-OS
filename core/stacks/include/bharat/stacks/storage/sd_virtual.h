/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_STACKS_STORAGE_SD_VIRTUAL_H
#define BHARAT_STACKS_STORAGE_SD_VIRTUAL_H

/*
 * Deterministic virtual SD card for host verification.
 *
 * Simulates SDSC, SDHC and SDXC cards over an SPI-style transport. Storage is
 * sparse: only written sectors occupy memory, so multi-gigabyte capacities can
 * be simulated with a small fixed page table. No heap allocation is used.
 *
 * Fault injection is deterministic and keyed by command or data-block sequence
 * numbers. It covers initialization delays, CRC failures, unexpected command
 * responses, read errors, card removal during transfer and retry exhaustion.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bharat/stacks/storage/sd_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef BH_SD_VCARD_SPARSE_PAGES
#define BH_SD_VCARD_SPARSE_PAGES 64U
#endif

typedef enum {
    BH_SD_VCARD_SDSC = 0,
    BH_SD_VCARD_SDHC = 1,
    BH_SD_VCARD_SDXC = 2
} bh_sd_vcard_type_t;

typedef struct {
    uint32_t crc_at_cmd;                    /* 1-based command that gets a CRC error */
    uint32_t persistent_crc_from_cmd;       /* CRC error on every command from here */
    uint32_t unexpected_at_cmd;             /* malformed response at this command */
    uint32_t illegal_at_cmd;                /* illegal-command response at this command */
    uint32_t no_response_at_cmd;            /* no response at this command */
    uint32_t persistent_no_response_from_cmd; /* no response from this command onward */
    uint32_t data_crc_at_block;             /* 1-based data block with bad CRC16 */
    uint32_t persistent_data_crc_from_block; /* bad CRC16 from this data block onward */
    uint32_t data_error_token_at_block;     /* error token instead of data */
    uint32_t persistent_error_token_from_block;
    uint32_t remove_during_read_at_block;   /* detach while delivering this data block */
    uint64_t remove_after_command;          /* card absent after this many commands */
    uint32_t write_crc_at_block;
    uint32_t persistent_write_crc_from_block;
    uint32_t write_error_at_block;
    uint32_t persistent_write_error_from_block;
    uint32_t remove_during_write_at_block;
    uint32_t write_protect_at_cmd;
} bh_sd_vcard_faults_t;

typedef struct {
    bh_sd_vcard_type_t type;
    uint64_t capacity_bytes; /* 0 selects a deterministic default capacity */
    uint32_t ocr_voltage_window;
    uint32_t init_poll_delay; /* ACMD41 busy responses before the ready response */
    uint64_t init_delay_ns;   /* extra minimum wait from the first ACMD41 */
    uint32_t cid_serial;
    bool provide_cmd8;
    bool cmd18_supported;
    bool cmd16_supported;
    bool cmd24_supported;
    bool cmd25_supported;
    bool write_protected;
    bool read_only;
    uint64_t busy_duration_ns;
    uint64_t write_busy_ns;
    uint64_t busy_ns;
    uint64_t busy_time_ns;
    uint64_t io_timeout_ns;

    bool use_custom_cid;
    uint8_t cid[16];
    bool use_custom_csd;
    uint8_t csd[16];
    bool use_custom_scr;
    uint8_t scr[8];

    bh_sd_clock_t clock;
    bh_sd_vcard_faults_t faults;
} bh_sd_vcard_config_t;

typedef struct {
    uint64_t lba;
    bool used;
    uint8_t data[BH_SD_BLOCK_SIZE];
} bh_sd_vcard_page_t;

typedef struct {
    bh_sd_vcard_config_t config;

    uint64_t capacity_bytes;
    uint64_t capacity_blocks;
    uint32_t block_size;
    bool block_addressed;
    uint8_t cid[16];
    uint8_t csd[16];
    uint8_t scr[8];
    uint32_t ocr_voltage_window;

    /* Card protocol state. */
    bool idle;
    bool initialized;
    bool app_pending;
    bool removed;
    bool cmd8_seen;
    bool hcs_seen;
    bool first_acmd41_seen;
    uint64_t first_acmd41_ns;
    uint32_t acmd41_polls;
    uint32_t block_len;
    uint16_t rca;

    /* Telemetry. */
    uint64_t cmd_count;
    uint64_t data_block_count;
    uint32_t cmd16_calls;
    uint32_t cmd18_calls;
    uint32_t cmd24_calls;
    uint32_t cmd25_calls;
    uint64_t blocks_served;
    uint64_t bytes_served;
    uint64_t blocks_written;
    uint64_t bytes_written;

    /* Pending data transfer. */
    uint8_t pending_kind; /* 0 none, 1 block, 2 SCR */
    bool pending_multi;
    uint64_t pending_lba;
    uint32_t pending_len;
    uint64_t busy_until_ns;
    uint64_t write_data_block_count;

    /* Sparse storage. */
    uint32_t page_count;
    bh_sd_vcard_page_t pages[BH_SD_VCARD_SPARSE_PAGES];
} bh_sd_vcard_t;

void bh_sd_vcard_config_default(bh_sd_vcard_config_t *cfg);

bh_sd_status_t bh_sd_vcard_init(bh_sd_vcard_t *card,
                                const bh_sd_vcard_config_t *cfg);

void bh_sd_vcard_transport_init(bh_sd_vcard_t *card,
                                bh_sd_transport_ops_t *out_ops);

void bh_sd_vcard_remove(bh_sd_vcard_t *card);
void bh_sd_vcard_reinsert(bh_sd_vcard_t *card);

/* Host-side sparse storage provisioning. */
bool bh_sd_vcard_write_sector(bh_sd_vcard_t *card,
                              uint64_t lba,
                              const uint8_t data[BH_SD_BLOCK_SIZE]);
bool bh_sd_vcard_read_sector(const bh_sd_vcard_t *card,
                             uint64_t lba,
                             uint8_t data[BH_SD_BLOCK_SIZE]);
uint32_t bh_sd_vcard_sparse_pages_used(const bh_sd_vcard_t *card);
uint32_t bh_sd_vcard_memory_bytes(void);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_STORAGE_SD_VIRTUAL_H */
