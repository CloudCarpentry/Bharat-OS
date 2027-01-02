# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.20)
project(BharatOS_Lib C ASM)

# ---------------------------------------------------------
# C library of native programs
# ---------------------------------------------------------
# <string.h>, <stdio.h> and so on. A build for Linux has those of the system.
add_library(bharatlibc_headers INTERFACE)
if(CMAKE_CROSSCOMPILING)
    target_include_directories(bharatlibc_headers INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/bharatlibc/include/standard
        ${CMAKE_CURRENT_SOURCE_DIR}/bharatlibc/include)
endif()

set(BHARATLIBC_BACKEND BHARAT CACHE STRING "" FORCE)
set(BHARATLIBC_PROFILE hosted_desktop CACHE STRING "" FORCE)
if(BHARAT_PROFILE_MPU_ONLY)
    set(BHARATLIBC_MEMORY_MODEL MPU CACHE STRING "" FORCE)
elseif(BHARAT_PROFILE_MMU_LITE)
    set(BHARATLIBC_MEMORY_MODEL MMU_LITE CACHE STRING "" FORCE)
else()
    set(BHARATLIBC_MEMORY_MODEL MMU_FULL CACHE STRING "" FORCE)
endif()
set(BHARATLIBC_ARCH ${BHARAT_ARCH_NAME} CACHE STRING "" FORCE)
set(BHARATLIBC_UAPI_ROOT
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_BINARY_DIR}/generated/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/vm/include
    CACHE STRING "" FORCE)
set(BHARATLIBC_BUILD_TESTS ${BHARAT_BUILD_HOST_TESTS} CACHE BOOL "" FORCE)
add_subdirectory(bharatlibc)

# ---------------------------------------------------------
# bharat_libcmin
# ---------------------------------------------------------
add_library(bharat_libcmin STATIC posix/stub.c)
target_include_directories(bharat_libcmin PUBLIC posix/include)
target_link_libraries(bharat_libcmin PUBLIC bharat_freestanding)
bharat_configure_userspace_library(bharat_libcmin)

# ---------------------------------------------------------
# bharat_libtransport (URPC / Loopsback)
# ---------------------------------------------------------
add_library(bharat_libtransport STATIC urpc/urpc.c transport/loopback.c)
target_include_directories(bharat_libtransport PUBLIC
    urpc
    ${CMAKE_SOURCE_DIR}/core/services/core/subsysmgr/include
    ${CMAKE_SOURCE_DIR}/interface/include
    runtime/include
)
target_link_libraries(bharat_libtransport PUBLIC bharat_freestanding)
bharat_configure_userspace_library(bharat_libtransport)

# ---------------------------------------------------------
# bharat_version_api
# ---------------------------------------------------------
add_library(bharat_version_api STATIC version_api.c)
target_include_directories(bharat_version_api PUBLIC ${CMAKE_SOURCE_DIR}/interface/include)
target_link_libraries(bharat_version_api PUBLIC bharat_freestanding bharat_generated_includes)
bharat_configure_userspace_library(bharat_version_api)

# ---------------------------------------------------------
# bharat_libgfx (Graphics Primitives)
# ---------------------------------------------------------
add_library(bharat_libgfx STATIC
    gfx/framebuffer.c
    gfx/region.c
    gfx/composite.c
    gfx/blit.c
    gfx/damage.c
)
target_include_directories(bharat_libgfx PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/gfx
    ${CMAKE_CURRENT_SOURCE_DIR}/image
)
target_link_libraries(bharat_libgfx PUBLIC bharat_freestanding)
bharat_configure_userspace_library(bharat_libgfx)

add_subdirectory(image)
target_link_libraries(bharat_libgfx PUBLIC bharat_image)
add_subdirectory(camera)
add_subdirectory(deflate)
# Secure ZIP archive reader. Products without archive support compile it out.
option(BHARAT_ENABLE_ZIP "Build secure ZIP archive reader" ON)
if(BHARAT_ENABLE_ZIP)
    add_subdirectory(zip)
endif()
# Bounded native application package validation library.
option(BHARAT_ENABLE_PKG "Build application package validation library" ON)
if(BHARAT_ENABLE_ZIP AND BHARAT_ENABLE_PKG)
    add_subdirectory(pkg)
