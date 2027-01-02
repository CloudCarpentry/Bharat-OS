// SPDX-License-Identifier: MIT
#include "msc_test_fixtures.h"

uint8_t msc_test_reference_byte(size_t offset)
{
    uint32_t block = (uint32_t)(offset / MSC_TEST_BLOCK_SIZE);
    uint32_t in_block = (uint32_t)(offset % MSC_TEST_BLOCK_SIZE);
    uint32_t value = (block * 37u) ^ (in_block * 131u) ^ 0xA5u;
    return (uint8_t)(value & 0xFFu);
}

void msc_test_fill_disk(uint8_t *disk, size_t len)
{
    for (size_t i = 0u; i < len; i++) {
        disk[i] = msc_test_reference_byte(i);
    }
}

void msc_test_env_make_bot_config(bh_usb_msc_bot_config_t *cfg)
{
    cfg->bulk_in_endpoint = 0x81u;
    cfg->bulk_out_endpoint = 0x02u;
    cfg->max_lun = 0u;
    cfg->default_timeout_ns = UINT64_C(1000000000);
}

bh_usb_msc_status_t msc_test_env_init(msc_test_env_t *env, bool write_protected,
                                       bool medium_present)
{
    bh_usb_msc_virtual_config_t vcfg;
    bh_usb_msc_bot_config_t bcfg;
    bh_usb_msc_status_t st;
    msc_test_fill_disk(env->disk, sizeof(env->disk));
    vcfg.disk = env->disk;
    vcfg.disk_size = sizeof(env->disk);
    vcfg.block_size = MSC_TEST_BLOCK_SIZE;
    vcfg.block_count = MSC_TEST_BLOCK_COUNT;
    vcfg.max_lun = 0u;
    vcfg.device_type = 0x00u;
    vcfg.removable = true;
    vcfg.medium_present = medium_present;
    vcfg.write_protected = write_protected;
    vcfg.not_ready = false;
    vcfg.unit_attention = false;
    vcfg.vendor = "BHARAT";
    vcfg.product = "USB MSC DISK";
    vcfg.revision = "0001";
    vcfg.async_delay_ns = 0u;
    vcfg.async_cancel_in_progress = false;
    st = bh_usb_msc_virtual_init(&env->vdev, &vcfg);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    msc_test_env_make_bot_config(&bcfg);
    return bh_usb_msc_bot_init(&env->bot, &bcfg, bh_usb_msc_virtual_transport_ops(),
                               &env->vdev);
}

void msc_test_env_set_async(msc_test_env_t *env, uint64_t delay_ns, bool async_cancel)
{
    env->vdev.async_delay_ns = delay_ns;
    env->vdev.async_cancel_in_progress = async_cancel;
}
