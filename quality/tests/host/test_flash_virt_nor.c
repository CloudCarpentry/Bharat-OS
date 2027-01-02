#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <stdint.h>

#include "bharat/stacks/storage/fs/flash.h"
#include "bharat/stacks/storage/fs/virt_nor.h"

/* ---- Test: geometry validation ---- */
static void test_geometry_validation(void) {
    printf("test_geometry_validation...\n");

    flash_geometry_t geo;
    memset(&geo, 0, sizeof(geo));

    /* Valid geometry */
    geo.total_size = 256 * 1024;
    geo.sector_size = 4096;
    geo.block_size = 4096;
    geo.program_size = 256;
    geo.read_size = 1;
    geo.erase_cycles = 100000;
    assert(flash_validate_geometry(&geo) == FLASH_OK);

    /* Invalid: zero total size */
    geo.total_size = 0;
    assert(flash_validate_geometry(&geo) != FLASH_OK);
    geo.total_size = 256 * 1024;

    /* Invalid: block_size > total_size */
    geo.block_size = 512 * 1024;
    assert(flash_validate_geometry(&geo) != FLASH_OK);
    geo.block_size = 4096;

    /* Invalid: total_size not multiple of block_size */
    geo.total_size = 256 * 1024 + 1;
    assert(flash_validate_geometry(&geo) != FLASH_OK);
    geo.total_size = 256 * 1024;

    /* Invalid: NULL */
    assert(flash_validate_geometry(NULL) != FLASH_OK);

    printf("  PASS\n");
}

/* ---- Test: virt nor init and basic read/program/erase ---- */
static void test_virt_nor_basic(void) {
    printf("test_virt_nor_basic...\n");

    virt_nor_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.total_size = 256 * 1024;
    cfg.block_size = 4096;
    cfg.sector_size = 4096;
    cfg.program_size = 256;
    cfg.read_size = 1;
    cfg.max_erase_cycles = 100000;
    cfg.power_loss_at = 0;
    cfg.fail_program = false;
    cfg.fail_erase = false;
    cfg.worn_block = UINT32_MAX;
    cfg.failed_block = UINT32_MAX;

    virt_nor_t nor;
    assert(virt_nor_init(&nor, &cfg) == FLASH_OK);

    flash_dev_t dev_struct; virt_nor_get_dev(&nor, &dev_struct); flash_dev_t *dev = &dev_struct;
    assert(dev != NULL);

    /* Read erased state (should be 0xFF) */
    uint8_t buf[256];
    memset(buf, 0, sizeof(buf));
    assert(flash_read(dev, 0, buf, 256) == FLASH_OK);
    for (int i = 0; i < 256; i++) {
        assert(buf[i] == 0xFF);
    }

    /* Program data */
    uint8_t data[256];
    for (int i = 0; i < 256; i++) data[i] = (uint8_t)(i & 0xFF);
    assert(flash_program(dev, 0, data, 256) == FLASH_OK);

    /* Read back */
    memset(buf, 0, sizeof(buf));
    assert(flash_read(dev, 0, buf, 256) == FLASH_OK);
    for (int i = 0; i < 256; i++) {
        assert(buf[i] == (uint8_t)(i & 0xFF));
    }

    /* NOR semantics: program can only change 1->0 */
    uint8_t data2[256];
    for (int i = 0; i < 256; i++) data2[i] = 0xAA;
    assert(flash_program(dev, 0, data2, 256) == FLASH_OK);
    memset(buf, 0, sizeof(buf));
    assert(flash_read(dev, 0, buf, 256) == FLASH_OK);
    for (int i = 0; i < 256; i++) {
        assert(buf[i] == ((uint8_t)(i & 0xFF) & 0xAA));
    }

    /* Erase restores to 0xFF */
    assert(flash_erase(dev, 0) == FLASH_OK);
    memset(buf, 0, sizeof(buf));
    assert(flash_read(dev, 0, buf, 256) == FLASH_OK);
    for (int i = 0; i < 256; i++) {
        assert(buf[i] == 0xFF);
    }

    /* Statistics */
    assert(virt_nor_read_count(&nor) > 0);
    assert(virt_nor_program_count(&nor) > 0);
    assert(virt_nor_erase_count(&nor) > 0);
    assert(virt_nor_erase_cycles(&nor, 0) == 1);

    virt_nor_destroy(&nor);
    printf("  PASS\n");
}

