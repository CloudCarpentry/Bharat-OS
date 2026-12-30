#include <bharat/uapi/bootstrap/rt_task.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/xip_layout.h>
#include <ipc_user.h>
#include <thread_check.h>
#include "bharat_config.h"

#include <stdint.h>

#define XIP_SRAM_CLAIM_BYTES BH_XIP_SRAM_CLAIM_BYTES(0x1000U, BHARAT_CONFIG_NATIVE_USER_STACK_SIZE)

typedef struct {
    uint32_t init_val;
    uint32_t bss_val;
    uint32_t role;
    uint32_t event_cap;
    uint32_t process_cap;
} xip_sram_state_t;

static const uint32_t g_flash_rodata = 0x464C5348U; /* "FLSH" */

/* Placed at offset 0 of rebased private SRAM (.sdata / .sbss) */
__attribute__((section(".sdata"), used))
static uint32_t g_sdata_init_val = 0x58495031U; /* "XIP1" */
__attribute__((section(".sbss"), used))
static uint32_t g_sbss_zero_val;

static inline volatile xip_sram_state_t *xip_state(void) {
    uintptr_t base = 0U;
    __asm__ volatile("mv %0, gp" : "=r"(base));
    return (volatile xip_sram_state_t *)base;
}

static void report_event(uint32_t type, int32_t status) {
    volatile xip_sram_state_t *st = xip_state();
    const bh_bootstrap_service_event_t event = {
        .version = BH_BOOTSTRAP_SERVICE_ABI,
        .type = type,
        .service_id = st->role,
        .status = status,
    };
    (void)ipc_endpoint_send(st->event_cap, &event, sizeof(event), 0, 0, 0);
}

void xip_demo_main(const bharat_user_startup_t *startup) {
    if (!startup || startup->abi_version != 1U || startup->struct_size != sizeof(*startup)) {
        for (;;) {}
    }

    volatile xip_sram_state_t *st = xip_state();
    uint32_t role = startup->bootstrap.flags;
    uint32_t event_cap = (uint32_t)startup->bootstrap.system_control_endpoint;
    uint32_t process_cap = (uint32_t)startup->bootstrap.self_process_cap;

    /* 1. Verify initialized .sdata and zeroed .sbss in rebased private SRAM before mutating */
    if (st->init_val != 0x58495031U || st->bss_val != 0U) {
        for (;;) {}
    }

    st->role = role;
    st->event_cap = event_cap;
    st->process_cap = process_cap;

    /* 2. Verify actual PC is inside authorized Flash [0x22000000, 0x24000000) */
    uintptr_t pc = 0U;
    __asm__ volatile("auipc %0, 0" : "=r"(pc));
    if (pc < 0x22000000U || pc >= 0x24000000U) {
        report_event(BH_BOOTSTRAP_EVENT_FAILED, -1);
        bh_process_exit(process_cap, -1);
    }

    /* 3. Verify .rodata resides in Flash */
    if ((uintptr_t)&g_flash_rodata < 0x22000000U ||
        (uintptr_t)&g_flash_rodata >= 0x24000000U ||
        g_flash_rodata != 0x464C5348U) {
        report_event(BH_BOOTSTRAP_EVENT_FAILED, -2);
        bh_process_exit(process_cap, -2);
    }

    /* 4. Mutate private SRAM state and verify stack + state are in RAM (>= 0x80000000) */
    volatile uint32_t stack_probe = 0xCAFE0000U ^ role;
    st->init_val += role;
    st->bss_val = role;
    if ((uintptr_t)&stack_probe < 0x80000000U ||
        (uintptr_t)st < 0x80000000U ||
        st->init_val != (0x58495031U + role) ||
        st->bss_val != role) {
        report_event(BH_BOOTSTRAP_EVENT_FAILED, -4);
        bh_process_exit(process_cap, -4);
    }

    /* 5. If role == 1009, intentionally attempt an unauthorized Flash write to verify PMP trap */
    if (role == 1009U) {
        volatile uint32_t *flash_ptr = (volatile uint32_t *)&g_flash_rodata;
        *flash_ptr = 0xDEADBEEFU;
        /* Should have trapped; if we reach here, report failure */
        report_event(BH_BOOTSTRAP_EVENT_FAILED, -5);
        bh_process_exit(process_cap, -5);
    }

    report_event(BH_BOOTSTRAP_EVENT_READY, 0);
    bh_process_exit(process_cap, 0);
}

__attribute__((section(".text.start"), naked, used))
void _start(void) {
    __asm__ volatile(
        "li t0, %0\n"
        "sub gp, sp, t0\n"
        "j xip_demo_main\n"
        :
        : "i"(XIP_SRAM_CLAIM_BYTES)
        : "t0"
    );
}
