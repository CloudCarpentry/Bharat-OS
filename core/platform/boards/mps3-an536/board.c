#include "an536.h"

#include "bharat_config.h"
#include "boot/boot_info.h"
#include "hal/hal.h"
#include "hal/hal_board.h"
#include "hal/hal_secure_boot.h"
#include "platform/device_profile.h"

#define GICR_FRAME_SIZE 0x20000U
#define GICR_TYPER      0x0008U
#define GICR_TYPER_LAST (1U << 4)
/* The real board needs a build for one core: its shared memory has no exclusive access. */
#define AN536_MAX_CPUS  (MAX_SUPPORTED_CORES < 2 ? 1U : 2U)

/* Header of each entry in the package (tools/package/packager.py) */
#define PACKAGE_MAGIC       0xB4A2D1A5U
#define PACKAGE_OFFSET_WORD 4U
#define PACKAGE_SIZE_WORD   5U
#define PACKAGE_LIMIT       0x01000000U

static const bharat_boot_policy_t g_an536_policy = {
    .security_level = BHARAT_BOOT_SECURITY_ENFORCED,
    .perf_mode = BHARAT_BOOT_PERF_FAST,
    .timer_tick_hz = 500U,
    .smp_target_cores = AN536_MAX_CPUS,
};

static const platform_device_profile_t g_device_profile = {
    .boot_console = {
        .driver_name = "cmsdk_uart",
        .base_address = AN536_UART_BASE,
        .reg_width = 4,
        .input_clock_hz = AN536_UART_CLOCK,
        .baud_rate = 115200,
    },
    .has_uart = true,
};

const bharat_boot_policy_t *hal_board_get_boot_policy(void) {
    return &g_an536_policy;
}

const platform_device_profile_t *platform_get_device_profile(void) {
    return &g_device_profile;
}

void board_init(void) {
    hal_serial_init();
}

/* Total size of the package at base; zero when there is none. */
static uint32_t package_size(uintptr_t base) {
    uint32_t size = 0U;
    while (size < PACKAGE_LIMIT) {
        const uint8_t *entry = (const uint8_t *)(base + size);
        uint32_t word[PACKAGE_SIZE_WORD + 1U];
        for (uint32_t i = 0; i < sizeof(word); ++i) {
            ((uint8_t *)word)[i] = entry[i];
        }
        if (word[0] != PACKAGE_MAGIC || word[PACKAGE_OFFSET_WORD] > PACKAGE_LIMIT ||
            word[PACKAGE_SIZE_WORD] > PACKAGE_LIMIT - word[PACKAGE_OFFSET_WORD]) {
            break;
        }
        size += word[PACKAGE_OFFSET_WORD] + word[PACKAGE_SIZE_WORD];
    }
    return size;
}

void board_describe_boot(boot_info_t *boot) {
    boot_info_add_mem_region(boot, AN536_RAM_BASE, AN536_RAM_SIZE, BOOT_MEM_USABLE);
    uint32_t size = package_size(AN536_MODULE_BASE);
    if (size != 0U) {
        boot_info_add_module(boot, AN536_MODULE_BASE, size, "initrd");
    }
}

void board_describe_hardware(system_discovery_t *discovery) {
    system_topology_t *topology = &discovery->topology;
    topology->mem_regions[0] = (mem_topology_t){
        .base = AN536_RAM_BASE, .size = AN536_RAM_SIZE, .type = HAL_MEM_RAM};
    topology->mem_region_count = 1U;

    /* The interrupt controller has one redistributor for each core. */
    uint32_t cpus = 0U;
    bool last = false;
    while (!last && cpus < AN536_MAX_CPUS) {
        uintptr_t typer = AN536_GICR_BASE + cpus * GICR_FRAME_SIZE + GICR_TYPER;
        last = (*(volatile uint32_t *)typer & GICR_TYPER_LAST) != 0U;
        topology->cpus[cpus] =
            (cpu_topology_t){.cpu_id = cpus, .hw_id = cpus, .is_bsp = cpus == 0U};
        ++cpus;
    }
    topology->cpu_count = cpus;

    discovery->irq_ctrls[0] = (irq_controller_desc_t){
        .type = IRQ_CTRL_GICV3, .base = AN536_GICD_BASE, .aux_base = AN536_GICR_BASE};
    discovery->irq_ctrl_count = 1U;
    discovery->timers[0] = (timer_desc_t){
        .type = TIMER_ARM_GENERIC,
        .frequency = AN536_UART_CLOCK, /* only used when the CPU does not say */
    };
    discovery->timer_count = 1U;
}