endif()

# ---------------------------------------------------------
# Subdirectories that define specific libs
# ---------------------------------------------------------
# ---------------------------------------------------------
# bharat_libbridge (Ethernet VLAN + L2 bridge)
# ---------------------------------------------------------
add_library(bharat_libbridge STATIC
    bridge/vlan.c
    bridge/bridge.c
)
target_include_directories(bharat_libbridge PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/bridge
    ${CMAKE_CURRENT_SOURCE_DIR}/packet/include
)
target_link_libraries(bharat_libbridge PUBLIC bharat_freestanding)
bharat_configure_userspace_library(bharat_libbridge)

# ---------------------------------------------------------
# bharat_libfirewall (bounded IPv4/IPv6 packet filtering)
# ---------------------------------------------------------
add_library(bharat_libfirewall STATIC
    firewall/bh_firewall.c
)
target_include_directories(bharat_libfirewall PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/firewall
    ${CMAKE_CURRENT_SOURCE_DIR}/bridge
    ${CMAKE_CURRENT_SOURCE_DIR}/packet/include
)
target_link_libraries(bharat_libfirewall PUBLIC bharat_libbridge bharat_freestanding)
bharat_configure_userspace_library(bharat_libfirewall)

add_subdirectory(handle)
add_subdirectory(elf)
add_subdirectory(syscall)
add_subdirectory(cap)
add_subdirectory(ipc)
add_subdirectory(runtime)
add_subdirectory(namesvc)
add_subdirectory(system_info)
add_subdirectory(vm)
add_subdirectory(${CMAKE_SOURCE_DIR}/interface/sdk/native ${CMAKE_CURRENT_BINARY_DIR}/sdk_native)
add_subdirectory(crypto)

if(BHARAT_BUILD_NETWORK_STUBS)
    add_subdirectory(net)
endif()
add_subdirectory(packet)
add_subdirectory(rbtree)
add_subdirectory(string)
add_subdirectory(diag)
add_subdirectory(can_client)

# ---------------------------------------------------------
# bharat_libmsg (Wire/Validation/Encoding)
# ---------------------------------------------------------

add_library(bharat_msg_wire_codec STATIC
    msg/wire.c
)

target_include_directories(bharat_msg_wire_codec PUBLIC
    ${CMAKE_SOURCE_DIR}/core/services/core/subsysmgr/include
    ${CMAKE_SOURCE_DIR}/interface/include
    runtime/include
)

target_link_libraries(bharat_msg_wire_codec PUBLIC
    bharat_freestanding
)

set(BHARAT_LIBMSG_SOURCES
    msg/validate.c
    msg/crc.c
    msg/crc_generic.c
    msg/encode.c
    msg/decode.c
)

# Optional arch-specific CRC backend based on detected or target architecture
if(BHARAT_ARCH_FAMILY STREQUAL "ARM64")
    list(APPEND BHARAT_LIBMSG_SOURCES msg/arch/arm64/crc_ieee.c)
endif()

add_library(bharat_libmsg STATIC ${BHARAT_LIBMSG_SOURCES})
if(BHARAT_ARCH_FAMILY STREQUAL "ARM64")
    set_source_files_properties(msg/arch/arm64/crc_ieee.c PROPERTIES COMPILE_OPTIONS "-march=armv8-a+crc")
endif()
target_include_directories(bharat_libmsg PUBLIC
    ${CMAKE_SOURCE_DIR}/core/services/core/subsysmgr/include
    ${CMAKE_SOURCE_DIR}/interface/include
    runtime/include
)
target_link_libraries(bharat_libmsg PUBLIC bharat_msg_wire_codec bharat_freestanding)
bharat_configure_userspace_library(bharat_libmsg)

# Alias old 'msg' for compatibility during migration
add_library(msg ALIAS bharat_libmsg)

# ---------------------------------------------------------
# bharat_libcap (CapWire)
# ---------------------------------------------------------
add_library(bharat_libcap STATIC
    capwire/cap_codec.c
    capwire/cap_validate.c
)
target_include_directories(bharat_libcap PUBLIC ${CMAKE_SOURCE_DIR}/core/services/core/subsysmgr/include)
target_link_libraries(bharat_libcap PUBLIC bharat_libmsg bharat_freestanding)
bharat_configure_userspace_library(bharat_libcap)

