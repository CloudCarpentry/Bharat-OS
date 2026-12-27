if(BHARAT_ENABLE_SUBSYS_WINDOWS)
    add_library(bharatos_personality_windows STATIC
        win_compat.c
        windows_syscall.c
        windows_process.c
        windows_handle.c
        windows_thread.c
        windows_sync.c
        windows_teb_peb.c
    )
    target_include_directories(bharatos_personality_windows PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/core/personalities/abi/windows/include
        ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_SOURCE_DIR}/core/services/core/subsysmgr/include
        ${CMAKE_SOURCE_DIR}/interface/include
    )
    target_link_libraries(bharatos_personality_windows
        PRIVATE bharat_kernel_buildopts
        PUBLIC bharatos_personality_abi_windows bharat_freestanding bharat_generated_includes
    )
endif()
