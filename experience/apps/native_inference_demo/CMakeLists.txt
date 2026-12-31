cmake_minimum_required(VERSION 3.20)
project(BharatOS_Native_Inference C)

add_executable(native_inference_demo main.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../core/lib/runtime/inference/bh_inference.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../core/lib/runtime/inference/bh_model_demo.c)
target_include_directories(native_inference_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../interface
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../core/lib/runtime/inference)
