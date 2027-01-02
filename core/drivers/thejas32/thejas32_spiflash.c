#include "thejas32_spiflash.h"
#include "thejas32_spi.h"
#include "rt/rt_sync.h"
#include <stdbool.h>

#define CMD_WRITE_ENABLE  0x06U
#define CMD_READ_STATUS1  0x05U
#define CMD_READ_DATA     0x03U
#define CMD_PAGE_PROGRAM  0x02U
#define CMD_SECTOR_ERASE  0x20U
#define CMD_JEDEC_ID      0x9FU

void thejas32_spiflash_init(void) {
    thejas32_spi_init(THEJAS32_SPI0_BASE, 4U);
}

static int spiflash_wait_wip(uint32_t timeout_ms) {
    uint32_t start = bh_rt_now_ms();
    for (;;) {
        thejas32_spi_cs(THEJAS32_SPI0_BASE, 0x01U, true);
        (void)thejas32_spi_xfer_byte(THEJAS32_SPI0_BASE, CMD_READ_STATUS1);
        uint8_t st = thejas32_spi_xfer_byte(THEJAS32_SPI0_BASE, 0xFFU);
        thejas32_spi_cs(THEJAS32_SPI0_BASE, 0x01U, false);
        if ((st & 0x01U) == 0U) return 0;
        if ((bh_rt_now_ms() - start) > timeout_ms) return -1;
    }
}

static void spiflash_write_enable(void) {
    thejas32_spi_cs(THEJAS32_SPI0_BASE, 0x01U, true);
    (void)thejas32_spi_xfer_byte(THEJAS32_SPI0_BASE, CMD_WRITE_ENABLE);
    thejas32_spi_cs(THEJAS32_SPI0_BASE, 0x01U, false);
}

uint32_t thejas32_spiflash_read_jedec_id(void) {
    uint8_t id[3] = {0};
    thejas32_spi_cs(THEJAS32_SPI0_BASE, 0x01U, true);
    (void)thejas32_spi_xfer_byte(THEJAS32_SPI0_BASE, CMD_JEDEC_ID);
    (void)thejas32_spi_transfer(THEJAS32_SPI0_BASE, NULL, id, 3U);
    thejas32_spi_cs(THEJAS32_SPI0_BASE, 0x01U, false);
    return ((uint32_t)id[0] << 16) | ((uint32_t)id[1] << 8) | id[2];
}

int thejas32_spiflash_read(uint32_t offset, uint8_t *out, size_t len) {
    if (!out || offset + len > THEJAS32_SPIFLASH_CAPACITY_BYTES) return -1;
    thejas32_spi_cs(THEJAS32_SPI0_BASE, 0x01U, true);
    (void)thejas32_spi_xfer_byte(THEJAS32_SPI0_BASE, CMD_READ_DATA);
    (void)thejas32_spi_xfer_byte(THEJAS32_SPI0_BASE, (uint8_t)(offset >> 16));
    (void)thejas32_spi_xfer_byte(THEJAS32_SPI0_BASE, (uint8_t)(offset >> 8));
    (void)thejas32_spi_xfer_byte(THEJAS32_SPI0_BASE, (uint8_t)offset);
    (void)thejas32_spi_transfer(THEJAS32_SPI0_BASE, NULL, out, len);
    thejas32_spi_cs(THEJAS32_SPI0_BASE, 0x01U, false);
    return 0;
}

int thejas32_spiflash_write_page(uint32_t offset, const uint8_t *data, size_t len) {
    if (!data || len == 0U || len > THEJAS32_SPIFLASH_PAGE_SIZE ||
        offset + len > THEJAS32_SPIFLASH_CAPACITY_BYTES) {
        return -1;
    }
    spiflash_write_enable();
    thejas32_spi_cs(THEJAS32_SPI0_BASE, 0x01U, true);
    (void)thejas32_spi_xfer_byte(THEJAS32_SPI0_BASE, CMD_PAGE_PROGRAM);
    (void)thejas32_spi_xfer_byte(THEJAS32_SPI0_BASE, (uint8_t)(offset >> 16));
    (void)thejas32_spi_xfer_byte(THEJAS32_SPI0_BASE, (uint8_t)(offset >> 8));
    (void)thejas32_spi_xfer_byte(THEJAS32_SPI0_BASE, (uint8_t)offset);
    (void)thejas32_spi_transfer(THEJAS32_SPI0_BASE, data, NULL, len);
    thejas32_spi_cs(THEJAS32_SPI0_BASE, 0x01U, false);
    return spiflash_wait_wip(50U);
}

int thejas32_spiflash_erase_sector(uint32_t offset) {
    if ((offset % THEJAS32_SPIFLASH_SECTOR_SIZE) != 0U ||
        offset >= THEJAS32_SPIFLASH_CAPACITY_BYTES) {
        return -1;
    }
    spiflash_write_enable();
    thejas32_spi_cs(THEJAS32_SPI0_BASE, 0x01U, true);
    (void)thejas32_spi_xfer_byte(THEJAS32_SPI0_BASE, CMD_SECTOR_ERASE);
    (void)thejas32_spi_xfer_byte(THEJAS32_SPI0_BASE, (uint8_t)(offset >> 16));
    (void)thejas32_spi_xfer_byte(THEJAS32_SPI0_BASE, (uint8_t)(offset >> 8));
    (void)thejas32_spi_xfer_byte(THEJAS32_SPI0_BASE, (uint8_t)offset);
    thejas32_spi_cs(THEJAS32_SPI0_BASE, 0x01U, false);
    return spiflash_wait_wip(500U);
}
