// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_MSC_SCSI_H
#define BHARAT_DRIVER_USB_MSC_SCSI_H

/*
 * Bounded SCSI transparent command set foundation (WP3).
 *
 * Supported command subset:
 *   INQUIRY, TEST UNIT READY, REQUEST SENSE, READ CAPACITY(10),
 *   READ CAPACITY(16), READ(10), READ(16), MODE SENSE(6/10),
 *   SYNCHRONIZE CACHE(10), and optional WRITE(10)/WRITE(16).
 *
 * Host helpers build CDBs, run them through the production BOT engine, and
 * parse responses. The target executor is the device-side reference used by
 * the deterministic virtual backend, so tests exercise production logic on
 * both sides of the wire.
 *
 * All multibyte CDB and response fields use explicit big-endian byte access.
 * No packed structure cast is used.
 */

#include "usb_msc_bot.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Supported SCSI opcodes. */
#define BH_USB_MSC_SCSI_OP_TEST_UNIT_READY 0x00u
#define BH_USB_MSC_SCSI_OP_REQUEST_SENSE 0x03u
#define BH_USB_MSC_SCSI_OP_INQUIRY 0x12u
#define BH_USB_MSC_SCSI_OP_MODE_SENSE6 0x1Au
#define BH_USB_MSC_SCSI_OP_READ_CAPACITY10 0x25u
#define BH_USB_MSC_SCSI_OP_READ10 0x28u
#define BH_USB_MSC_SCSI_OP_WRITE10 0x2Au
#define BH_USB_MSC_SCSI_OP_SYNCHRONIZE_CACHE10 0x35u
#define BH_USB_MSC_SCSI_OP_MODE_SENSE10 0x5Au
#define BH_USB_MSC_SCSI_OP_READ16 0x88u
#define BH_USB_MSC_SCSI_OP_WRITE16 0x8Au
#define BH_USB_MSC_SCSI_OP_READ_CAPACITY16 0x9Eu
#define BH_USB_MSC_SCSI_SERVICE_ACTION_READ_CAPACITY16 0x10u

/* Fixed response sizes. */
#define BH_USB_MSC_SCSI_INQUIRY_SIZE 36u
#define BH_USB_MSC_SCSI_REQUEST_SENSE_SIZE 18u
#define BH_USB_MSC_SCSI_READ_CAPACITY10_SIZE 8u
#define BH_USB_MSC_SCSI_READ_CAPACITY16_SIZE 32u
#define BH_USB_MSC_SCSI_MODE_SENSE6_SIZE 12u
#define BH_USB_MSC_SCSI_MODE_SENSE10_SIZE 16u

/* Sense keys (SPC). */
#define BH_USB_MSC_SCSI_SENSE_NO_SENSE 0x00u
#define BH_USB_MSC_SCSI_SENSE_NOT_READY 0x02u
#define BH_USB_MSC_SCSI_SENSE_MEDIUM_ERROR 0x03u
#define BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST 0x05u
#define BH_USB_MSC_SCSI_SENSE_UNIT_ATTENTION 0x06u
#define BH_USB_MSC_SCSI_SENSE_DATA_PROTECT 0x07u

typedef struct {
    uint8_t device_type;
    bool removable;
    char vendor[9];
    char product[17];
    char revision[5];
} bh_usb_msc_scsi_inquiry_t;

typedef struct {
    bool valid;
    bool deferred;
    uint8_t sense_key;
    uint8_t asc;
    uint8_t ascq;
} bh_usb_msc_scsi_sense_t;

typedef struct {
    uint64_t block_count;
    uint32_t block_length;
    uint64_t capacity_bytes;
} bh_usb_msc_scsi_capacity_t;

typedef struct {
    bool write_protected;
    bool block_descriptor_valid;
    uint32_t block_length;
    uint32_t block_count;
} bh_usb_msc_scsi_media_info_t;

/* CDB builders write up to 16 bytes; unused bytes are zeroed. */
bh_usb_msc_status_t bh_usb_msc_scsi_build_inquiry(bool evpd, uint8_t page,
                                                  uint16_t alloc_len,
                                                  uint8_t out[16]);
bh_usb_msc_status_t bh_usb_msc_scsi_build_test_unit_ready(uint8_t out[16]);
bh_usb_msc_status_t bh_usb_msc_scsi_build_request_sense(bool desc,
                                                        uint8_t alloc_len,
                                                        uint8_t out[16]);
bh_usb_msc_status_t bh_usb_msc_scsi_build_read_capacity10(uint8_t out[16]);
bh_usb_msc_status_t bh_usb_msc_scsi_build_read_capacity16(uint32_t alloc_len,
                                                          uint8_t out[16]);
bh_usb_msc_status_t bh_usb_msc_scsi_build_read10(uint32_t lba, uint16_t blocks,
                                                 uint8_t out[16]);
bh_usb_msc_status_t bh_usb_msc_scsi_build_read16(uint64_t lba, uint32_t blocks,
                                                 uint8_t out[16]);
bh_usb_msc_status_t bh_usb_msc_scsi_build_write10(uint32_t lba, uint16_t blocks,
                                                  uint8_t out[16]);
bh_usb_msc_status_t bh_usb_msc_scsi_build_write16(uint64_t lba, uint32_t blocks,
                                                  uint8_t out[16]);
bh_usb_msc_status_t bh_usb_msc_scsi_build_mode_sense6(uint8_t page, uint8_t alloc_len,
                                                      uint8_t out[16]);
bh_usb_msc_status_t bh_usb_msc_scsi_build_mode_sense10(uint8_t page, uint16_t alloc_len,
                                                       uint8_t out[16]);
