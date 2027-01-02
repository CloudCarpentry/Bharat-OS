#ifndef BHARAT_STORAGE_VIRT_NOR_H
#define BHARAT_STORAGE_VIRT_NOR_H

#include "bharat/stacks/storage/fs/flash.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* ---- Virtual NOR configuration ---- */
typedef struct {
    uint32_t total_size;        /* Total capacity in bytes */
    uint32_t block_size;        /* Erase block size */
    uint32_t sector_size;       /* Read/program alignment */
    uint32_t program_size;      /* Minimum program granularity */
    uint32_t read_size;         /* Minimum read granularity */
    uint32_t max_erase_cycles;  /* Maximum erase cycles before block wears out (0 = unlimited) */
    uint32_t power_loss_at;     /* Simulate power loss after N program/erase ops (0 = disabled) */
    bool fail_program;          /* Simulate program failure */
    bool fail_erase;            /* Simulate erase failure */
    uint32_t worn_block;        /* Block offset that is worn (UINT32_MAX = none) */
    uint32_t failed_block;      /* Block offset that is failed (UINT32_MAX = none) */
} virt_nor_config_t;

/* ---- Virtual NOR state ---- */
typedef struct {
    uint8_t *data;              /* Backing memory (erased state = 0xFF) */
    uint32_t total_size;
    flash_geometry_t geo;
    virt_nor_config_t config;

    /* Statistics */
    uint64_t read_count;
    uint64_t program_count;
    uint64_t erase_count;
    uint64_t sync_count;
    uint32_t *erase_cycles;     /* Per-block erase cycle counts */

    /* Fault injection state */
    bool power_lost;            /* Power loss occurred */
    uint32_t op_counter;        /* Operation counter for power loss timing */
    uint32_t power_loss_threshold;
    bool restart_pending;       /* Needs restart */

    /* Program failure tracking */
    bool program_failed;
    bool erase_failed;
} virt_nor_t;

/* ---- Virtual NOR API ---- */

/* Initialize a virtual NOR device */
flash_result_t virt_nor_init(virt_nor_t *nor, const virt_nor_config_t *config);

/* Destroy/free resources */
void virt_nor_destroy(virt_nor_t *nor);

/* Get flash device handle (ops wired to this nor). Caller provides the dev storage. */
flash_result_t virt_nor_get_dev(virt_nor_t *nor, flash_dev_t *dev);

/* Simulate power loss */
void virt_nor_power_loss(virt_nor_t *nor);

/* Simulate restart (clears power_lost flag, keeps data) */
void virt_nor_restart(virt_nor_t *nor);

/* Reset to erased state */
void virt_nor_reset(virt_nor_t *nor);

/* Get statistics */
uint64_t virt_nor_read_count(const virt_nor_t *nor);
uint64_t virt_nor_program_count(const virt_nor_t *nor);
uint64_t virt_nor_erase_count(const virt_nor_t *nor);
uint64_t virt_nor_sync_count(const virt_nor_t *nor);
uint32_t virt_nor_erase_cycles(const virt_nor_t *nor, uint32_t block_offset);

/* Configure fault injection */
void virt_nor_set_fail_program(virt_nor_t *nor, bool fail);
void virt_nor_set_fail_erase(virt_nor_t *nor, bool fail);
void virt_nor_set_worn_block(virt_nor_t *nor, uint32_t block_offset);
void virt_nor_set_failed_block(virt_nor_t *nor, uint32_t block_offset);
void virt_nor_set_power_loss_at(virt_nor_t *nor, uint32_t threshold);

/* Check if power was lost */
bool virt_nor_power_was_lost(const virt_nor_t *nor);

#endif /* BHARAT_STORAGE_VIRT_NOR_H */
