add_library(k_cap OBJECT
    cap_access.c
    cap_copies.c
    cap_cspace.c
    cap_dispatch.c
    cap_remote.c
    cap_smp_check.c
    cap_revoke.c
    cap_same_object.c
    cap_policy.c
)

target_include_directories(k_cap PRIVATE ../../include ${BHARAT_GENERATED_INCLUDE_DIR} ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/include ${CMAKE_SOURCE_DIR}/core/lib/cap/include ${BHARAT_BOOT_INCLUDE_DIR})
target_link_libraries(k_cap PRIVATE bharat_freestanding bharat_kernel_buildopts)
