#include "hal/hal_boot.h"

// Global boot info specific to RISC-V
static bharat_boot_info_t g_riscv64_boot_info;

bharat_boot_info_t* hal_boot_get_info(void) {
    return &g_riscv64_boot_info;
}