/* ---- Test: alignment checks ---- */
static void test_alignment(void) {
    printf("test_alignment...\n");

    virt_nor_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.total_size = 256 * 1024;
    cfg.block_size = 4096;
    cfg.sector_size = 4096;
    cfg.program_size = 256;
    cfg.read_size = 4;
    cfg.max_erase_cycles = 100000;
    cfg.power_loss_at = 0;
    cfg.fail_program = false;
    cfg.fail_erase = false;
    cfg.worn_block = UINT32_MAX;
    cfg.failed_block = UINT32_MAX;

    virt_nor_t nor;
    assert(virt_nor_init(&nor, &cfg) == FLASH_OK);

    flash_dev_t dev_struct; virt_nor_get_dev(&nor, &dev_struct); flash_dev_t *dev = &dev_struct;

    uint8_t buf[256];
    memset(buf, 0, sizeof(buf));

    /* Program alignment: offset not aligned to program_size */
    assert(flash_program(dev, 1, buf, 256) == FLASH_ERR_ALIGNMENT);
    /* Program alignment: size not aligned */
    assert(flash_program(dev, 0, buf, 255) == FLASH_ERR_ALIGNMENT);
    /* Read alignment: offset not aligned to read_size */
    assert(flash_read(dev, 1, buf, 256) == FLASH_ERR_ALIGNMENT);
    /* Read alignment: size not aligned */
    assert(flash_read(dev, 0, buf, 255) == FLASH_ERR_ALIGNMENT);
    /* Erase alignment: not block aligned */
    assert(flash_erase(dev, 1) == FLASH_ERR_ALIGNMENT);

    /* Valid operations */
    assert(flash_program(dev, 0, buf, 256) == FLASH_OK);
    assert(flash_read(dev, 0, buf, 256) == FLASH_OK);
    assert(flash_erase(dev, 0) == FLASH_OK);

    virt_nor_destroy(&nor);
    printf("  PASS\n");
}

/* ---- Test: out of range ---- */
static void test_out_of_range(void) {
    printf("test_out_of_range...\n");

    virt_nor_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.total_size = 256 * 1024;
    cfg.block_size = 4096;
    cfg.sector_size = 4096;
    cfg.program_size = 256;
    cfg.read_size = 1;
    cfg.max_erase_cycles = 100000;
    cfg.power_loss_at = 0;
    cfg.fail_program = false;
    cfg.fail_erase = false;
    cfg.worn_block = UINT32_MAX;
    cfg.failed_block = UINT32_MAX;

    virt_nor_t nor;
    assert(virt_nor_init(&nor, &cfg) == FLASH_OK);

    flash_dev_t dev_struct; virt_nor_get_dev(&nor, &dev_struct); flash_dev_t *dev = &dev_struct;

    uint8_t buf[256];
    memset(buf, 0, sizeof(buf));

    /* Read beyond capacity */
    assert(flash_read(dev, 256 * 1024, buf, 256) == FLASH_ERR_OUT_OF_RANGE);
    assert(flash_read(dev, 256 * 1024 - 128, buf, 256) == FLASH_ERR_OUT_OF_RANGE);

    /* Program beyond capacity */
    assert(flash_program(dev, 256 * 1024, buf, 256) == FLASH_ERR_OUT_OF_RANGE);

    /* Erase beyond capacity */
    assert(flash_erase(dev, 256 * 1024) == FLASH_ERR_OUT_OF_RANGE);

    virt_nor_destroy(&nor);
    printf("  PASS\n");
}

