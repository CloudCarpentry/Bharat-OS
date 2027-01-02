// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "msc_test_fixtures.h"
#include "usb_msc_scsi.h"

static void test_cdb_builders(void)
{
    uint8_t cdb[16];
    assert(bh_usb_msc_scsi_build_inquiry(false, 0u, 36u, cdb) == BH_USB_MSC_STATUS_OK);
    assert(cdb[0] == 0x12u && cdb[1] == 0u && cdb[2] == 0u);
    assert(cdb[3] == 0u && cdb[4] == 36u);
    assert(bh_usb_msc_scsi_build_inquiry(false, 0u, 36u, NULL) ==
           BH_USB_MSC_ERR_INVALID_ARG);
    assert(bh_usb_msc_scsi_build_test_unit_ready(cdb) == BH_USB_MSC_STATUS_OK);
    assert(cdb[0] == 0x00u);
    assert(bh_usb_msc_scsi_build_request_sense(false, 18u, cdb) == BH_USB_MSC_STATUS_OK);
    assert(cdb[0] == 0x03u && cdb[4] == 18u);
    assert(bh_usb_msc_scsi_build_read_capacity10(cdb) == BH_USB_MSC_STATUS_OK);
    assert(cdb[0] == 0x25u);
    assert(bh_usb_msc_scsi_build_read_capacity16(32u, cdb) == BH_USB_MSC_STATUS_OK);
    assert(cdb[0] == 0x9Eu && cdb[1] == 0x10u && cdb[13] == 32u);
    assert(bh_usb_msc_scsi_build_read_capacity16(31u, cdb) ==
           BH_USB_MSC_ERR_INVALID_ARG);
    assert(bh_usb_msc_scsi_build_read10(0x12345678u, 4u, cdb) == BH_USB_MSC_STATUS_OK);
    assert(cdb[0] == 0x28u && cdb[2] == 0x12u && cdb[5] == 0x78u && cdb[8] == 4u);
    assert(bh_usb_msc_scsi_build_read10(0u, 0u, cdb) == BH_USB_MSC_ERR_INVALID_ARG);
    assert(bh_usb_msc_scsi_build_read16(UINT64_C(0x0102030405060708), 0x01020304u, cdb) ==
           BH_USB_MSC_STATUS_OK);
    assert(cdb[0] == 0x88u && cdb[2] == 0x01u && cdb[9] == 0x08u && cdb[13] == 4u);
    assert(bh_usb_msc_scsi_build_read16(0u, 0u, cdb) == BH_USB_MSC_ERR_INVALID_ARG);
    assert(bh_usb_msc_scsi_build_write10(1u, 2u, cdb) == BH_USB_MSC_STATUS_OK);
    assert(cdb[0] == 0x2Au);
    assert(bh_usb_msc_scsi_build_write16(1u, 2u, cdb) == BH_USB_MSC_STATUS_OK);
    assert(cdb[0] == 0x8Au);
    assert(bh_usb_msc_scsi_build_mode_sense6(0x3Fu, 12u, cdb) == BH_USB_MSC_STATUS_OK);
    assert(cdb[0] == 0x1Au && cdb[2] == 0x3Fu && cdb[4] == 12u);
    assert(bh_usb_msc_scsi_build_mode_sense6(0x3Fu, 0u, cdb) ==
           BH_USB_MSC_ERR_INVALID_ARG);
    assert(bh_usb_msc_scsi_build_mode_sense10(0x3Fu, 16u, cdb) == BH_USB_MSC_STATUS_OK);
    assert(cdb[0] == 0x5Au && cdb[8] == 16u);
    assert(bh_usb_msc_scsi_build_synchronize_cache10(5u, 2u, cdb) ==
           BH_USB_MSC_STATUS_OK);
    assert(cdb[0] == 0x35u && cdb[5] == 5u && cdb[8] == 2u);
}

