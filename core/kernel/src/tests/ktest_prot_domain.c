#include "../../include/tests/ktest.h"
#include "../../include/mm/prot_domain.h"
#include "../../include/arch/arch_caps.h"
#include "../../include/hal/hal.h"
#include "../../include/hal/hal_pt.h"

#include "../../include/hal/hal_mpu.h"
#include "../../include/mm.h"
#include "bharat_config.h"
#include "../../include/trap/usercopy.h"

static int mock_program_region(uint32_t region_id, phys_addr_t base, size_t size, uint32_t flags) {
    (void)region_id; (void)base; (void)size; (void)flags;
    return 0;
}
static int mock_disable_region(uint32_t region_id) {
    (void)region_id;
    return 0;
}
static const hal_mpu_caps_t mock_caps = {
    .max_regions = 16,
    .supports_subregions = false,
    .requires_power_of_two_size = false,
    .min_region_alignment = 32
};
static const hal_mpu_caps_t* mock_get_caps(void) {
    return &mock_caps;
}
static hal_mpu_ops_t mock_mpu_ops = {
    .program_region = mock_program_region,
    .disable_region = mock_disable_region,
    .get_caps = mock_get_caps
};

static bool test_prot_domain_create_destroy(void) {
    hal_mpu_ops_t *old_ops = active_hal_mpu;
    if (!active_hal_mpu) {
        hal_mpu_register_ops(&mock_mpu_ops);
    }

    prot_domain_t* domain = NULL;
    int pd_err = prot_domain_create(&domain);
    KTEST_ASSERT(pd_err == K_OK && domain != NULL, "prot_domain_create should succeed");

    arch_caps_t caps = arch_get_caps();
    if (arch_caps_test(caps, ARCH_CAP_MMU_FULL)) {
        KTEST_ASSERT(domain->mode == PROT_MODE_MMU_FULL, "Profile matches PROT_MODE_MMU_FULL");
    } else if (arch_caps_test(caps, ARCH_CAP_MMU_LITE)) {
        KTEST_ASSERT(domain->mode == PROT_MODE_MMU_LITE, "Profile matches PROT_MODE_MMU_LITE");
    } else if (arch_caps_test(caps, ARCH_CAP_MPU_ONLY)) {
        KTEST_ASSERT(domain->mode == PROT_MODE_MPU_ONLY, "Profile matches PROT_MODE_MPU_ONLY");
    } else {
        KTEST_ASSERT(domain->mode == PROT_MODE_NONE, "Profile matches PROT_MODE_NONE");
    }

    prot_domain_destroy(domain);
    active_hal_mpu = old_ops;
    return true;
}

static bool test_mpu_exhaustion(void) {
    arch_caps_t caps = arch_get_caps();
    if (!arch_caps_test(caps, ARCH_CAP_MPU_ONLY)) {
        return true; // Skip if not MPU
    }

    hal_mpu_ops_t *old_ops = active_hal_mpu;
    if (!active_hal_mpu) {
        hal_mpu_register_ops(&mock_mpu_ops);
    }

    prot_domain_t* domain = NULL;
    int pd_err = prot_domain_create(&domain);
    KTEST_ASSERT(pd_err == K_OK && domain != NULL, "Domain create failed");

    /* A domain holds at most 16, and the hardware may have fewer. */
    uint32_t hardware_regions = active_hal_mpu->get_caps()->max_regions;
    int expected = hardware_regions < 16U ? (int)hardware_regions : 16;
    int i = 0;
    while(1) {
        int ret = prot_domain_map_region(domain, i * 4096, i * 4096, 4096, 0);
        if (ret < 0) {
            KTEST_ASSERT(i == expected, "MPU should exhaust exactly at its number of regions");
            break;
        }
        i++;
    }
    prot_domain_destroy(domain);
    active_hal_mpu = old_ops;
    return true;
}

static bool test_mpu_unsupported_hardware(void) {
    arch_caps_t caps = arch_get_caps();
    if (!arch_caps_test(caps, ARCH_CAP_MPU_ONLY)) {
        return true; // Skip if not MPU
    }

    // Save state
    hal_mpu_ops_t *old_ops = active_hal_mpu;

    // Simulate unsupported hardware by nullifying active_hal_mpu
    active_hal_mpu = NULL;

    prot_domain_t* domain = NULL;
    int pd_err = prot_domain_create(&domain);
    KTEST_ASSERT(pd_err != K_OK || domain->mode == PROT_MODE_NONE, "Creation should fail or fallback to NONE without MPU hardware");

    if (domain) {
        prot_domain_destroy(domain);
    }
    active_hal_mpu = old_ops;
    return true;
}

