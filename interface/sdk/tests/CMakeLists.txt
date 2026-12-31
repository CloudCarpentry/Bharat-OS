if(BHARAT_SDK_BACKEND STREQUAL "HOST")
    add_executable(bharat_sdk_core_test core_test.c)
    target_link_libraries(bharat_sdk_core_test PRIVATE Bharat::sdk)
    add_test(NAME bharat_sdk_core COMMAND bharat_sdk_core_test)
    add_executable(bharat_sdk_hmem_tensor_test hmem_tensor_test.c)
    target_link_libraries(bharat_sdk_hmem_tensor_test PRIVATE Bharat::sdk)
    add_test(NAME bharat_sdk_hmem_tensor COMMAND bharat_sdk_hmem_tensor_test)

    add_executable(bharat_sdk_thread_test thread_test.c)
    target_link_libraries(bharat_sdk_thread_test PRIVATE Bharat::sdk)
    add_test(NAME bharat_sdk_threads COMMAND bharat_sdk_thread_test)
    add_test(NAME bharat_sdk_threads_example COMMAND bharat_example_threads)
    set(BHARAT_SDK_CONSUMER_RUN TRUE)
else()
    # NATIVE SDK tests are compile/link/package checks only; host execution of
    # bare-metal ELF programs needs the guest runtime and is not done here.
    set(BHARAT_SDK_CONSUMER_RUN FALSE)
endif()

set(BHARAT_SDK_HEADER_TEST_COMPILERS "${CMAKE_C_COMPILER}")
find_program(BHARAT_SDK_CLANG_TEST_COMPILER NAMES clang)
if(BHARAT_SDK_CLANG_TEST_COMPILER AND NOT BHARAT_SDK_CLANG_TEST_COMPILER STREQUAL CMAKE_C_COMPILER)
    list(APPEND BHARAT_SDK_HEADER_TEST_COMPILERS "${BHARAT_SDK_CLANG_TEST_COMPILER}")
endif()

add_test(NAME bharat_sdk_public_headers COMMAND ${CMAKE_COMMAND}
    -DSDK_BINARY_DIR=${CMAKE_BINARY_DIR}
    -DINSTALL_DIR=${CMAKE_CURRENT_BINARY_DIR}/installed-header-test/prefix
    -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}/installed-header-test/build
    "-DC_COMPILERS=${BHARAT_SDK_HEADER_TEST_COMPILERS}"
    -DABI_SIZES_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/installed_abi_sizes.c
    -DCONFIG=$<CONFIG>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_public_headers.cmake)

set(_consumer_extra_args "")
if(BHARAT_SDK_BACKEND STREQUAL "NATIVE")
    list(APPEND _consumer_extra_args
        "-DTOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
        "-DREPO_ROOT=${CMAKE_SOURCE_DIR}/../.."
        "-DPYTHON_EXECUTABLE=${Python3_EXECUTABLE}")
endif()
add_test(NAME bharat_sdk_cmake_consumer COMMAND ${CMAKE_COMMAND}
    -DSDK_BINARY_DIR=${CMAKE_BINARY_DIR}
    -DSDK_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/../..
    -DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/consumer-test
    -DCONSUMER_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/consumer
    -DC_COMPILER=${CMAKE_C_COMPILER}
    -DCONSUMER_EXECUTABLE_NAME=bharat_sdk_consumer${CMAKE_EXECUTABLE_SUFFIX}
    -DBACKEND=${BHARAT_SDK_BACKEND}
    -DEXPECTED_ARCH=${BHARAT_SDK_ARCH}
    -DRUN_CONSUMER=${BHARAT_SDK_CONSUMER_RUN}
    -DCONFIG=$<CONFIG>
    ${_consumer_extra_args}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_cmake_consumer.cmake)

add_test(NAME bharat_sdk_bh_clang_wrapper COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/test_bh_clang.sh)

if(BHARAT_SDK_BACKEND STREQUAL "NATIVE")
    foreach(_native_example IN ITEMS hello timer threads ipc_pingpong hmem_buffer)
        if(TARGET bharat_example_${_native_example})
            add_test(NAME bharat_sdk_native_link_${_native_example} COMMAND ${CMAKE_COMMAND}
                -DPYTHON_EXECUTABLE=${Python3_EXECUTABLE}
                -DREPO_ROOT=${CMAKE_SOURCE_DIR}/../..
                -DEXPECTED_ARCH=${BHARAT_SDK_ARCH}
                -DEXECUTABLE=$<TARGET_FILE:bharat_example_${_native_example}>
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_native_elf.cmake)
        endif()
    endforeach()
endif()