static void test_response_parsers(void)
{
    bh_usb_msc_scsi_inquiry_t inq;
    bh_usb_msc_scsi_sense_t sense;
    bh_usb_msc_scsi_capacity_t cap;
    bh_usb_msc_scsi_media_info_t media;
    uint8_t buf[64];

    memset(buf, ' ', sizeof(buf));
    buf[0] = 0x00u;
    buf[1] = 0x80u;
    buf[2] = 0x05u;
    buf[3] = 0x02u;
    buf[4] = 31u;
    memcpy(buf + 8u, "BHARAT  ", 8u);
    memcpy(buf + 16u, "USB MSC DISK    ", 16u);
    memcpy(buf + 32u, "0001", 4u);
    assert(bh_usb_msc_scsi_parse_inquiry(buf, 36u, &inq) == BH_USB_MSC_STATUS_OK);
    assert(inq.device_type == 0u && inq.removable);
    assert(strcmp(inq.vendor, "BHARAT") == 0);
    assert(strcmp(inq.product, "USB MSC DISK") == 0);
    assert(strcmp(inq.revision, "0001") == 0);
    assert(bh_usb_msc_scsi_parse_inquiry(buf, 35u, &inq) == BH_USB_MSC_ERR_PROTOCOL);
    buf[0] = 0x20u; /* qualifier 1 unsupported */
    assert(bh_usb_msc_scsi_parse_inquiry(buf, 36u, &inq) == BH_USB_MSC_ERR_UNSUPPORTED);
    buf[0] = 0x1Fu;
    assert(bh_usb_msc_scsi_parse_inquiry(buf, 36u, &inq) == BH_USB_MSC_ERR_UNSUPPORTED);

    memset(buf, 0, sizeof(buf));
    buf[0] = 0x70u;
    buf[2] = 0x06u;
    buf[7] = 10u;
    buf[12] = 0x28u;
    buf[13] = 0x01u;
    assert(bh_usb_msc_scsi_parse_sense(buf, 18u, &sense) == BH_USB_MSC_STATUS_OK);
    assert(sense.valid && sense.sense_key == 6u && sense.asc == 0x28u && sense.ascq == 1u);
    assert(bh_usb_msc_scsi_parse_sense(buf, 17u, &sense) == BH_USB_MSC_ERR_PROTOCOL);
    buf[0] = 0x65u;
    assert(bh_usb_msc_scsi_parse_sense(buf, 18u, &sense) == BH_USB_MSC_ERR_PROTOCOL);
    buf[0] = 0x71u;
    assert(bh_usb_msc_scsi_parse_sense(buf, 18u, &sense) == BH_USB_MSC_STATUS_OK);
    assert(sense.deferred);

    memset(buf, 0, sizeof(buf));
    memset(buf, 0xFF, 4u); /* last LBA = 0xFFFFFFFF sentinel */
    buf[6] = 0x02u; /* block length 512 */
    assert(bh_usb_msc_scsi_parse_read_capacity10(buf, 8u, &cap) ==
           BH_USB_MSC_ERR_OVERFLOW);
    assert(bh_usb_msc_scsi_parse_read_capacity10(buf, 7u, &cap) ==
           BH_USB_MSC_ERR_PROTOCOL);
    buf[3] = 0xFEu; /* last LBA = 0xFFFFFFFE -> block_count 0xFFFFFFFF */
    assert(bh_usb_msc_scsi_parse_read_capacity10(buf, 8u, &cap) ==
           BH_USB_MSC_STATUS_OK);
    assert(cap.block_count == 0xFFFFFFFFULL);
    assert(cap.capacity_bytes == 0xFFFFFFFFULL * 512ULL);

    memset(buf, 0, sizeof(buf));
    buf[3] = 3u; /* last LBA 3 => 4 blocks */
    buf[6] = 0x02u; /* 512 */
    assert(bh_usb_msc_scsi_parse_read_capacity10(buf, 8u, &cap) ==
           BH_USB_MSC_STATUS_OK);
    assert(cap.block_count == 4u && cap.capacity_bytes == 2048u);
    buf[6] = 0x03u; /* block length 768 invalid */
    assert(bh_usb_msc_scsi_parse_read_capacity10(buf, 8u, &cap) ==
           BH_USB_MSC_ERR_PROTOCOL);

    memset(buf, 0, sizeof(buf));
    memset(buf, 0xFF, 8u); /* last LBA = UINT64_MAX */
    buf[10] = 0x02u; /* block length 512 */
    assert(bh_usb_msc_scsi_parse_read_capacity16(buf, 32u, &cap) ==
           BH_USB_MSC_ERR_OVERFLOW);
    memset(buf, 0, sizeof(buf));
    memset(buf, 0xFE, 8u); /* last LBA huge; block_count * 512 overflows */
    buf[10] = 0x02u;
    assert(bh_usb_msc_scsi_parse_read_capacity16(buf, 32u, &cap) ==
           BH_USB_MSC_ERR_OVERFLOW);
    assert(bh_usb_msc_scsi_parse_read_capacity16(buf, 31u, &cap) ==
           BH_USB_MSC_ERR_PROTOCOL);

    memset(buf, 0, sizeof(buf));
    buf[0] = 11u;
    buf[2] = 0x80u;
    buf[3] = 8u;
    buf[4 + 7u] = 0u; /* block length bytes */
    buf[4 + 6u] = 0x02u;
    assert(bh_usb_msc_scsi_parse_mode_sense6(buf, 12u, &media) == BH_USB_MSC_STATUS_OK);
    assert(media.write_protected && media.block_descriptor_valid);
    assert(media.block_length == 512u);
    buf[0] = 12u; /* declared length exceeds buffer */
    assert(bh_usb_msc_scsi_parse_mode_sense6(buf, 12u, &media) ==
           BH_USB_MSC_ERR_PROTOCOL);
    buf[0] = 11u;
    assert(bh_usb_msc_scsi_parse_mode_sense6(buf, 11u, &media) ==
           BH_USB_MSC_ERR_PROTOCOL);

    memset(buf, 0, sizeof(buf));
    buf[0] = 0u;
    buf[1] = 14u;
    buf[3] = 0x80u;
    buf[7] = 8u;
    buf[8 + 6u] = 0x02u;
    assert(bh_usb_msc_scsi_parse_mode_sense10(buf, 16u, &media) ==
           BH_USB_MSC_STATUS_OK);
    assert(media.write_protected && media.block_length == 512u);
    assert(bh_usb_msc_scsi_parse_mode_sense10(buf, 15u, &media) ==
           BH_USB_MSC_ERR_PROTOCOL);
    assert(!bh_usb_msc_scsi_block_size_valid(256u));
    assert(bh_usb_msc_scsi_block_size_valid(512u));
    assert(bh_usb_msc_scsi_block_size_valid(4096u));
    assert(!bh_usb_msc_scsi_block_size_valid(768u));
}