static bool test_mpu_invalid_alignment(void) {
    arch_caps_t caps = arch_get_caps();
    if (!arch_caps_test(caps, ARCH_CAP_MPU_ONLY)) {
        return true; // Skip if not MPU
    }

    hal_mpu_ops_t *old_ops = active_hal_mpu;
    if (!active_hal_mpu) {
        hal_mpu_register_ops(&mock_mpu_ops);
    }

    prot_domain_t* domain = NULL;
    int pd_err = prot_domain_create(&domain);
    KTEST_ASSERT(pd_err == K_OK && domain != NULL, "Domain create failed");

    int ret = prot_domain_map_region(domain, 0x1000, 0x1000, 15, 0); // Not power of two / aligned
    KTEST_ASSERT(ret < 0, "Map region with invalid size/alignment should fail");

    prot_domain_destroy(domain);
    active_hal_mpu = old_ops;
    return true;
}

static int mock_fail_program_region(uint32_t region_id, phys_addr_t base, size_t size, uint32_t flags) {
    (void)region_id; (void)base; (void)size; (void)flags;
    return K_ERR_UNSUPPORTED;
}

static bool test_mpu_failed_activation(void) {
    arch_caps_t caps = arch_get_caps();
    if (!arch_caps_test(caps, ARCH_CAP_MPU_ONLY)) {
        return true; // Skip if not MPU
    }

    hal_mpu_ops_t *old_ops = active_hal_mpu;

    hal_mpu_ops_t fail_ops = {
        .program_region = mock_fail_program_region,
        .disable_region = mock_disable_region,
        .get_caps = mock_get_caps
    };

    hal_mpu_register_ops(&fail_ops);

    prot_domain_t* domain = NULL;
    int pd_err = prot_domain_create(&domain);
    KTEST_ASSERT(pd_err == K_OK && domain != NULL, "Domain create failed");

    int ret = prot_domain_map_region(domain, 0x1000, 0x1000, 4096, 0);
    KTEST_ASSERT(ret == 0, "Map region 1 failed");

    ret = prot_domain_activate(domain);
    KTEST_ASSERT(ret != K_OK, "Activation should fail when programming hardware fails");

    prot_domain_destroy(domain);
    active_hal_mpu = old_ops;
    return true;
}

static bool test_mpu_overlap(void) {
    arch_caps_t caps = arch_get_caps();
    if (!arch_caps_test(caps, ARCH_CAP_MPU_ONLY)) {
        return true; // Skip if not MPU
    }

    hal_mpu_ops_t *old_ops = active_hal_mpu;
    if (!active_hal_mpu) {
        hal_mpu_register_ops(&mock_mpu_ops);
    }

    prot_domain_t* domain = NULL;
    int pd_err = prot_domain_create(&domain);
    KTEST_ASSERT(pd_err == K_OK && domain != NULL, "Domain create failed");

    int ret = prot_domain_map_region(domain, 0x2000, 0x2000, 0x2000, 0);
    KTEST_ASSERT(ret == 0, "Map region 1 failed");

    ret = prot_domain_map_region(domain, 0x3000, 0x3000, 0x1000, 0);
    KTEST_ASSERT(ret < 0, "Map overlapping region 2 should fail");

    prot_domain_destroy(domain);
    active_hal_mpu = old_ops;
    return true;
}