bh_usb_msc_status_t bh_usb_msc_scsi_build_synchronize_cache10(uint32_t lba,
                                                              uint16_t blocks,
                                                              uint8_t out[16]);

/* Response parsers. */
bh_usb_msc_status_t bh_usb_msc_scsi_parse_inquiry(const uint8_t *buf, size_t len,
                                                  bh_usb_msc_scsi_inquiry_t *out);
bh_usb_msc_status_t bh_usb_msc_scsi_parse_sense(const uint8_t *buf, size_t len,
                                                bh_usb_msc_scsi_sense_t *out);
bh_usb_msc_status_t bh_usb_msc_scsi_parse_read_capacity10(const uint8_t *buf, size_t len,
                                                          bh_usb_msc_scsi_capacity_t *out);
bh_usb_msc_status_t bh_usb_msc_scsi_parse_read_capacity16(const uint8_t *buf, size_t len,
                                                          bh_usb_msc_scsi_capacity_t *out);
bh_usb_msc_status_t bh_usb_msc_scsi_parse_mode_sense6(const uint8_t *buf, size_t len,
                                                      bh_usb_msc_scsi_media_info_t *out);
bh_usb_msc_status_t bh_usb_msc_scsi_parse_mode_sense10(const uint8_t *buf, size_t len,
                                                       bh_usb_msc_scsi_media_info_t *out);

/* Validate a logical block size accepted by the foundation (512..4096 power of two). */
bool bh_usb_msc_scsi_block_size_valid(uint32_t block_size);

/*
 * Host command helpers. They return STATUS_IN_PROGRESS if the BOT transport
 * completes asynchronously; in that case the caller drives BOT completion and
 * the response is not parsed by these helpers.
 */
bh_usb_msc_status_t bh_usb_msc_scsi_inquiry(bh_usb_msc_bot_t *bot, uint8_t lun,
                                            bh_usb_msc_scsi_inquiry_t *out);
bh_usb_msc_status_t bh_usb_msc_scsi_test_unit_ready(bh_usb_msc_bot_t *bot, uint8_t lun);
bh_usb_msc_status_t bh_usb_msc_scsi_request_sense(bh_usb_msc_bot_t *bot, uint8_t lun,
                                                  bh_usb_msc_scsi_sense_t *out);
bh_usb_msc_status_t bh_usb_msc_scsi_read_capacity10(bh_usb_msc_bot_t *bot, uint8_t lun,
                                                    bh_usb_msc_scsi_capacity_t *out);
bh_usb_msc_status_t bh_usb_msc_scsi_read_capacity16(bh_usb_msc_bot_t *bot, uint8_t lun,
                                                    bh_usb_msc_scsi_capacity_t *out);
bh_usb_msc_status_t bh_usb_msc_scsi_read_capacity(bh_usb_msc_bot_t *bot, uint8_t lun,
                                                  bh_usb_msc_scsi_capacity_t *out);
bh_usb_msc_status_t bh_usb_msc_scsi_read_blocks(bh_usb_msc_bot_t *bot, uint8_t lun,
                                                uint64_t lba, uint32_t blocks,
                                                uint32_t block_size, uint8_t *buf,
                                                size_t len);
bh_usb_msc_status_t bh_usb_msc_scsi_write_blocks(bh_usb_msc_bot_t *bot, uint8_t lun,
                                                 uint64_t lba, uint32_t blocks,
                                                 uint32_t block_size, const uint8_t *buf,
                                                 size_t len);
bh_usb_msc_status_t bh_usb_msc_scsi_mode_sense(bh_usb_msc_bot_t *bot, uint8_t lun,
                                               bh_usb_msc_scsi_media_info_t *out);
bh_usb_msc_status_t bh_usb_msc_scsi_synchronize_cache(bh_usb_msc_bot_t *bot, uint8_t lun,
                                                      uint64_t lba, uint32_t blocks);

/* Device-side target reference (used by the virtual backend and tests). */
typedef struct {
    void *ctx;
    bh_usb_msc_status_t (*read_blocks)(void *ctx, uint64_t lba, uint32_t blocks,
                                       uint8_t *buf, size_t len);
    bh_usb_msc_status_t (*write_blocks)(void *ctx, uint64_t lba, uint32_t blocks,
                                        const uint8_t *buf, size_t len);
    bh_usb_msc_status_t (*synchronize_cache)(void *ctx);
} bh_usb_msc_scsi_target_ops_t;

typedef struct {
    bh_usb_msc_scsi_target_ops_t ops;
    uint8_t max_lun;
    uint8_t device_type; /* 0x00 direct-access block device, 0x05 CD-ROM */
    bool removable;
    uint32_t block_size;
    uint64_t block_count;
    bool medium_present;
    bool write_protected;
    bool not_ready;
    bool unit_attention;
    char vendor[9];
    char product[17];
    char revision[5];
    uint8_t sense_key;
    uint8_t asc;
    uint8_t ascq;
} bh_usb_msc_scsi_target_t;

bh_usb_msc_status_t bh_usb_msc_scsi_target_prepare(const bh_usb_msc_scsi_target_t *target,
                                                   uint8_t lun, const uint8_t *cdb,
                                                   size_t cdb_len,
                                                   bh_usb_msc_dir_t *out_direction,
                                                   size_t *out_transfer_bytes);

bh_usb_msc_status_t bh_usb_msc_scsi_target_execute(bh_usb_msc_scsi_target_t *target,
                                                   uint8_t lun, const uint8_t *cdb,
                                                   size_t cdb_len, uint8_t *data,
                                                   size_t data_length,
                                                   size_t *out_data_length,
                                                   bh_usb_msc_dir_t *out_direction,
                                                   uint8_t *out_csw_status);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_MSC_SCSI_H */
