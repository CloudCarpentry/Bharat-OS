// SPDX-License-Identifier: MIT
#ifndef BHARAT_USB_MSC_TEST_FIXTURES_H
#define BHARAT_USB_MSC_TEST_FIXTURES_H

#include "usb_msc_block.h"
#include "usb_msc_virtual.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MSC_TEST_BLOCK_SIZE 512u
#define MSC_TEST_BLOCK_COUNT 32u
#define MSC_TEST_DISK_BYTES (MSC_TEST_BLOCK_SIZE * MSC_TEST_BLOCK_COUNT)

typedef struct {
    uint8_t disk[MSC_TEST_DISK_BYTES];
    bh_usb_msc_virtual_t vdev;
    bh_usb_msc_bot_t bot;
    uint8_t scratch[MSC_TEST_BLOCK_SIZE * 4u];
} msc_test_env_t;

uint8_t msc_test_reference_byte(size_t offset);
void msc_test_fill_disk(uint8_t *disk, size_t len);
bh_usb_msc_status_t msc_test_env_init(msc_test_env_t *env, bool write_protected,
                                       bool medium_present);
void msc_test_env_set_async(msc_test_env_t *env, uint64_t delay_ns, bool async_cancel);
void msc_test_env_make_bot_config(bh_usb_msc_bot_config_t *cfg);

#endif /* BHARAT_USB_MSC_TEST_FIXTURES_H */
