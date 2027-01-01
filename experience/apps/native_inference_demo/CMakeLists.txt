cmake_minimum_required(VERSION 3.20)
project(BharatOS_Native_Inference C)

add_executable(native_inference_demo main.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../core/lib/runtime/inference/bh_inference.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../core/lib/runtime/inference/bh_model_demo.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../core/lib/runtime/inference/bh_model_format.c)
target_include_directories(native_inference_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../interface
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../core/lib/runtime/inference)
if(COMMAND bharat_configure_userspace_binary)
    target_compile_definitions(native_inference_demo PRIVATE
        BHARAT_NATIVE_AI_DEMO=1)
    target_link_libraries(native_inference_demo PRIVATE
        bharat_user_buildopts bharat_libruntime bharatc bharat_freestanding)
    bharat_configure_userspace_binary(native_inference_demo)
endif()