static bool test_mmu_sparse_mapping(void) {
    arch_caps_t caps = arch_get_caps();
    if (!arch_caps_test(caps, ARCH_CAP_MMU_FULL)) {
        return true; // Skip if not MMU
    }

    prot_domain_t* domain = NULL;
    int pd_err = prot_domain_create(&domain);
    KTEST_ASSERT(pd_err == K_OK && domain != NULL, "Domain create failed");

    // Test 1: Map low VA
    uintptr_t low_vaddr = 0x40000000U; // 1 GiB
    int ret = prot_domain_map_region(domain, low_vaddr, 0x10000000, 4096, HAL_PT_FLAG_READ);
    KTEST_ASSERT(ret == 0, "Low VA mapping failed");

#if __SIZEOF_POINTER__ == 4
    uintptr_t high_vaddr = 0x60000000U;
    uintptr_t very_high_vaddr = 0x70000000U;
#else
    uintptr_t high_vaddr = 0x0000002000000000ULL;
    uintptr_t very_high_vaddr = 0x0000003F00000000ULL;
#endif

    // Test 2: Map sparse high lower-half VA
    ret = prot_domain_map_region(domain, high_vaddr, 0x80000000, 4096, HAL_PT_FLAG_READ);
    KTEST_ASSERT(ret == 0, "Sparse high VA mapping failed");

    // Test 3: Map two sparse VAs far apart
    ret = prot_domain_map_region(domain, very_high_vaddr, 0x90000000, 4096, HAL_PT_FLAG_READ);
    KTEST_ASSERT(ret == 0, "Very high sparse VA mapping failed");

    // Test 4: Query and verify
    uintptr_t paddr = 0;
    ret = prot_domain_query_region(domain, high_vaddr, &paddr, NULL);
    KTEST_ASSERT(ret == 0, "Sparse query failed");
    KTEST_ASSERT(paddr == 0x80000000, "Sparse query address mismatch");

    ret = prot_domain_query_region(domain, very_high_vaddr, &paddr, NULL);
    KTEST_ASSERT(ret == 0, "Very high sparse query failed");
    KTEST_ASSERT(paddr == 0x90000000, "Very high sparse query address mismatch");

    // Test 5: Unmap and Verify
    ret = prot_domain_unmap_region(domain, high_vaddr, 4096);
    KTEST_ASSERT(ret == 0, "Unmap sparse VA failed");
    ret = prot_domain_query_region(domain, high_vaddr, &paddr, NULL);
    KTEST_ASSERT(ret != 0, "Query after unmap should fail");

    // Test 6: Protect sparse VA
    ret = prot_domain_protect_region(domain, very_high_vaddr, 4096, HAL_PT_FLAG_READ | HAL_PT_FLAG_WRITE);
    KTEST_ASSERT(ret == 0, "Protect sparse VA failed");
    uint32_t flags = 0;
    ret = prot_domain_query_region(domain, very_high_vaddr, &paddr, &flags);
    KTEST_ASSERT(ret == 0, "Query after protect failed");
    KTEST_ASSERT(flags & HAL_PT_FLAG_WRITE, "Protect flags not updated");

    // Test 6.1: Remap sparse VA
    ret = prot_domain_map_region(domain, very_high_vaddr, 0xA0000000, 4096, HAL_PT_FLAG_READ);
    KTEST_ASSERT(ret == 0, "Remap sparse VA failed");
    ret = prot_domain_query_region(domain, very_high_vaddr, &paddr, &flags);
    KTEST_ASSERT(ret == 0, "Query after remap failed");
    KTEST_ASSERT(paddr == 0xA0000000, "Remap address mismatch");

    // Test 7: Reject non-canonical / kernel boundary VA
#if __SIZEOF_POINTER__ == 4
    uintptr_t non_canonical = 0xF0000000U;
#else
    uintptr_t non_canonical = 0x0000800000000000ULL;
#endif
    ret = prot_domain_map_region(domain, non_canonical, 0x10000000, 4096, HAL_PT_FLAG_READ);
    KTEST_ASSERT(ret != 0, "Non-canonical mapping should be rejected");

    // Test 8: Reject unmapped unprotect/unmap
    ret = prot_domain_unmap_region(domain, (uintptr_t)0x0000001234567000ULL, 4096);
    KTEST_ASSERT(ret != 0, "Unmap of unmapped region should fail");

    prot_domain_destroy(domain);
    return true;
}

static bool test_prot_none_fail_fast(void) {
    arch_caps_t caps = arch_get_caps();
    if (arch_caps_test(caps, ARCH_CAP_MMU_FULL) || arch_caps_test(caps, ARCH_CAP_MMU_LITE) || arch_caps_test(caps, ARCH_CAP_MPU_ONLY)) {
        return true; // Skip if supported
    }

    prot_domain_t* domain = NULL;
    int pd_err = prot_domain_create(&domain);
    KTEST_ASSERT(pd_err == K_OK && domain != NULL, "Domain create failed");

    int ret = prot_domain_map_region(domain, 0x10000000, 0x80000000, 4096, 0);
    KTEST_ASSERT(ret == -1, "Mapping on PROT_MODE_NONE should always fail explicitly with ERR_NOT_SUPPORTED");

    prot_domain_destroy(domain);
    return true;
}

static bool user_can_read(uintptr_t va) {
    uint32_t value;
    return arch_copy_from_user_nofault(&value, (const void *)va, sizeof(value)) == K_OK;
}

static bool user_can_write(uintptr_t va) {
    uint32_t value = 0;
    return arch_copy_to_user_nofault((void *)va, &value, sizeof(value)) == K_OK;
}

