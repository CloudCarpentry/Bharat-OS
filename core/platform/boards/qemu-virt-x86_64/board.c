#include "board/qemu-virt-x86_64/board.h"
#include "hal/hal.h"
#include "hal/hal_secure_boot.h"

/* Firmware discovery lowers the CPU count to what the machine has. */
static const bharat_boot_policy_t g_qemu_x86_64_policy = {
    .security_level = BHARAT_BOOT_SECURITY_MEASURED,
    .perf_mode = BHARAT_BOOT_PERF_FAST,
    .timer_tick_hz = 1000U,
    .smp_target_cores = 4U,
    .enable_zswap = 1U,
    .enable_ai_governor = 1U,
};

const bharat_boot_policy_t *hal_board_get_boot_policy(void) {
    return &g_qemu_x86_64_policy;
}

void board_init(void) {
    hal_serial_init();
}
