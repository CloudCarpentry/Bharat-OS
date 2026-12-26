/* The boot screen leaves the kernel once, and only for a caller that can take it. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "bharat/display/boot_video.h"
#include "console/console_core.h"
#include "display/display_handoff.h"
#include "mm.h"
#include "syscall/usercopy.h"
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/display/display_v2.h>

#define SCREEN 0xFD000000ULL
#define CAP 0x10005U

static boot_video_handoff_t g_video;
static bool g_has_video;
static uint64_t g_ram_page; /* a physical address that is ordinary memory */
static bool g_grant_fails, g_copy_fails;
static uint32_t g_grants, g_revokes, g_quiesced, g_flags;
static capability_table_t g_table;

const boot_video_handoff_t *boot_gui_get_handoff(void) { return g_has_video ? &g_video : NULL; }
int boot_video_validate(const boot_video_handoff_t *in) { return in->valid ? 0 : -1; }
void console_quiesce_framebuffer_sinks(void) { ++g_quiesced; }

page_t *phys_to_page(phys_addr_t physical) {
    static page_t page;
    return physical == g_ram_page ? &page : NULL;
}

int cap_table_grant_scoped(capability_table_t *table, cap_type_t type, uint64_t object_ref,
                           uint32_t scope_id, cap_rights_mask_t rights, uint32_t *out) {
    assert(table == &g_table && type == CAP_TYPE_MEMORY && object_ref == SCREEN);
    assert(scope_id == 1024U * 768U * 4U && rights == (CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DELEGATE));
    if (g_grant_fails) return -1;
    ++g_grants;
    *out = CAP;
    return 0;
}

kstatus_t cap_memory_set_flags(capability_table_t *table, uint32_t cap, uint32_t flags) {
    assert(table == &g_table && cap == CAP);
    g_flags = flags;
    return K_OK;
}

int cap_table_revoke(capability_table_t *table, uint32_t cap) {
    assert(table == &g_table && cap == CAP);
    ++g_revokes;
    return 0;
}

bh_status_t bh_copy_to_user(void *to, const void *from, size_t length) {
    if (g_copy_fails) return BH_ERR_FAULT;
    memcpy(to, from, length);
    return BH_OK;
}

kstatus_t bh_status_to_kstatus(bh_status_t status) { return status == BH_OK ? K_OK : K_ERR_FAULT; }

static kstatus_t take(bh_boot_display_t *given) {
    return bh_display_take(&g_table, (uintptr_t)given);
}

int main(void) {
    bh_boot_display_t given = {0};
    assert(take(&given) == K_ERR_NOT_FOUND);

    g_has_video = true;
    assert(take(&given) == K_ERR_NOT_FOUND); /* not valid */
    g_video = (boot_video_handoff_t){.valid = true, .phys_addr = SCREEN, .size = 1024U * 768U * 4U,
        .width = 1024U, .height = 768U, .stride_bytes = 4096U, .format = PIXEL_FORMAT_XRGB8888};

    /* No failure below may use up the only chance */
    g_video.format = PIXEL_FORMAT_MONO_8;
    assert(take(&given) == K_ERR_UNSUPPORTED);
    g_video.format = PIXEL_FORMAT_XRGB8888;
    g_video.phys_addr = SCREEN + 16U;
    assert(take(&given) == K_ERR_ALIGNMENT);
    g_video.phys_addr = SCREEN;
    /* The last page of this screen also holds ordinary memory */
    g_video.stride_bytes = 4092U;
    g_video.height = 767U;
    g_ram_page = SCREEN + 4092ULL * 767ULL;
    assert(take(&given) == K_ERR_UNSUPPORTED);
    g_video.stride_bytes = 4096U;
    g_video.height = 768U;
    g_grant_fails = true;
    assert(take(&given) == K_ERR_NO_RESOURCES);
    g_grant_fails = false;
    g_copy_fails = true;
    assert(take(&given) == K_ERR_FAULT && g_revokes == 1U);
    g_copy_fails = false;
    assert(g_quiesced == 0U);

    assert(take(&given) == K_OK);
    assert(g_quiesced == 1U && g_flags == CAP_MEMORY_FLAG_UNCACHED && g_revokes == 1U);
    assert(given.version == BH_BOOT_DISPLAY_ABI_VERSION && given.struct_size == sizeof(given));
    assert(given.width == 1024U && given.height == 768U && given.stride == 4096U);
    assert(given.format == BH_DISPLAY_FORMAT_XRGB8888 && given.length == 1024U * 768U * 4U);
    assert(given.memory_cap == CAP && given.reserved == 0U);

    const uint32_t grants = g_grants;
    assert(take(&given) == K_ERR_BUSY && g_grants == grants);
    puts("The boot screen is given away once");
    return 0;
}