static void test_scsi_commands_against_virtual(void)
{
    static msc_test_env_t env;
    bh_usb_msc_scsi_inquiry_t inq;
    bh_usb_msc_scsi_capacity_t cap10;
    bh_usb_msc_scsi_capacity_t cap16;
    bh_usb_msc_scsi_capacity_t cap;
    bh_usb_msc_scsi_media_info_t media;
    bh_usb_msc_scsi_sense_t sense;
    uint8_t out[4096];
    uint8_t cdb[16];
    bh_usb_msc_command_t cmd;
    assert(msc_test_env_init(&env, false, true) == BH_USB_MSC_STATUS_OK);

    assert(bh_usb_msc_scsi_inquiry(&env.bot, 0u, &inq) == BH_USB_MSC_STATUS_OK);
    assert(inq.device_type == 0u && inq.removable);
    assert(strcmp(inq.vendor, "BHARAT") == 0);
    assert(bh_usb_msc_scsi_test_unit_ready(&env.bot, 0u) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_scsi_request_sense(&env.bot, 0u, &sense) == BH_USB_MSC_STATUS_OK);
    assert(sense.valid && sense.sense_key == 0u);

    assert(bh_usb_msc_scsi_read_capacity10(&env.bot, 0u, &cap10) == BH_USB_MSC_STATUS_OK);
    assert(cap10.block_count == MSC_TEST_BLOCK_COUNT);
    assert(cap10.block_length == MSC_TEST_BLOCK_SIZE);
    assert(cap10.capacity_bytes == MSC_TEST_DISK_BYTES);
    assert(bh_usb_msc_scsi_read_capacity16(&env.bot, 0u, &cap16) == BH_USB_MSC_STATUS_OK);
    assert(cap16.block_count == MSC_TEST_BLOCK_COUNT);
    assert(bh_usb_msc_scsi_read_capacity(&env.bot, 0u, &cap) == BH_USB_MSC_STATUS_OK);
    assert(cap.capacity_bytes == MSC_TEST_DISK_BYTES);
    assert(bh_usb_msc_scsi_mode_sense(&env.bot, 0u, &media) == BH_USB_MSC_STATUS_OK);
    assert(!media.write_protected && media.block_descriptor_valid);
    assert(media.block_length == MSC_TEST_BLOCK_SIZE);

    /* Noncontiguous reads compared with independent reference pattern. */
    assert(bh_usb_msc_scsi_read_blocks(&env.bot, 0u, 0u, 2u, MSC_TEST_BLOCK_SIZE,
                                       out, 1024u) == BH_USB_MSC_STATUS_OK);
    for (size_t i = 0u; i < 1024u; i++) {
        assert(out[i] == msc_test_reference_byte(i));
    }
    assert(bh_usb_msc_scsi_read_blocks(&env.bot, 0u, 9u, 3u, MSC_TEST_BLOCK_SIZE,
                                       out, 1536u) == BH_USB_MSC_STATUS_OK);
    for (size_t i = 0u; i < 1536u; i++) {
        assert(out[i] == msc_test_reference_byte(9u * MSC_TEST_BLOCK_SIZE + i));
    }
    /* READ(16) path (LBA > UINT32_MAX is rejected by range, so exercise 16 via blocks? */
    assert(bh_usb_msc_scsi_write_blocks(&env.bot, 0u, 4u, 1u, MSC_TEST_BLOCK_SIZE,
                                        out, MSC_TEST_BLOCK_SIZE) == BH_USB_MSC_STATUS_OK);
    for (size_t i = 0u; i < MSC_TEST_BLOCK_SIZE; i++) {
        assert(env.disk[4u * MSC_TEST_BLOCK_SIZE + i] == out[i]);
    }
    assert(bh_usb_msc_scsi_synchronize_cache(&env.bot, 0u, 0u, 0u) ==
           BH_USB_MSC_STATUS_OK);

    /* Out-of-range and misaligned transfers. */
    assert(bh_usb_msc_scsi_read_blocks(&env.bot, 0u, MSC_TEST_BLOCK_COUNT, 1u,
                                       MSC_TEST_BLOCK_SIZE, out, 512u) ==
           BH_USB_MSC_ERR_CHECK_CONDITION);
    assert(bh_usb_msc_scsi_read_blocks(&env.bot, 0u, 0u, 1u, 768u, out, 768u) ==
           BH_USB_MSC_ERR_INVALID_ARG);
    assert(bh_usb_msc_scsi_read_blocks(&env.bot, 0u, 0u, 1u, 512u, out, 511u) ==
           BH_USB_MSC_ERR_INVALID_ARG);

    /* Explicit unsupported command maps to UNSUPPORTED via REQUEST SENSE. */
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0xEEu;
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdb = cdb;
    cmd.cdb_length = 12u;
    cmd.data_direction = BH_USB_MSC_DIR_NONE;
    assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_ERR_FAILED);
    assert(bh_usb_msc_scsi_request_sense(&env.bot, 0u, &sense) == BH_USB_MSC_STATUS_OK);
    assert(sense.sense_key == BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST);
    assert(sense.asc == 0x20u);
    /* The target's sense is cleared after REQUEST SENSE. */
    assert(bh_usb_msc_scsi_request_sense(&env.bot, 0u, &sense) == BH_USB_MSC_STATUS_OK);
    assert(sense.sense_key == 0u);

    assert(bh_usb_msc_scsi_inquiry(NULL, 0u, &inq) == BH_USB_MSC_ERR_INVALID_ARG);
    assert(bh_usb_msc_scsi_test_unit_ready(&env.bot, 1u) ==
           BH_USB_MSC_ERR_LUN_OUT_OF_RANGE);
}

