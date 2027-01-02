#ifndef BHARAT_STORAGE_FLASH_H
#define BHARAT_STORAGE_FLASH_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* ---- Flash result codes ---- */
typedef enum {
    FLASH_OK = 0,
    FLASH_ERR_INVALID_ARG = -1,
    FLASH_ERR_ALIGNMENT = -2,
    FLASH_ERR_OUT_OF_RANGE = -3,
    FLASH_ERR_IO = -4,
    FLASH_ERR_NOT_ERASED = -5,
    FLASH_ERR_PROGRAM_FAIL = -6,
    FLASH_ERR_ERASE_FAIL = -7,
    FLASH_ERR_WORN_BLOCK = -8,
    FLASH_ERR_POWER_LOSS = -9,
    FLASH_ERR_READ_ONLY = -10,
    FLASH_ERR_NO_SPACE = -11,
    FLASH_ERR_MOUNTED = -12,
    FLASH_ERR_NOT_MOUNTED = -13,
    FLASH_ERR_CORRUPT = -14,
    FLASH_ERR_ALREADY_EXISTS = -15,
    FLASH_ERR_NOT_FOUND = -16,
    FLASH_ERR_NOT_EMPTY = -17,
    FLASH_ERR_BUSY = -18,
    FLASH_ERR_UNSUPPORTED = -19
} flash_result_t;

/* ---- Flash geometry ---- */
typedef struct {
    uint32_t total_size;        /* Total capacity in bytes */
    uint32_t sector_size;       /* Read/program alignment size (bytes) */
    uint32_t block_size;        /* Erase block size (bytes) */
    uint32_t program_size;      /* Minimum program granularity (bytes) */
    uint32_t read_size;         /* Minimum read granularity (bytes) */
    uint32_t erase_cycles;      /* Maximum erase cycles per block (0 = unknown) */
} flash_geometry_t;

/* ---- Flash operations (vtable) ---- */
typedef struct {
    /* Read from flash at offset (must be read_size aligned) */
    flash_result_t (*read)(void *ctx, uint32_t offset, void *buf, size_t size);
    /* Program bytes to flash (must be program_size aligned, writes 1->0 only) */
    flash_result_t (*program)(void *ctx, uint32_t offset, const void *buf, size_t size);
    /* Erase a block at block-aligned offset */
    flash_result_t (*erase)(void *ctx, uint32_t block_offset);
    /* Sync/flush pending operations */
    flash_result_t (*sync)(void *ctx);
    /* Get geometry */
    const flash_geometry_t *(*geometry)(void *ctx);
    /* Power loss simulation hook (optional) */
    void (*power_loss)(void *ctx);
    /* Simulated restart (optional) */
    void (*restart)(void *ctx);
    /* Get erase cycle count for a block (optional) */
    uint32_t (*erase_cycles_used)(void *ctx, uint32_t block_offset);
} flash_ops_t;

/* ---- Flash device handle ---- */
typedef struct flash_dev {
    void *ctx;
    const flash_ops_t *ops;
    flash_geometry_t geo;
    bool read_only;
    bool mounted;
} flash_dev_t;

/* ---- Flash adapter API ---- */

/* Initialize a flash device with given operations and context */
flash_result_t flash_dev_init(flash_dev_t *dev, void *ctx, const flash_ops_t *ops);

/* Validate geometry */
flash_result_t flash_validate_geometry(const flash_geometry_t *geo);

/* Read from flash (handles alignment checks) */
flash_result_t flash_read(flash_dev_t *dev, uint32_t offset, void *buf, size_t size);

/* Program to flash (handles alignment checks, NOR semantics) */
flash_result_t flash_program(flash_dev_t *dev, uint32_t offset, const void *buf, size_t size);

/* Erase a block (handles alignment checks) */
flash_result_t flash_erase(flash_dev_t *dev, uint32_t block_offset);

/* Sync pending operations */
flash_result_t flash_sync(flash_dev_t *dev);

/* Get total capacity */
uint32_t flash_capacity(flash_dev_t *dev);

/* Check if offset+size is within bounds */
bool flash_range_valid(const flash_dev_t *dev, uint32_t offset, size_t size);

/* Check if offset is aligned to program size */
bool flash_program_aligned(const flash_dev_t *dev, uint32_t offset, size_t size);

/* Check if offset is aligned to read size */
bool flash_read_aligned(const flash_dev_t *dev, uint32_t offset, size_t size);

/* Check if offset is block-aligned */
bool flash_block_aligned(const flash_dev_t *dev, uint32_t offset);

#endif /* BHARAT_STORAGE_FLASH_H */
