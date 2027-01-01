cmake_minimum_required(VERSION 3.20)
project(BharatOS_Lib_Runtime C ASM)

# Create crt0 as an OBJECT library so it can be explicitly linked into every binary
add_library(bharat_crt0 OBJECT src/crt0.c src/divide.c)
target_include_directories(bharat_crt0 PUBLIC
    include
    ${CMAKE_SOURCE_DIR}/core/lib
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_include_directories(bharat_crt0 PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/vm/include
)
target_link_libraries(bharat_crt0 PUBLIC bharat_freestanding bharat_syscall)
bharat_configure_userspace_library(bharat_crt0)

# Entry point of position-independent programs (bharat_configure_userspace_binary)
add_library(bharat_pie_start OBJECT src/pie_start.c)
target_include_directories(bharat_pie_start PRIVATE
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_link_libraries(bharat_pie_start PRIVATE bharat_user_buildopts)
bharat_configure_userspace_library(bharat_pie_start)

# Add the lib/runtime static library
add_library(bharat_libruntime STATIC src/runtime.c src/divide.c src/boot_events_client.c src/freestanding_string.c host/runtime_host.c)

# Common includes needed for userspace runtime and driver object layers
set(BHARAT_RUNTIME_COMMON_INCLUDES
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_SOURCE_DIR}/interface/include
)

# Add backend dispatch framework (Gated behind feature if needed, currently unconditionally available as an object/static)
add_library(bharat_runtime_backend_dispatch OBJECT backend_dispatch/backend_registry.c)
target_include_directories(bharat_runtime_backend_dispatch PRIVATE ${BHARAT_RUNTIME_COMMON_INCLUDES})
target_link_libraries(bharat_runtime_backend_dispatch PUBLIC bharat_user_buildopts bharatlibc_headers)
bharat_configure_userspace_library(bharat_runtime_backend_dispatch)

# Crypto Pilot
add_library(bharat_runtime_crypto OBJECT crypto/crypto_dispatch.c)
target_include_directories(bharat_runtime_crypto PRIVATE ${BHARAT_RUNTIME_COMMON_INCLUDES})
target_link_libraries(bharat_runtime_crypto PUBLIC bharat_user_buildopts bharatlibc_headers bharat_runtime_backend_dispatch)
bharat_configure_userspace_library(bharat_runtime_crypto)

# Tensor Pilot
add_library(bharat_runtime_tensor OBJECT accel/tensor_dispatch.c)
target_include_directories(bharat_runtime_tensor PRIVATE ${BHARAT_RUNTIME_COMMON_INCLUDES})
target_link_libraries(bharat_runtime_tensor PUBLIC bharat_user_buildopts bharatlibc_headers bharat_runtime_backend_dispatch)
bharat_configure_userspace_library(bharat_runtime_tensor)

# Portable native CPU inference runtime
add_library(bharat_runtime_inference STATIC
    inference/bh_inference.c
    inference/bh_model_demo.c
)
target_include_directories(bharat_runtime_inference PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../..
    ${CMAKE_SOURCE_DIR}/interface
)
target_compile_features(bharat_runtime_inference PRIVATE c_std_11)
target_link_libraries(bharat_runtime_inference PUBLIC bharat_user_buildopts bharatlibc_headers)
bharat_configure_userspace_library(bharat_runtime_inference)

# Set the public include directory
target_include_directories(bharat_libruntime PUBLIC
    include
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi/runtime
    ${CMAKE_SOURCE_DIR}/core/kernel/include
)
target_link_libraries(bharat_libruntime PRIVATE bharat_runtime_backend_dispatch bharat_runtime_crypto bharat_runtime_tensor)

# Runtime depends on cap and ipc headers
target_link_libraries(bharat_libruntime PUBLIC cap ipc bharat_syscall bharat_freestanding bharatlibc_headers)
bharat_configure_userspace_library(bharat_libruntime)

# Alias for compatibility
add_library(runtime ALIAS bharat_libruntime)