/* ---- Test: failed programming ---- */
static void test_fail_program(void) {
    printf("test_fail_program...\n");

    virt_nor_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.total_size = 256 * 1024;
    cfg.block_size = 4096;
    cfg.sector_size = 4096;
    cfg.program_size = 256;
    cfg.read_size = 1;
    cfg.max_erase_cycles = 100000;
    cfg.power_loss_at = 0;
    cfg.fail_program = true;
    cfg.fail_erase = false;
    cfg.worn_block = UINT32_MAX;
    cfg.failed_block = UINT32_MAX;

    virt_nor_t nor;
    assert(virt_nor_init(&nor, &cfg) == FLASH_OK);

    flash_dev_t dev_struct; virt_nor_get_dev(&nor, &dev_struct); flash_dev_t *dev = &dev_struct;

    uint8_t buf[256];
    memset(buf, 0xAA, sizeof(buf));

    /* Program should fail */
    assert(flash_program(dev, 0, buf, 256) == FLASH_ERR_PROGRAM_FAIL);

    /* Dynamic toggle */
    virt_nor_set_fail_program(&nor, false);
    assert(flash_program(dev, 0, buf, 256) == FLASH_OK);

    virt_nor_destroy(&nor);
    printf("  PASS\n");
}

/* ---- Test: failed erase ---- */
static void test_fail_erase(void) {
    printf("test_fail_erase...\n");

    virt_nor_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.total_size = 256 * 1024;
    cfg.block_size = 4096;
    cfg.sector_size = 4096;
    cfg.program_size = 256;
    cfg.read_size = 1;
    cfg.max_erase_cycles = 100000;
    cfg.power_loss_at = 0;
    cfg.fail_program = false;
    cfg.fail_erase = true;
    cfg.worn_block = UINT32_MAX;
    cfg.failed_block = UINT32_MAX;

    virt_nor_t nor;
    assert(virt_nor_init(&nor, &cfg) == FLASH_OK);

    flash_dev_t dev_struct; virt_nor_get_dev(&nor, &dev_struct); flash_dev_t *dev = &dev_struct;

    /* Erase should fail */
    assert(flash_erase(dev, 0) == FLASH_ERR_ERASE_FAIL);

    /* Dynamic toggle */
    virt_nor_set_fail_erase(&nor, false);
    assert(flash_erase(dev, 0) == FLASH_OK);

    virt_nor_destroy(&nor);
    printf("  PASS\n");
}

/* ---- Test: worn block ---- */
static void test_worn_block(void) {
    printf("test_worn_block...\n");

    virt_nor_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.total_size = 256 * 1024;
    cfg.block_size = 4096;
    cfg.sector_size = 4096;
    cfg.program_size = 256;
    cfg.read_size = 1;
    cfg.max_erase_cycles = 3;  /* Only 3 erase cycles allowed */
    cfg.power_loss_at = 0;
    cfg.fail_program = false;
    cfg.fail_erase = false;
    cfg.worn_block = UINT32_MAX;
    cfg.failed_block = UINT32_MAX;

    virt_nor_t nor;
    assert(virt_nor_init(&nor, &cfg) == FLASH_OK);

    flash_dev_t dev_struct; virt_nor_get_dev(&nor, &dev_struct); flash_dev_t *dev = &dev_struct;

    /* Erase 3 times - should succeed */
    for (int i = 0; i < 3; i++) {
        assert(flash_erase(dev, 0) == FLASH_OK);
    }

    /* 4th erase should fail (worn out) */
    assert(flash_erase(dev, 0) == FLASH_ERR_WORN_BLOCK);

    /* Different block should still work */
    assert(flash_erase(dev, 4096) == FLASH_OK);

    virt_nor_destroy(&nor);
    printf("  PASS\n");
}

