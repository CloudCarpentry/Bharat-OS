#include "hal/hal_boot.h"

static bharat_boot_info_t g_riscv32_boot_info;

bharat_boot_info_t *hal_boot_get_info(void) {
    return &g_riscv32_boot_info;
}
