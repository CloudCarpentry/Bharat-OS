#include <bharat/libc/build_info.h>
#include <bharat/libc/profile.h>

/* No build date, so that the same source gives the same library */
const bh_libc_build_info_t *bh_libc_get_build_info(void) {
    static const bh_libc_build_info_t info = {
        .version = BH_LIBC_VERSION,
        .build_type = BH_LIBC_BUILD_TYPE,
        .target_arch = BH_LIBC_TARGET_ARCH,
    };
    return &info;
}

const bh_libc_profile_info_t *bh_libc_get_profile_info(void) {
    static const bh_libc_profile_info_t info = {
        .name = BH_LIBC_PROFILE_NAME,
        .memory_model = BH_LIBC_MEMORY_MODEL,
        .execution_profile = BH_LIBC_EXECUTION_PROFILE,
        .device_profile = BH_LIBC_DEVICE_PROFILE,
        .personality = BH_LIBC_PERSONALITY,
    };
    return &info;
}
