cmake_minimum_required(VERSION 3.20)

project(devmgr C ASM)

set(SOURCES main.c devmgr_core.c)

add_executable(devmgr ${SOURCES})
target_link_libraries(devmgr PRIVATE bharat_user_buildopts bharat_freestanding)

target_include_directories(devmgr PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/services/common/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
    ${CMAKE_SOURCE_DIR}/core/lib/namesvc/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
)

target_link_libraries(devmgr PRIVATE
    bharat_libipc
    bharat_libcap_base
    bharat_libruntime
    bharat_libnamesvc
    bharat_libcmin
    bharatc
)

bharat_configure_userspace_binary(devmgr)

if(BHARAT_BUILD_HOST_TESTS)
    add_subdirectory(tests)
endif()
