#include "hal/hal.h"
#include "hal/hal_irq.h"
#include "hal/hal_timer.h"
#include "console/console_core.h"
#include "rt/rt_sync.h"
#include "thejas32_irq.h"
#include <stdint.h>

void kernel_main(uint32_t hart_id, uint32_t dtb_ptr) {
    (void)hart_id;
    (void)dtb_ptr;

    hal_init();
    hal_irq_init_boot();
    hal_timer_init();
    thejas32_cpu_enable_global_irq();

    console_write_raw("BOOT: kernel_main reached (Bharat-OS Native RT / ARIES v3.0)\n", 61U);
    console_write_raw("[TRUSTED-RT] Mode: M-mode static trusted (no hardware PMP/MMU isolation)\n", 73U);

    bh_rt_sched_init();
    bh_rt_print_memory_report();

    int rc = bh_aries_app_main();
    if (rc == 0) {
        console_write_raw("SCENARIO_COMPLETE: PASS\n", 24U);
    } else {
        console_write_raw("SCENARIO_COMPLETE: FAIL\n", 24U);
    }

    for (;;) {
        __asm__ volatile("wfi");
    }
}
