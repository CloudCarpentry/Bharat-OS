/* SPDX-License-Identifier: MIT */
/*
 * The display of the QEMU virt boards that start with a device tree (ARM and RISC-V, 32 and 64 bit).
 *
 * QEMU's bochs-display and VGA are PCI devices with a linear framebuffer. This finds the first
 * one, gives it addresses, sets the mode that its monitor asks for, and hands the framebuffer
 * over. It draws nothing (ADR-035).
 */
#include "bharat/display/display_caps.h"
#include "display/edid.h"
#include "hal/hal.h"
#include "hal/hal_discovery.h"
#include "boot/boot_info.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SCAN_BUSES 4U
#define DEVICES_ON_BUS 32U

/* 32-bit registers of the PCI configuration space, by index */
#define PCI_COMMAND 1U
#define PCI_BAR0 4U
#define PCI_BAR2 6U
#define PCI_MEMORY_AND_MASTER 0x06U
#define BAR_ADDRESS 0xFFFFFFF0U

#define FRAMEBUFFER_SIZE_IF_UNKNOWN 0x1000000U
#define CONTROL_SIZE_IF_UNKNOWN 0x1000U
#define BAR_SIZE_LIMIT 0x10000000U

/* The control registers: the EDID of the monitor, then the Bochs VBE registers */
#define VBE_REGISTERS 0x500U
#define VBE_XRES 1U
#define VBE_YRES 2U
#define VBE_BPP 3U
#define VBE_ENABLE 4U
#define VBE_ENABLED_LINEAR 0x41U

#define BYTES_PER_PIXEL 4U
#define DEFAULT_WIDTH 1024U
#define DEFAULT_HEIGHT 768U
#define SMALLEST_SIDE 64U

typedef struct {
    uint64_t bus;
    uint64_t cpu;
    uint64_t size;
} pci_window_t;

static void say(const char *name, uint64_t value) {
    hal_serial_write("BHARAT_DISPLAY:");
    hal_serial_write(name);
    hal_serial_write("=");
    hal_serial_write_hex(value);
    hal_serial_write("\n");
}

static void fail(const char *why) {
    hal_serial_write("BHARAT_DISPLAY:FAIL=");
    hal_serial_write(why);
    hal_serial_write("\n");
}

static bool is_display(uint32_t vendor_and_device) {
    const uint32_t vendor = vendor_and_device & 0xFFFFU;
    return vendor == 0x1234U || (vendor == 0x1B36U && (vendor_and_device >> 16) == 0x0100U);
}

static volatile uint32_t *find_display(uintptr_t config, uint64_t config_size) {
    for (uint32_t index = 0; index < SCAN_BUSES * DEVICES_ON_BUS; ++index) {
        const uint64_t offset = (uint64_t)index << 15; /* 32 devices with 8 functions of 4 KiB */
        if (offset >= config_size) break;
        volatile uint32_t *device = (volatile uint32_t *)(config + (uintptr_t)offset);
        if (is_display(device[0])) return device;
    }
    return NULL;
}

static uint32_t bar_size(volatile uint32_t *bar, uint32_t if_unknown) {
    const uint32_t before = *bar;
    *bar = 0xFFFFFFFFU;
    const uint32_t size = ~(*bar & BAR_ADDRESS) + 1U;
    *bar = before;
    return size == 0U || size > BAR_SIZE_LIMIT ? if_unknown : size;
}

static bool inside_window(const pci_window_t *window, uint64_t bus, uint64_t size) {
    return bus >= window->bus && size <= window->size && bus - window->bus <= window->size - size;
}

static bool overlaps_ram(const system_discovery_t *discovery, uint64_t base, uint64_t size) {
    for (uint32_t i = 0; i < discovery->topology.mem_region_count; ++i) {
        const uint64_t ram = discovery->topology.mem_regions[i].base;
        if (base < ram + discovery->topology.mem_regions[i].size && ram < base + size) return true;
    }
    return false;
}

static bool fits(uint32_t width, uint32_t height, uint32_t memory) {
    return (uint64_t)width * height * BYTES_PER_PIXEL <= memory;
}

/* The mode is what the monitor asks for, if the memory of the display holds it */
static bool choose_size(uintptr_t control, uint32_t memory, uint32_t *width, uint32_t *height) {
    uint8_t edid[BH_EDID_BLOCK_SIZE];
    for (uint32_t i = 0; i < sizeof(edid); ++i) edid[i] = ((volatile const uint8_t *)control)[i];
    if (bh_edid_preferred_size(edid, width, height) && *width >= SMALLEST_SIDE && *height >= SMALLEST_SIDE &&
        fits(*width, *height, memory)) return true;
    *width = DEFAULT_WIDTH;
    *height = DEFAULT_HEIGHT;
    return fits(DEFAULT_WIDTH, DEFAULT_HEIGHT, memory);
}