static bool check_mpu_enforcement(prot_domain_t *first, prot_domain_t *second,
                                  uintptr_t page, uintptr_t other) {
    static uint32_t kernel_data;
    const uint32_t ro = HAL_PT_FLAG_READ | HAL_PT_FLAG_USER;
    const uint32_t rw = ro | HAL_PT_FLAG_WRITE;

    KTEST_ASSERT(prot_domain_activate(first) == K_OK, "Activation failed");
    KTEST_ASSERT(!user_can_read(page), "User reached memory without a region");
    KTEST_ASSERT(!user_can_read((uintptr_t)&kernel_data), "User reached kernel data");

    /* Every change below has to reach the hardware without another activation. */
    KTEST_ASSERT(prot_domain_map_region(first, page, page, PAGE_SIZE, ro) == K_OK, "Map failed");
    KTEST_ASSERT(user_can_read(page), "User cannot read a readable region");
    KTEST_ASSERT(!user_can_write(page), "User wrote to a read-only region");
    KTEST_ASSERT(prot_domain_protect_region(first, page, PAGE_SIZE, rw) == K_OK, "Protect failed");
    KTEST_ASSERT(user_can_write(page), "User cannot write to a writable region");
    KTEST_ASSERT(prot_domain_unmap_region(first, page, PAGE_SIZE) == K_OK, "Unmap failed");
    KTEST_ASSERT(!user_can_read(page), "User reached a removed region");

    KTEST_ASSERT(prot_domain_map_region(first, page, page, PAGE_SIZE, HAL_PT_FLAG_READ) == K_OK,
                 "Map of a kernel-only region failed");
    KTEST_ASSERT(!user_can_read(page), "User reached a kernel-only region");
    KTEST_ASSERT(prot_domain_protect_region(first, page, PAGE_SIZE, rw) == K_OK, "Protect failed");

    KTEST_ASSERT(prot_domain_map_region(second, other, other, PAGE_SIZE, ro) == K_OK, "Map failed");
    KTEST_ASSERT(!user_can_read(other), "A region of an inactive domain is open");
    KTEST_ASSERT(prot_domain_activate(second) == K_OK, "Second activation failed");
    KTEST_ASSERT(user_can_read(other), "The active domain cannot read its region");
    KTEST_ASSERT(!user_can_read(page), "A region of the previous domain is still open");
    return true;
}

/* Tries accesses with the program's rights on the real protection hardware. */
static bool test_mpu_hardware_enforces(void) {
    if (!arch_caps_test(arch_get_caps(), ARCH_CAP_MPU_ONLY)) {
        return true;
    }
    KTEST_ASSERT(active_hal_mpu != NULL, "This CPU has no usable memory protection unit");

    /* The end of the memory for programs, which no program uses this early. Regions
     * cannot open the kernel's own pages on every MPU. */
    const uintptr_t page = (uintptr_t)BHARAT_USER_IMAGE_BASE + BHARAT_MPU_USER_SIZE - 2U * PAGE_SIZE;
    const uintptr_t other = page + PAGE_SIZE;
    prot_domain_t *first = NULL;
    prot_domain_t *second = NULL;
    bool ok = prot_domain_create(&first) == K_OK &&
              prot_domain_create(&second) == K_OK &&
              check_mpu_enforcement(first, second, page, other);
    if (second) prot_domain_destroy(second);
    if (first) prot_domain_destroy(first);
    if (ok) {
        KTEST_ASSERT(!user_can_read(other), "A destroyed domain left a region open");
    }
    return ok;
}

static int boot_test_mpu_enforcement(void) {
    return test_mpu_hardware_enforces() ? 0 : -1;
}

static ktest_case_t prot_domain_tests[] = {
    {"Protection Domain Create/Destroy", test_prot_domain_create_destroy},
    {"MPU Region Exhaustion", test_mpu_exhaustion},
    {"MPU Region Overlap Rejection", test_mpu_overlap},
    {"MMU Sparse Mapping", test_mmu_sparse_mapping},
    {"PROT_NONE Explicit Failing", test_prot_none_fail_fast},
    {"MPU Unsupported Hardware", test_mpu_unsupported_hardware},
    {"MPU Invalid Alignment", test_mpu_invalid_alignment},
    {"MPU Failed Activation", test_mpu_failed_activation},
    {"MPU Hardware Enforcement", test_mpu_hardware_enforces}
};

void ktest_prot_domain_run(void) {
    ktest_run_suite("Protection Domain Unit Tests", prot_domain_tests,
                    sizeof(prot_domain_tests) / sizeof(prot_domain_tests[0]));
}

static int boot_test_prot_domain(void) {
  if (test_prot_domain_create_destroy() &&
      test_mpu_exhaustion() &&
      test_mpu_overlap() &&
      test_mmu_sparse_mapping() &&
      test_prot_none_fail_fast() &&
      test_mpu_unsupported_hardware() &&
      test_mpu_invalid_alignment() &&
      test_mpu_failed_activation()) {
    return 0; // success
  }
  return -1;
}

REGISTER_BOOT_SELFTEST("prot_domain_basic", "memory", boot_test_prot_domain, BOOT_TEST_STAGE_MEMORY, BOOT_TEST_MANDATORY, 0, true)

/* Needs the trap path, so it runs later than the test above. */
REGISTER_BOOT_SELFTEST("mpu_enforcement", "memory", boot_test_mpu_enforcement, BOOT_TEST_STAGE_RUNTIME, BOOT_TEST_MANDATORY, 0, true)
