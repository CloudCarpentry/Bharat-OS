cmake_minimum_required(VERSION 3.20)

if (BHARAT_AUTOMOTIVE_PROFILE)
    bharat_configure_userspace_binary(
        TARGET actuator_mgr_service
        SOURCES
            main.c
            policy.c
            safe_state.c
        LIBS
            bharat_libruntime
            bharat_libipc
            bharat_libcap
    )
    target_include_directories(actuator_mgr_service PRIVATE ${CMAKE_SOURCE_DIR}/core/services/include ${CMAKE_SOURCE_DIR}/core/drivers/include)
endif()

# The program of the static runtime
if(BHARAT_BUILD_SVC_ACTUATOR_MANAGER)
    add_executable(actuator_manager
        actuator_program.c
        policy.c
        ${CMAKE_SOURCE_DIR}/core/lib/runtime/src/freestanding_string.c
    )
    target_link_libraries(actuator_manager PRIVATE bharat_user_buildopts bharat_freestanding bharat_syscall
        bharatlibc_headers)
    target_include_directories(actuator_manager PRIVATE
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
        ${CMAKE_SOURCE_DIR}/core/lib/vm/include
    )
    bharat_configure_userspace_binary(actuator_manager NO_CRT0)
    target_link_options(actuator_manager PRIVATE -static)
endif()