static void test_scsi_media_states(void)
{
    static msc_test_env_t env;
    uint8_t out[MSC_TEST_BLOCK_SIZE];
    assert(msc_test_env_init(&env, false, false) == BH_USB_MSC_STATUS_OK);
    /* Inquiry works with no medium; TUR reports medium not present. */
    bh_usb_msc_scsi_inquiry_t inq;
    assert(bh_usb_msc_scsi_inquiry(&env.bot, 0u, &inq) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_scsi_test_unit_ready(&env.bot, 0u) ==
           BH_USB_MSC_ERR_MEDIUM_NOT_PRESENT);
    assert(bh_usb_msc_scsi_read_capacity(&env.bot, 0u, &(bh_usb_msc_scsi_capacity_t){0}) ==
           BH_USB_MSC_ERR_MEDIUM_NOT_PRESENT);
    env.vdev.target.medium_present = true;
    assert(bh_usb_msc_scsi_test_unit_ready(&env.bot, 0u) == BH_USB_MSC_STATUS_OK);

    env.vdev.target.not_ready = true;
    assert(bh_usb_msc_scsi_test_unit_ready(&env.bot, 0u) == BH_USB_MSC_ERR_NOT_READY);
    env.vdev.target.not_ready = false;

    env.vdev.target.unit_attention = true;
    assert(bh_usb_msc_scsi_test_unit_ready(&env.bot, 0u) ==
           BH_USB_MSC_ERR_UNIT_ATTENTION);
    assert(bh_usb_msc_scsi_test_unit_ready(&env.bot, 0u) == BH_USB_MSC_STATUS_OK);

    env.vdev.target.write_protected = true;
    memset(out, 0x5A, sizeof(out));
    assert(bh_usb_msc_scsi_write_blocks(&env.bot, 0u, 0u, 1u, MSC_TEST_BLOCK_SIZE,
                                        out, sizeof(out)) ==
           BH_USB_MSC_ERR_WRITE_PROTECTED);
    bh_usb_msc_scsi_media_info_t media;
    assert(bh_usb_msc_scsi_mode_sense(&env.bot, 0u, &media) == BH_USB_MSC_STATUS_OK);
    assert(media.write_protected);
    assert(bh_usb_msc_scsi_read_blocks(&env.bot, 0u, 0u, 1u, MSC_TEST_BLOCK_SIZE,
                                       out, sizeof(out)) == BH_USB_MSC_STATUS_OK);
}

int main(void)
{
    test_cdb_builders();
    test_response_parsers();
    test_scsi_commands_against_virtual();
    test_scsi_media_states();
    printf("PASS: test_msc_scsi\n");
    return 0;
}
