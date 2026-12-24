#include "tests/ktest.h"
#include "hal/hal.h"
#include "hal/hal_boot.h"
#include "hal/hal_mpa.h"
#include "console/console_core.h"
#include "arch/arch_caps.h"
#include "mm.h"

#define KPRINT(s) console_write_raw(s, string_length(s))

/* Single-core checks of the active memory-protection backend and the page
 * allocator. They say nothing about cross-core behaviour. */
static int boot_test_mem_local(void) {
    if (!active_mem_protect || !active_mem_protect->cpu_ops.make_table ||
        !active_mem_protect->cpu_ops.map_page || !active_mem_protect->cpu_ops.unmap_page) {
        return BH_BOOT_SELFTEST_SKIPPED;
    }

    phys_addr_t root = active_mem_protect->cpu_ops.make_table(4);
    if (!root) {
        KPRINT("MEM-LOCAL: MAKE_TABLE FAIL\n");
        return -1;
    }
    if (active_mem_protect->cpu_ops.map_page(root, 0x10000000, 0x40000000,
                                             MPA_CAP_WRITE | MPA_CAP_EXEC_PERM) != 0) {
        KPRINT("MEM-LOCAL: MAP FAIL\n");
        return -1;
    }
    if (active_mem_protect->cpu_ops.map_page(root, 0x10000000, 0x40000000,
                                             MPA_CAP_EXEC_PERM) != 0) {
        KPRINT("MEM-LOCAL: PROTECT FAIL\n");
        return -1;
    }
    if (active_mem_protect->cpu_ops.unmap_page(root, 0x10000000, NULL) != 0) {
        KPRINT("MEM-LOCAL: UNMAP FAIL\n");
        return -1;
    }

    phys_addr_t page = mm_alloc_page(0);
    if (!page) {
        KPRINT("MEM-LOCAL: ALLOC FAIL\n");
        return -1;
    }
    mm_free_page(page);

    KPRINT("MEM-LOCAL: PASS\n");
    return 0;
}

/* Cross-core checks need a second online CPU. Remote TLB acknowledgement,
 * remote page free and remote scheduler commands have no end-to-end boot test
 * yet, so this names them as untested. Print PASS for one of them only after
 * another CPU has done the work and replied. */
static int boot_test_smp_runtime(void) {
    if (bh_smp_get_online_core_count() < 2U) {
        KPRINT("SMP: RUNTIME NOT_RUN (one CPU online)\n");
        return BH_BOOT_SELFTEST_SKIPPED;
    }

    KPRINT("SMP: SECONDARY CPUS ONLINE\n");
    KPRINT("SMP: NOT_TESTED tlb_ack remote_free remote_sched_cmd\n");
    return 0;
}

REGISTER_BOOT_SELFTEST("mem_local_test", "memory", boot_test_mem_local, BOOT_TEST_STAGE_RUNTIME, BOOT_TEST_MANDATORY, ARCH_CAP_MMU_FULL, true)
REGISTER_BOOT_SELFTEST("smp_runtime_test", "smp", boot_test_smp_runtime, BOOT_TEST_STAGE_RUNTIME, BOOT_TEST_MANDATORY, ARCH_CAP_SMP, true)