/* ---- Test: failed block ---- */
static void test_failed_block(void) {
    printf("test_failed_block...\n");

    virt_nor_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.total_size = 256 * 1024;
    cfg.block_size = 4096;
    cfg.sector_size = 4096;
    cfg.program_size = 256;
    cfg.read_size = 1;
    cfg.max_erase_cycles = 100000;
    cfg.power_loss_at = 0;
    cfg.fail_program = false;
    cfg.fail_erase = false;
    cfg.worn_block = UINT32_MAX;
    cfg.failed_block = 0;  /* First block is failed */

    virt_nor_t nor;
    assert(virt_nor_init(&nor, &cfg) == FLASH_OK);

    flash_dev_t dev_struct; virt_nor_get_dev(&nor, &dev_struct); flash_dev_t *dev = &dev_struct;

    uint8_t buf[256];
    memset(buf, 0xAA, sizeof(buf));

    /* Read from failed block should fail */
    assert(flash_read(dev, 0, buf, 256) == FLASH_ERR_IO);
    /* Program to failed block should fail */
    assert(flash_program(dev, 0, buf, 256) == FLASH_ERR_IO);
    /* Erase failed block should fail */
    assert(flash_erase(dev, 0) == FLASH_ERR_IO);

    /* Other blocks should work */
    assert(flash_read(dev, 4096, buf, 256) == FLASH_OK);
    assert(flash_program(dev, 4096, buf, 256) == FLASH_OK);
    assert(flash_erase(dev, 4096) == FLASH_OK);

    virt_nor_destroy(&nor);
    printf("  PASS\n");
}

/* ---- Test: power loss during programming ---- */
static void test_power_loss_program(void) {
    printf("test_power_loss_program...\n");

    virt_nor_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.total_size = 256 * 1024;
    cfg.block_size = 4096;
    cfg.sector_size = 4096;
    cfg.program_size = 256;
    cfg.read_size = 1;
    cfg.max_erase_cycles = 100000;
    cfg.power_loss_at = 2;  /* Power loss after 2 ops */
    cfg.fail_program = false;
    cfg.fail_erase = false;
    cfg.worn_block = UINT32_MAX;
    cfg.failed_block = UINT32_MAX;

    virt_nor_t nor;
    assert(virt_nor_init(&nor, &cfg) == FLASH_OK);

    flash_dev_t dev_struct; virt_nor_get_dev(&nor, &dev_struct); flash_dev_t *dev = &dev_struct;

    uint8_t buf[256];
    memset(buf, 0xAA, sizeof(buf));

    /* First op: sync (op 1) */
    assert(flash_sync(dev) == FLASH_OK);
    /* Second op: program (op 2) -> power loss */
    assert(flash_program(dev, 0, buf, 256) == FLASH_ERR_POWER_LOSS);
    assert(virt_nor_power_was_lost(&nor));

    /* After power loss, operations should fail */
    assert(flash_read(dev, 0, buf, 256) == FLASH_ERR_POWER_LOSS);

    /* Restart */
    virt_nor_restart(&nor);
    assert(!virt_nor_power_was_lost(&nor));
    assert(flash_read(dev, 0, buf, 256) == FLASH_OK);

    virt_nor_destroy(&nor);
    printf("  PASS\n");
}

/* ---- Test: read-only enforcement ---- */
static void test_read_only(void) {
    printf("test_read_only...\n");

    virt_nor_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.total_size = 256 * 1024;
    cfg.block_size = 4096;
    cfg.sector_size = 4096;
    cfg.program_size = 256;
    cfg.read_size = 1;
    cfg.max_erase_cycles = 100000;
    cfg.power_loss_at = 0;
    cfg.fail_program = false;
    cfg.fail_erase = false;
    cfg.worn_block = UINT32_MAX;
    cfg.failed_block = UINT32_MAX;

    virt_nor_t nor;
    assert(virt_nor_init(&nor, &cfg) == FLASH_OK);

    flash_dev_t dev_struct; virt_nor_get_dev(&nor, &dev_struct); flash_dev_t *dev = &dev_struct;

    /* Set read-only */
    dev->read_only = true;

    uint8_t buf[256];
    memset(buf, 0xAA, sizeof(buf));

    /* Program should fail */
    assert(flash_program(dev, 0, buf, 256) == FLASH_ERR_READ_ONLY);
    /* Erase should fail */
    assert(flash_erase(dev, 0) == FLASH_ERR_READ_ONLY);
    /* Read should still work */
    assert(flash_read(dev, 0, buf, 256) == FLASH_OK);

    /* Clear read-only */
    dev->read_only = false;
    assert(flash_program(dev, 0, buf, 256) == FLASH_OK);

    virt_nor_destroy(&nor);
    printf("  PASS\n");
}

