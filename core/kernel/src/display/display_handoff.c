#include "display/display_handoff.h"
#include "console/console_core.h"
#include "bharat/display/display_caps.h"
#include "bharat/display/boot_ui_types.h"
#include "kernel.h"
#include "mm.h"
#include "syscall/usercopy.h"
#include "trap/syscall_status.h"
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/display/display_v2.h>

extern const boot_video_handoff_t *boot_gui_get_handoff(void);

/* Written by whichever CPU serves the request, and never cleared once it succeeded */
static bool g_taken;

static uint32_t public_format(pixel_format_t format) {
    switch (format) {
    case PIXEL_FORMAT_XRGB8888: return BH_DISPLAY_FORMAT_XRGB8888;
    case PIXEL_FORMAT_ARGB8888: return BH_DISPLAY_FORMAT_ARGB8888;
    case PIXEL_FORMAT_RGB565: return BH_DISPLAY_FORMAT_RGB565;
    default: return 0U;
    }
}

/* Only whole pages can be mapped, so nothing else may share the pages of the screen. */
static kstatus_t screen_length(const boot_video_handoff_t *screen, uint64_t *out) {
    const uint64_t used = (uint64_t)screen->height * screen->stride_bytes;
    const uint64_t length = (used + PAGE_SIZE - 1U) & ~(uint64_t)(PAGE_SIZE - 1U);
    if ((screen->phys_addr & (PAGE_SIZE - 1U)) != 0U) return K_ERR_ALIGNMENT;
    if (length == 0U || length > UINT32_MAX) return K_ERR_UNSUPPORTED;
    if (length != used && phys_to_page((phys_addr_t)(screen->phys_addr + used)) != NULL)
        return K_ERR_UNSUPPORTED;
    *out = length;
    return K_OK;
}

static kstatus_t give_screen(capability_table_t *table, const boot_video_handoff_t *screen,
                             uintptr_t result) {
    bh_boot_display_t given = {
        .version = BH_BOOT_DISPLAY_ABI_VERSION, .struct_size = sizeof(given),
        .width = screen->width, .height = screen->height, .stride = screen->stride_bytes,
        .format = public_format(screen->format)};
    if (given.format == 0U) return K_ERR_UNSUPPORTED;
    kstatus_t status = screen_length(screen, &given.length);
    if (status != K_OK) return status;
    if (cap_table_grant_scoped(table, CAP_TYPE_MEMORY, screen->phys_addr, (uint32_t)given.length,
                               CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DELEGATE,
                               &given.memory_cap) != 0)
        return K_ERR_NO_RESOURCES;
    /* Nobody can use the capability before this CPU leaves the kernel */
    status = cap_memory_set_flags(table, given.memory_cap, CAP_MEMORY_FLAG_UNCACHED);
    if (status == K_OK)
        status = bh_status_to_kstatus(
            bh_copy_to_user((void *)result, &given, sizeof(given)));
    if (status != K_OK) (void)cap_table_revoke(table, given.memory_cap);
    return status;
}

kstatus_t bh_display_take(capability_table_t *table, uintptr_t result) {
    const boot_video_handoff_t *screen = boot_gui_get_handoff();
    if (screen == NULL || boot_video_validate(screen) != 0) return K_ERR_NOT_FOUND;
    if (__atomic_exchange_n(&g_taken, true, __ATOMIC_ACQ_REL)) return K_ERR_BUSY;
    const kstatus_t status = give_screen(table, screen, result);
    if (status == K_OK) {
        console_quiesce_framebuffer_sinks();
    } else {
        __atomic_store_n(&g_taken, false, __ATOMIC_RELEASE);
    }
    return status;
}