# Alias for compatibility
add_library(capwire ALIAS bharat_libcap)

# ---------------------------------------------------------
# bharat_libdiag (OOL / diagnostics/ etc)
# ---------------------------------------------------------
add_library(bharat_libdiag STATIC
    ool/ool_codec.c
    ool/ool_validate.c
)
target_include_directories(bharat_libdiag PUBLIC ${CMAKE_SOURCE_DIR}/core/services/core/subsysmgr/include)
target_link_libraries(bharat_libdiag PUBLIC bharat_libmsg bharat_freestanding)
bharat_configure_userspace_library(bharat_libdiag)

# Alias for compatibility
add_library(ool_desc ALIAS bharat_libdiag)
add_library(transport ALIAS bharat_libtransport)

# ---------------------------------------------------------
# Bharat SDK Components
# ---------------------------------------------------------
set(BH_SDK_INCLUDES
    ${CMAKE_CURRENT_SOURCE_DIR}/runtime/include
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/lib
)

add_library(bharatsys STATIC
    syscall/common/syscall.c
)
target_include_directories(bharatsys PUBLIC ${BH_SDK_INCLUDES})
target_link_libraries(bharatsys PUBLIC bharat_freestanding bharat_generated_includes)
bharat_configure_userspace_library(bharatsys)

# What native programs link: the C library and the functions of bharat/bh_native.h
add_library(bharatc STATIC runtime/src/bharat/bh_native.c)
target_include_directories(bharatc PUBLIC ${BH_SDK_INCLUDES})
target_link_libraries(bharatc PUBLIC bharatsys bharat_freestanding bharatlibc_headers)
bharat_configure_userspace_library(bharatc)
if(CMAKE_CROSSCOMPILING)
    # A program with its own _start has no crt0
    target_sources(bharatlibc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/divide.c)
    target_link_libraries(bharatlibc PRIVATE bharat_user_buildopts PUBLIC bharatsys)
    bharat_configure_userspace_library(bharatlibc)
    target_link_libraries(bharatc PUBLIC bharatlibc)
    install(TARGETS bharatlibc DESTINATION lib)
    install(DIRECTORY bharatlibc/include/standard/ DESTINATION include)
    install(DIRECTORY bharatlibc/include/bharat DESTINATION include FILES_MATCHING PATTERN "*.h")
endif()

# Installation targets for sysroot
install(TARGETS bharatc bharatsys DESTINATION lib)
install(DIRECTORY runtime/include/ DESTINATION include)
install(DIRECTORY ${CMAKE_SOURCE_DIR}/interface/uapi DESTINATION include/interface)

# ---------------------------------------------------------
# Layer boundary enforcement
# ---------------------------------------------------------
# Enforce the architecture rule from docs/architecture/shared/lib_architecture.md:
# targets defined under top-level core/lib/ must not link against kernel-private
# targets (e.g., bharat_kernel_*).
function(_bharat_assert_no_kernel_links DIRPATH)
    get_property(_targets DIRECTORY "${DIRPATH}" PROPERTY BUILDSYSTEM_TARGETS)

    foreach(_target IN LISTS _targets)
        foreach(_prop IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
            get_target_property(_links "${_target}" "${_prop}")
            if(NOT _links)
                continue()
            endif()

            foreach(_link IN LISTS _links)
                if(_link MATCHES "(^|;)bharat_kernel|(^|;)kernel")
                    message(FATAL_ERROR
                        "Library layering violation: target '${_target}' in core/lib/ links against '${_link}'. "
                        "Shared lib/ targets must not depend on kernel-private targets.")
                endif()
            endforeach()
        endforeach()
    endforeach()

    get_property(_subdirs DIRECTORY "${DIRPATH}" PROPERTY SUBDIRECTORIES)
    foreach(_subdir IN LISTS _subdirs)
        _bharat_assert_no_kernel_links("${_subdir}")
    endforeach()
endfunction()

_bharat_assert_no_kernel_links("${CMAKE_CURRENT_SOURCE_DIR}")