/* ---- Test: invalid geometry profiles ---- */
static void test_invalid_geometry_profiles(void) {
    printf("test_invalid_geometry_profiles...\n");

    /* Profile: 256 KiB */
    virt_nor_config_t cfg256;
    memset(&cfg256, 0, sizeof(cfg256));
    cfg256.total_size = 256 * 1024;
    cfg256.block_size = 4096;
    cfg256.sector_size = 4096;
    cfg256.program_size = 256;
    cfg256.read_size = 1;
    cfg256.max_erase_cycles = 100000;
    cfg256.power_loss_at = 0;
    cfg256.fail_program = false;
    cfg256.fail_erase = false;
    cfg256.worn_block = UINT32_MAX;
    cfg256.failed_block = UINT32_MAX;
    virt_nor_t nor256;
    assert(virt_nor_init(&nor256, &cfg256) == FLASH_OK);
    virt_nor_destroy(&nor256);

    /* Profile: 512 KiB */
    virt_nor_config_t cfg512;
    memset(&cfg512, 0, sizeof(cfg512));
    cfg512.total_size = 512 * 1024;
    cfg512.block_size = 4096;
    cfg512.sector_size = 4096;
    cfg512.program_size = 256;
    cfg512.read_size = 1;
    cfg512.max_erase_cycles = 100000;
    cfg512.power_loss_at = 0;
    cfg512.fail_program = false;
    cfg512.fail_erase = false;
    cfg512.worn_block = UINT32_MAX;
    cfg512.failed_block = UINT32_MAX;
    virt_nor_t nor512;
    assert(virt_nor_init(&nor512, &cfg512) == FLASH_OK);
    virt_nor_destroy(&nor512);

    /* Profile: 1 MiB */
    virt_nor_config_t cfg1m;
    memset(&cfg1m, 0, sizeof(cfg1m));
    cfg1m.total_size = 1024 * 1024;
    cfg1m.block_size = 4096;
    cfg1m.sector_size = 4096;
    cfg1m.program_size = 256;
    cfg1m.read_size = 1;
    cfg1m.max_erase_cycles = 100000;
    cfg1m.power_loss_at = 0;
    cfg1m.fail_program = false;
    cfg1m.fail_erase = false;
    cfg1m.worn_block = UINT32_MAX;
    cfg1m.failed_block = UINT32_MAX;
    virt_nor_t nor1m;
    assert(virt_nor_init(&nor1m, &cfg1m) == FLASH_OK);
    virt_nor_destroy(&nor1m);

    /* Invalid geometry: non-aligned total size */
    virt_nor_config_t cfgbad;
    memset(&cfgbad, 0, sizeof(cfgbad));
    cfgbad.total_size = 256 * 1024 + 1;
    cfgbad.block_size = 4096;
    cfgbad.sector_size = 4096;
    cfgbad.program_size = 256;
    cfgbad.read_size = 1;
    cfgbad.max_erase_cycles = 100000;
    cfgbad.power_loss_at = 0;
    cfgbad.fail_program = false;
    cfgbad.fail_erase = false;
    cfgbad.worn_block = UINT32_MAX;
    cfgbad.failed_block = UINT32_MAX;
    virt_nor_t norbad;
    assert(virt_nor_init(&norbad, &cfgbad) != FLASH_OK);

    printf("  PASS\n");
}

/* ---- Test: sync counting ---- */
static void test_sync(void) {
    printf("test_sync...\n");

    virt_nor_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.total_size = 256 * 1024;
    cfg.block_size = 4096;
    cfg.sector_size = 4096;
    cfg.program_size = 256;
    cfg.read_size = 1;
    cfg.max_erase_cycles = 100000;
    cfg.power_loss_at = 0;
    cfg.fail_program = false;
    cfg.fail_erase = false;
    cfg.worn_block = UINT32_MAX;
    cfg.failed_block = UINT32_MAX;

    virt_nor_t nor;
    assert(virt_nor_init(&nor, &cfg) == FLASH_OK);

    flash_dev_t dev_struct; virt_nor_get_dev(&nor, &dev_struct); flash_dev_t *dev = &dev_struct;

    assert(virt_nor_sync_count(&nor) == 0);
    assert(flash_sync(dev) == FLASH_OK);
    assert(virt_nor_sync_count(&nor) == 1);
    assert(flash_sync(dev) == FLASH_OK);
    assert(virt_nor_sync_count(&nor) == 2);

    virt_nor_destroy(&nor);
    printf("  PASS\n");
}