static void find_boot_video(system_discovery_t *discovery) {
    if (discovery->boot_video.valid) return;
    if (discovery->pci_host_count == 0U || discovery->pci_hosts[0].ecam_base == 0U ||
        discovery->pci_hosts[0].mmio32_size == 0U) {
        fail("NO_PCI_HOST");
        return;
    }
    const pci_host_desc_t *host = &discovery->pci_hosts[0];
    const pci_window_t window = {.bus = host->mmio32_pci_base, .cpu = host->mmio32_base, .size = host->mmio32_size};

    uint64_t config_size = (uint64_t)(SCAN_BUSES * DEVICES_ON_BUS) << 15;
    if (host->ecam_size != 0U && host->ecam_size < config_size) config_size = host->ecam_size;
    /* A 32-bit CPU cannot reach a configuration space above 4 GiB */
    if (host->ecam_base > UINTPTR_MAX - config_size) {
        fail("ECAM_OUT_OF_REACH");
        return;
    }
    uintptr_t config = 0;
    if (bh_display_map_mmio(host->ecam_base, (size_t)config_size, &config) != 0) {
        fail("ECAM_MAP");
        return;
    }
    volatile uint32_t *device = find_display(config, config_size);
    if (device == NULL) {
        fail("NOT_FOUND");
        return;
    }

    const uint32_t memory = bar_size(&device[PCI_BAR0], FRAMEBUFFER_SIZE_IF_UNKNOWN);
    const uint32_t control_size = bar_size(&device[PCI_BAR2], CONTROL_SIZE_IF_UNKNOWN);
    uint32_t memory_bus = device[PCI_BAR0] & BAR_ADDRESS;
    uint32_t control_bus = device[PCI_BAR2] & BAR_ADDRESS;
    if (memory_bus == 0U) {
        /* Bus address zero means disabled, even where the window starts there: skip one slot */
        memory_bus = window.bus == 0U ? memory : (uint32_t)window.bus;
        device[PCI_BAR0] = memory_bus;
    }
    if (control_bus == 0U) {
        control_bus = (memory_bus + memory + control_size - 1U) & ~(control_size - 1U);
        device[PCI_BAR2] = control_bus;
    }
    device[PCI_COMMAND] |= PCI_MEMORY_AND_MASTER;

    if (!inside_window(&window, memory_bus, memory) || !inside_window(&window, control_bus, control_size)) {
        fail("BAR_ALLOC_OUT_OF_BOUNDS");
        return;
    }
    const uint64_t memory_phys = window.cpu + (memory_bus - window.bus);
    const uint64_t control_phys = window.cpu + (control_bus - window.bus);
    if (overlaps_ram(discovery, memory_phys, memory) || overlaps_ram(discovery, control_phys, control_size)) {
        fail("BAR_ALLOC_RAM_OVERLAP");
        return;
    }
    say("BAR0", memory_phys);
    say("BAR2", control_phys);

    uintptr_t control = 0;
    uintptr_t framebuffer = 0;
    if (bh_display_map_mmio(control_phys, control_size, &control) != 0 ||
        bh_display_map_mmio(memory_phys, memory, &framebuffer) != 0) {
        fail("MAP");
        return;
    }

    uint32_t width;
    uint32_t height;
    if (!choose_size(control, memory, &width, &height)) {
        fail("MEMORY_TOO_SMALL");
        return;
    }
    volatile uint16_t *vbe = (volatile uint16_t *)(control + VBE_REGISTERS);
    vbe[VBE_ENABLE] = 0U;
    vbe[VBE_XRES] = (uint16_t)width;
    vbe[VBE_YRES] = (uint16_t)height;
    vbe[VBE_BPP] = BYTES_PER_PIXEL * 8U;
    vbe[VBE_ENABLE] = VBE_ENABLED_LINEAR;

    discovery->boot_video.phys_addr = memory_phys;
    discovery->boot_video.virt_addr = framebuffer;
    discovery->boot_video.width = width;
    discovery->boot_video.height = height;
    discovery->boot_video.stride_bytes = width * BYTES_PER_PIXEL;
    discovery->boot_video.size = width * height * BYTES_PER_PIXEL;
    discovery->boot_video.format = PIXEL_FORMAT_ARGB8888;
    discovery->boot_video.valid = true;

    /* kernel_boot.c starts the screen from the console of the boot information */
    extern const boot_info_t *g_boot_info;
    if (g_boot_info) {
        boot_info_t *boot = (boot_info_t *)g_boot_info;
        boot->console.type = BOOT_CONSOLE_FRAMEBUFFER;
        boot->console.fb_phys_base = memory_phys;
        boot->console.fb_width = width;
        boot->console.fb_height = height;
        boot->console.fb_pitch = width * BYTES_PER_PIXEL;
        boot->console.fb_bpp = BYTES_PER_PIXEL * 8U;
    }
    say("WIDTH", width);
    say("HEIGHT", height);
    hal_serial_write("BHARAT_DISPLAY:READY\n");
}

/* The screen that the board has now, or NULL */
static const boot_video_handoff_t *boot_video(void) {
    system_discovery_t *discovery = hal_get_system_discovery();
    if (discovery == NULL) return NULL;
    find_boot_video(discovery);
    const boot_video_handoff_t *video = &discovery->boot_video;
    if (!video->valid || video->phys_addr == 0U || video->width == 0U || video->height == 0U ||
        video->stride_bytes == 0U || video->size < (uint64_t)video->height * video->stride_bytes) return NULL;
    return video;
}

int machine_get_display_caps(machine_display_caps_t *out) {
    if (!out) return -1;
    const boot_video_handoff_t *video = boot_video();
    *out = (machine_display_caps_t){.irq = -1};
    if (video == NULL) return 0;
    out->display_present = true;
    out->boot_gui_allowed = true;
    out->firmware_fb_possible = true;
    out->early_simplefb_possible = true;
    out->mmio_base = video->phys_addr;
    out->mmio_size = video->size;
    out->max_width = video->width;
    out->max_height = video->height;
    return 0;
}

int machine_probe_boot_video(display_probe_result_t *out, boot_video_handoff_t *video) {
    if (!out) return -1;
    const boot_video_handoff_t *found = boot_video();
    *out = (display_probe_result_t){.path = BOOT_VIDEO_PATH_NONE};
    if (video) video->valid = false;
    if (found == NULL) return 0;
    out->usable = true;
    out->path = BOOT_VIDEO_PATH_FIRMWARE_FB;
    out->quality_score = 90;
    out->early_usable = true;
    out->requires_takeover = true;
    if (video) *video = *found;
    return 0;
}
