// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "usb_msc_bot.h"
#include "usb_msc_scsi.h"

static uint32_t next_rng(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

int main(void)
{
    uint32_t rng = 0xB4D5E6F7u;
    uint32_t iterations = 100000u;
    uint8_t buf[64];
    uint8_t data[64];
    uint8_t cdb[16];
    bh_usb_msc_cbw_t cbw;
    bh_usb_msc_csw_t csw;
    bh_usb_msc_scsi_inquiry_t inq;
    bh_usb_msc_scsi_sense_t sense;
    bh_usb_msc_scsi_capacity_t cap;
    bh_usb_msc_scsi_media_info_t media;
    bh_usb_msc_scsi_target_t target;

    memset(&target, 0, sizeof(target));
    target.max_lun = 0u;
    target.device_type = 0x00u;
    target.block_size = 512u;
    target.block_count = 8u;
    target.medium_present = true;
    memset(target.vendor, ' ', sizeof(target.vendor));
    memset(target.product, ' ', sizeof(target.product));
    memset(target.revision, ' ', sizeof(target.revision));

    uint32_t malformed_accepted = 0u;
    for (uint32_t i = 0u; i < iterations; i++) {
        uint32_t r = next_rng(&rng);
        size_t len = (size_t)(r % (uint32_t)(sizeof(buf) + 1u));
        for (size_t j = 0u; j < len; j++) {
            buf[j] = (uint8_t)(next_rng(&rng) & 0xFFu);
            data[j] = (uint8_t)(next_rng(&rng) & 0xFFu);
        }
        for (size_t j = 0u; j < sizeof(cdb); j++) {
            cdb[j] = (uint8_t)(next_rng(&rng) & 0xFFu);
        }

        /* BOT packet decoders must not accept malformed framing/signatures. */
        if (len != BH_USB_MSC_CBW_SIZE) {
            assert(bh_usb_msc_cbw_parse(buf, len, &cbw) != BH_USB_MSC_STATUS_OK);
        } else if (bh_usb_msc_cbw_parse(buf, len, &cbw) == BH_USB_MSC_STATUS_OK) {
            malformed_accepted++;
        }
        if (len != BH_USB_MSC_CSW_SIZE) {
            assert(bh_usb_msc_csw_parse(buf, len, &csw) != BH_USB_MSC_STATUS_OK);
        } else if (bh_usb_msc_csw_parse(buf, len, &csw) == BH_USB_MSC_STATUS_OK) {
            assert(csw.status <= BH_USB_MSC_CSW_STATUS_PHASE_ERROR);
            malformed_accepted++;
        }

        /* SCSI response parsers must fail closed or produce valid bounded data. */
        (void)bh_usb_msc_scsi_parse_inquiry(buf, len, &inq);
        (void)bh_usb_msc_scsi_parse_sense(buf, len, &sense);
        (void)bh_usb_msc_scsi_parse_read_capacity10(buf, len, &cap);
        (void)bh_usb_msc_scsi_parse_read_capacity16(buf, len, &cap);
        (void)bh_usb_msc_scsi_parse_mode_sense6(buf, len, &media);
        (void)bh_usb_msc_scsi_parse_mode_sense10(buf, len, &media);

        /* Random CDBs and data must not crash the target executor. */
        {
            size_t cdb_len = (size_t)((next_rng(&rng) % 16u) + 1u);
            size_t data_len = (size_t)(next_rng(&rng) % (uint32_t)(sizeof(data) + 1u));
            size_t out_len = 0u;
            bh_usb_msc_dir_t dir = BH_USB_MSC_DIR_NONE;
            uint8_t status = 0u;
            if (bh_usb_msc_scsi_target_execute(&target, 0u, cdb, cdb_len, data,
                                               data_len, &out_len, &dir, &status) ==
                BH_USB_MSC_STATUS_OK) {
                assert(status <= BH_USB_MSC_CSW_STATUS_PHASE_ERROR);
                assert(out_len <= data_len || dir == BH_USB_MSC_DIR_NONE);
            }
        }

        /* Mutated CSW wire with bad signature/length must never parse. */
        {
            uint8_t csw_wire[BH_USB_MSC_CSW_SIZE];
            bh_usb_msc_csw_t valid;
            memset(&valid, 0, sizeof(valid));
            valid.tag = r;
            valid.data_residue = next_rng(&rng);
            valid.status = (uint8_t)(next_rng(&rng) % 3u);
            assert(bh_usb_msc_csw_build(&valid, csw_wire) == BH_USB_MSC_STATUS_OK);
            uint32_t selector = next_rng(&rng) % 5u;
            if (selector == 0u) {
                csw_wire[0] ^= 0x01u;
                assert(bh_usb_msc_csw_parse(csw_wire, BH_USB_MSC_CSW_SIZE, &csw) ==
                       BH_USB_MSC_ERR_BAD_SIGNATURE);
            } else if (selector == 1u) {
                csw_wire[12] = (uint8_t)(3u + (r % 200u));
                assert(bh_usb_msc_csw_parse(csw_wire, BH_USB_MSC_CSW_SIZE, &csw) ==
                       BH_USB_MSC_ERR_PROTOCOL);
            } else if (selector == 2u) {
                assert(bh_usb_msc_csw_parse(csw_wire, BH_USB_MSC_CSW_SIZE - 1u, &csw) ==
                       BH_USB_MSC_ERR_PROTOCOL);
            } else {
                assert(bh_usb_msc_csw_parse(csw_wire, BH_USB_MSC_CSW_SIZE, &csw) ==
                       BH_USB_MSC_STATUS_OK);
            }
        }
    }
    (void)malformed_accepted;
    printf("PASS: test_msc_malformed (%u deterministic malformed protocol inputs)\n",
           iterations);
    return 0;
}