/* ---- Test: reset ---- */
static void test_reset(void) {
    printf("test_reset...\n");

    virt_nor_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.total_size = 256 * 1024;
    cfg.block_size = 4096;
    cfg.sector_size = 4096;
    cfg.program_size = 256;
    cfg.read_size = 1;
    cfg.max_erase_cycles = 100000;
    cfg.power_loss_at = 0;
    cfg.fail_program = false;
    cfg.fail_erase = false;
    cfg.worn_block = UINT32_MAX;
    cfg.failed_block = UINT32_MAX;

    virt_nor_t nor;
    assert(virt_nor_init(&nor, &cfg) == FLASH_OK);

    flash_dev_t dev_struct; virt_nor_get_dev(&nor, &dev_struct); flash_dev_t *dev = &dev_struct;

    /* Program some data */
    uint8_t buf[256];
    memset(buf, 0xAA, sizeof(buf));
    assert(flash_program(dev, 0, buf, 256) == FLASH_OK);

    /* Reset */
    virt_nor_reset(&nor);

    /* Statistics should be reset */
    assert(virt_nor_read_count(&nor) == 0);
    assert(virt_nor_program_count(&nor) == 0);
    assert(virt_nor_erase_count(&nor) == 0);
    assert(virt_nor_sync_count(&nor) == 0);

    /* Data should be erased */
    memset(buf, 0, sizeof(buf));
    assert(flash_read(dev, 0, buf, 256) == FLASH_OK);
    for (int i = 0; i < 256; i++) {
        assert(buf[i] == 0xFF);
    }

    virt_nor_destroy(&nor);
    printf("  PASS\n");
}

/* ---- Test: simulated restart ---- */
static void test_restart(void) {
    printf("test_restart...\n");

    virt_nor_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.total_size = 256 * 1024;
    cfg.block_size = 4096;
    cfg.sector_size = 4096;
    cfg.program_size = 256;
    cfg.read_size = 1;
    cfg.max_erase_cycles = 100000;
    cfg.power_loss_at = 1;  /* Power loss after 1 op */
    cfg.fail_program = false;
    cfg.fail_erase = false;
    cfg.worn_block = UINT32_MAX;
    cfg.failed_block = UINT32_MAX;

    virt_nor_t nor;
    assert(virt_nor_init(&nor, &cfg) == FLASH_OK);

    flash_dev_t dev_struct; virt_nor_get_dev(&nor, &dev_struct); flash_dev_t *dev = &dev_struct;

    /* Trigger power loss */
    uint8_t buf[256];
    memset(buf, 0xAA, sizeof(buf));
    assert(flash_program(dev, 0, buf, 256) == FLASH_ERR_POWER_LOSS);
    assert(virt_nor_power_was_lost(&nor));

    /* Restart should clear power loss */
    virt_nor_restart(&nor);
    assert(!virt_nor_power_was_lost(&nor));

    /* Should be able to read now */
    assert(flash_read(dev, 0, buf, 256) == FLASH_OK);

    virt_nor_destroy(&nor);
    printf("  PASS\n");
}

int main(void) {
    printf("=== Flash Virtual NOR Tests ===\n\n");

    test_geometry_validation();
    test_virt_nor_basic();
    test_alignment();
    test_out_of_range();
    test_fail_program();
    test_fail_erase();
    test_worn_block();
    test_failed_block();
    test_power_loss_program();
    test_read_only();
    test_invalid_geometry_profiles();
    test_sync();
    test_reset();
    test_restart();

    printf("\n=== All tests passed ===\n");
    return 0;
}
