#ifndef BHARAT_THEJAS32_SPIFLASH_H
#define BHARAT_THEJAS32_SPIFLASH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define THEJAS32_SPIFLASH_CAPACITY_BYTES (2U * 1024U * 1024U)
#define THEJAS32_SPIFLASH_SECTOR_SIZE    4096U
#define THEJAS32_SPIFLASH_PAGE_SIZE      256U

void thejas32_spiflash_init(void);
uint32_t thejas32_spiflash_read_jedec_id(void);
int thejas32_spiflash_read(uint32_t offset, uint8_t *out, size_t len);
int thejas32_spiflash_write_page(uint32_t offset, const uint8_t *data, size_t len);
int thejas32_spiflash_erase_sector(uint32_t offset);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_THEJAS32_SPIFLASH_H */
