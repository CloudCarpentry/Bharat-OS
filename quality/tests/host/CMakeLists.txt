# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.20)

include_directories(
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_SOURCE_DIR}/core/lib/handle
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
    ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/core/services/core/subsysmgr/include
    ${CMAKE_SOURCE_DIR}/core/boot/include
    ${CMAKE_BINARY_DIR}/generated/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/kernel
    ${CMAKE_SOURCE_DIR}
)

# BH-AI-005A bounded native CPU inference host test
add_executable(test_native_inference
    test_native_inference.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/inference/bh_inference.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/inference/bh_model_demo.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/inference/bh_model_format.c
)
target_include_directories(test_native_inference PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/inference
    ${CMAKE_CURRENT_SOURCE_DIR}/fixtures
    ${CMAKE_SOURCE_DIR}/experience/apps/native_inference_demo
)
target_compile_options(test_native_inference PRIVATE -Wall -Wextra)
add_test(NAME host_test_native_inference COMMAND test_native_inference)
set_tests_properties(host_test_native_inference PROPERTIES LABELS "ai;inference")
add_test(NAME host_test_bh_model_pack
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/quality/tests/host/test_bh_model_pack.py")
set_tests_properties(host_test_bh_model_pack PROPERTIES LABELS "ai;inference;python")

add_executable(bench_native_inference
    bench_native_inference.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/inference/bh_inference.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/inference/bh_model_demo.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/inference/bh_model_format.c
)
target_include_directories(bench_native_inference PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/inference
    ${CMAKE_SOURCE_DIR}/experience/apps/native_inference_demo
)
target_compile_options(bench_native_inference PRIVATE -Wall -Wextra)

option(BHARAT_HOST_TESTS_TLB_ONLY "Build only focused TLB shootdown host tests" OFF)

# ── Bounded TLB Shootdown Host Tests (Epic #796) ───────────────────────────
find_package(Threads REQUIRED)

set(TLB_HOST_INCLUDES
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/boot/include
    ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
    ${CMAKE_BINARY_DIR}/generated/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_BINARY_DIR}/generated/include
    ${CMAKE_SOURCE_DIR}/core/services/core/subsysmgr/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
)

add_executable(test_tlb_pending
    test_tlb_pending.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_pending.c
)
target_include_directories(test_tlb_pending PRIVATE ${TLB_HOST_INCLUDES})
target_compile_definitions(test_tlb_pending PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_tlb_pending COMMAND test_tlb_pending)
set_tests_properties(host_test_tlb_pending PROPERTIES LABELS "tlb;mm")

add_executable(test_tlb_shootdown
    test_tlb_shootdown.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_shootdown.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_pending.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_flush.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_stats.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/time/ktime.c
    ${CMAKE_SOURCE_DIR}/core/lib/msg/wire.c
)
target_include_directories(test_tlb_shootdown PRIVATE ${TLB_HOST_INCLUDES})
target_compile_definitions(test_tlb_shootdown PRIVATE BHARAT_HOST_TEST=1 BHARAT_TLB_LEGACY_MAILBOX_FALLBACK=1)
add_test(NAME host_test_tlb_shootdown COMMAND test_tlb_shootdown)
set_tests_properties(host_test_tlb_shootdown PROPERTIES LABELS "tlb;mm")

add_executable(test_aspace_switch
    test_aspace_switch.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/aspace/aspace_switch.c
)
target_include_directories(test_aspace_switch PRIVATE ${TLB_HOST_INCLUDES})
target_compile_definitions(test_aspace_switch PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_aspace_switch PRIVATE -UNDEBUG)
add_test(NAME host_test_aspace_switch COMMAND test_aspace_switch)
set_tests_properties(host_test_aspace_switch PROPERTIES LABELS "tlb;mm")

add_executable(test_user_range
    mm/test_user_range.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/user_range.c
)
target_include_directories(test_user_range PRIVATE ${TLB_HOST_INCLUDES})
target_compile_definitions(test_user_range PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_user_range PRIVATE -UNDEBUG)
add_test(NAME host_test_user_range COMMAND test_user_range)
set_tests_properties(host_test_user_range PROPERTIES LABELS "mm;security")

add_executable(test_addr_token
    ${CMAKE_SOURCE_DIR}/quality/tests/test_addr_token_host.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/security/address_token.c
)
target_include_directories(test_addr_token PRIVATE ${TLB_HOST_INCLUDES})
target_compile_definitions(test_addr_token PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_addr_token PRIVATE -Wall -Wextra -ffunction-sections -fdata-sections)
target_link_options(test_addr_token PRIVATE -Wl,--gc-sections)
add_test(NAME host_test_addr_token COMMAND test_addr_token)
set_tests_properties(host_test_addr_token PROPERTIES LABELS "mm;security")

# They use a small part of their kernel file. The linker drops the rest with its references.
add_executable(test_syscall_cpu
    syscall/test_syscall_cpu.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/trap/syscall_gate.c
    ${CMAKE_SOURCE_DIR}/core/personalities/native/native_syscall.c
)
add_executable(test_time_get
    syscall/test_time_get.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/personality/native/native_syscall_handlers.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/trap/syscall_status.c
)
add_executable(test_endpoint_call
    syscall/test_endpoint_call.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/personality/native/native_syscall_handlers.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/trap/syscall_status.c
)
add_executable(test_endpoint_usercopy
    ${CMAKE_SOURCE_DIR}/quality/tests/init/test_endpoint_usercopy.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/personality/native/native_syscall_handlers.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/trap/syscall_status.c
)
foreach(syscall_test test_syscall_cpu test_time_get test_endpoint_call test_endpoint_usercopy)
    target_include_directories(${syscall_test} PRIVATE ${TLB_HOST_INCLUDES}
        ${CMAKE_BINARY_DIR}/generated)
    target_compile_definitions(${syscall_test} PRIVATE BHARAT_HOST_TEST=1)
    target_compile_options(${syscall_test} PRIVATE -UNDEBUG -ffunction-sections -fdata-sections)
    target_link_options(${syscall_test} PRIVATE -Wl,--gc-sections)
    add_test(NAME host_${syscall_test} COMMAND ${syscall_test})
    set_tests_properties(host_${syscall_test} PROPERTIES LABELS "syscall;sched")
endforeach()

add_executable(test_tlb_shootdown_contract
    test_tlb_shootdown_contract.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_shootdown.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_stats.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/time/ktime.c
    ${CMAKE_SOURCE_DIR}/core/lib/msg/wire.c
)
target_include_directories(test_tlb_shootdown_contract PRIVATE ${TLB_HOST_INCLUDES})
target_compile_definitions(test_tlb_shootdown_contract PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_tlb_shootdown_contract COMMAND test_tlb_shootdown_contract)
set_tests_properties(host_test_tlb_shootdown_contract PROPERTIES LABELS "tlb;mm")

add_executable(test_tlb_stress
    test_tlb_stress.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_shootdown.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_pending.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_flush.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_stats.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/time/ktime.c
    ${CMAKE_SOURCE_DIR}/core/lib/msg/wire.c
)
target_include_directories(test_tlb_stress PRIVATE ${TLB_HOST_INCLUDES})
target_compile_definitions(test_tlb_stress PRIVATE BHARAT_HOST_TEST=1 BHARAT_TLB_LEGACY_MAILBOX_FALLBACK=1)
target_link_libraries(test_tlb_stress PRIVATE Threads::Threads)
add_test(NAME host_test_tlb_stress COMMAND test_tlb_stress)
set_tests_properties(host_test_tlb_stress PROPERTIES LABELS "tlb;mm;stress")

add_executable(test_tlb_transport
    test_tlb_transport.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_shootdown.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_pending.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_stats.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/time/ktime.c
    ${CMAKE_SOURCE_DIR}/core/lib/msg/wire.c
)
target_include_directories(test_tlb_transport PRIVATE ${TLB_HOST_INCLUDES})
target_compile_definitions(test_tlb_transport PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_tlb_transport COMMAND test_tlb_transport)
set_tests_properties(host_test_tlb_transport PROPERTIES LABELS "tlb;mm;transport")

add_executable(test_tlb_hardening
    mm/test_tlb_hardening.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_pending.c
)
target_include_directories(test_tlb_hardening PRIVATE ${TLB_HOST_INCLUDES})
target_compile_definitions(test_tlb_hardening PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_tlb_hardening COMMAND test_tlb_hardening)
set_tests_properties(host_test_tlb_hardening PROPERTIES LABELS "tlb;mm")

if(BHARAT_HOST_TESTS_TLB_ONLY)
    return()
endif()

add_executable(test_init_failure_handoff
    ../init/test_init_failure_handoff.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_runtime.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_graph.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_events.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_rollback.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_status.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_profile.c)
target_include_directories(test_init_failure_handoff PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include)
add_test(NAME host_test_init_failure_handoff COMMAND test_init_failure_handoff)

add_executable(test_init_readiness
    ../init/test_init_readiness.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_runtime.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_graph.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_events.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_rollback.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_status.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_profile.c)
target_include_directories(test_init_readiness PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include)
add_test(NAME host_test_init_readiness COMMAND test_init_readiness)

add_executable(test_init_programs
    ../init/test_init_programs.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_runtime.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_graph.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_events.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_rollback.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_status.c
    ${CMAKE_SOURCE_DIR}/core/services/core/init/init_profile.c)
target_include_directories(test_init_programs PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include)
target_compile_definitions(test_init_programs PRIVATE
    BHARAT_INIT_START_DESKTOP BHARAT_INIT_START_WINDOW_PROGRAMS)
add_test(NAME host_test_init_programs COMMAND test_init_programs)

add_executable(host_test_cap_format ${CMAKE_SOURCE_DIR}/core/lib/cap/tests/test_cap.c ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap.c)
target_include_directories(host_test_cap_format PRIVATE
    "${CMAKE_SOURCE_DIR}/core/lib/cap/include"
    "${CMAKE_SOURCE_DIR}/interface/include")
add_test(NAME host_test_cap_format COMMAND host_test_cap_format)

add_executable(host_test_cap_validate_incomplete_config
    test_cap_validate_incomplete_config.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_validate.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_authz.c
)
target_include_directories(host_test_cap_validate_incomplete_config PRIVATE
    "${CMAKE_SOURCE_DIR}/core/lib/cap/include"
    "${CMAKE_SOURCE_DIR}/interface/include")
target_compile_options(host_test_cap_validate_incomplete_config PRIVATE -UNDEBUG)
add_test(NAME host_test_cap_validate_incomplete_config COMMAND host_test_cap_validate_incomplete_config)
set_tests_properties(host_test_cap_validate_incomplete_config PROPERTIES LABELS "capability;security")

add_executable(host_test_cap_generation_production test_cap_generation_policy.c)
target_include_directories(host_test_cap_generation_production PRIVATE
    "${CMAKE_SOURCE_DIR}/core/kernel/include")
add_test(NAME host_test_cap_generation_production COMMAND host_test_cap_generation_production)
set_tests_properties(host_test_cap_generation_production PROPERTIES LABELS "capability")

add_executable(host_test_cap_generation_legacy test_cap_generation_policy.c)
target_include_directories(host_test_cap_generation_legacy PRIVATE
    "${CMAKE_SOURCE_DIR}/core/kernel/include")
target_compile_definitions(host_test_cap_generation_legacy PRIVATE
    BHARAT_ENABLE_LEGACY_CAP_TESTS=1)
add_test(NAME host_test_cap_generation_legacy COMMAND host_test_cap_generation_legacy)
set_tests_properties(host_test_cap_generation_legacy PROPERTIES LABELS "capability")

add_executable(test_capability_ownership
    test_capability_ownership.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_cspace.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_dispatch.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_revoke.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_access.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_copies.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_remote.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/process/executable_image.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/memory_object.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/trap/syscall_status.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_mpsc_ring.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_endpoint.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_transaction.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_replay.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_fabric.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_policy.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_id_allocator.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_validate.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_authz.c
)

target_include_directories(test_capability_ownership PRIVATE
    ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_BINARY_DIR}/generated/include
)

target_compile_definitions(test_capability_ownership PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_capability_ownership COMMAND test_capability_ownership)
set_tests_properties(host_test_capability_ownership PROPERTIES LABELS "capability")

add_executable(test_id_allocator ../core/ds/test_bh_id_allocator.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_id_allocator.c)
target_include_directories(test_id_allocator PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
)
add_test(NAME host_test_id_allocator COMMAND test_id_allocator)
set_tests_properties(host_test_id_allocator PROPERTIES LABELS "capability")

add_executable(test_id_allocator_fallback ../core/ds/test_bh_id_allocator.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_id_allocator.c)
target_include_directories(test_id_allocator_fallback PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_compile_definitions(test_id_allocator_fallback PRIVATE BHARAT_BITMAP_PORTABLE_FALLBACK=1)
add_test(NAME host_test_id_allocator_fallback COMMAND test_id_allocator_fallback)
set_tests_properties(host_test_id_allocator_fallback PROPERTIES LABELS "capability;ds")

add_executable(test_bh_bitmap_fallback ../core/ds/test_bh_bitmap.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_bitmap.c)
target_include_directories(test_bh_bitmap_fallback PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_compile_definitions(test_bh_bitmap_fallback PRIVATE BHARAT_BITMAP_PORTABLE_FALLBACK=1)
add_test(NAME host_test_bh_bitmap_fallback COMMAND test_bh_bitmap_fallback)
set_tests_properties(host_test_bh_bitmap_fallback PROPERTIES LABELS "core;ds")

foreach(bh_ds_test
    test_bh_bitmap
    test_bh_cpumask
    test_bh_handle_table
    test_bh_list
    test_bh_mpsc_queue
    test_bh_range_tree
    test_bh_rcu_stub
    test_bh_registry
    test_bh_ring
    test_bh_seqlock
)
    set(_bh_ds_src "")
    if(bh_ds_test STREQUAL "test_bh_bitmap")
        set(_bh_ds_src ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_bitmap.c)
    elseif(bh_ds_test STREQUAL "test_bh_cpumask")
        set(_bh_ds_src ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_cpumask.c)
    elseif(bh_ds_test STREQUAL "test_bh_handle_table")
        set(_bh_ds_src ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_handle_table.c)
    elseif(bh_ds_test STREQUAL "test_bh_mpsc_queue")
        set(_bh_ds_src ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_mpsc_queue.c)
    elseif(bh_ds_test STREQUAL "test_bh_range_tree")
        set(_bh_ds_src ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_range_tree.c)
    elseif(bh_ds_test STREQUAL "test_bh_rcu_stub")
        set(_bh_ds_src ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_rcu_stub.c)
    elseif(bh_ds_test STREQUAL "test_bh_registry")
        set(_bh_ds_src ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_registry.c)
    elseif(bh_ds_test STREQUAL "test_bh_ring")
        set(_bh_ds_src ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_ring.c)
    elseif(bh_ds_test STREQUAL "test_bh_seqlock")
        set(_bh_ds_src
            ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_seqlock.c
            ${CMAKE_SOURCE_DIR}/core/arch/x86/x86_64/cpu_relax.c
        )
    endif()

    add_executable(${bh_ds_test}
        ../core/ds/${bh_ds_test}.c
        ${_bh_ds_src}
    )
    target_include_directories(${bh_ds_test} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_SOURCE_DIR}/interface/include
    )
    if(bh_ds_test STREQUAL "test_bh_mpsc_queue")
        target_link_libraries(${bh_ds_test} PRIVATE pthread)
    endif()
    target_compile_options(${bh_ds_test} PRIVATE -UNDEBUG -Wall -Wextra)
    add_test(NAME host_${bh_ds_test} COMMAND ${bh_ds_test})
    set_tests_properties(host_${bh_ds_test} PROPERTIES LABELS "ds;core")
endforeach()

add_executable(test_servicemgr
    "${CMAKE_CURRENT_SOURCE_DIR}/test_servicemgr.c"
    "${CMAKE_SOURCE_DIR}/core/services/servicemgr/tests/test_support.c"
    "${CMAKE_SOURCE_DIR}/core/services/servicemgr/servicemgr.c"
    "${CMAKE_SOURCE_DIR}/core/lib/ipc/src/ipc.c"
)

target_include_directories(test_servicemgr PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/interface/include"
    "${CMAKE_SOURCE_DIR}/interface"
    "${CMAKE_BINARY_DIR}/generated/include"
    "${CMAKE_SOURCE_DIR}/core/lib/ipc/include"
    "${CMAKE_SOURCE_DIR}/core/lib/cap/include"
    "${CMAKE_SOURCE_DIR}/core/kernel/include"
    "${CMAKE_SOURCE_DIR}/core/lib/include"
    "${CMAKE_SOURCE_DIR}/core/lib/runtime/include"
    "${CMAKE_SOURCE_DIR}/core/lib/namesvc/include"
    "${CMAKE_SOURCE_DIR}/core/services/servicemgr"
)

target_compile_definitions(test_servicemgr PRIVATE BHARAT_HOST_TEST)

add_test(NAME host_test_servicemgr COMMAND test_servicemgr)

add_executable(test_vm_capability test_vm_capability.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/vm_cap_dispatch.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/vm_process_space.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_access.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_policy.c)
target_include_directories(test_vm_capability PRIVATE
    ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_BINARY_DIR}/generated/include)
target_compile_definitions(test_vm_capability PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_vm_capability COMMAND test_vm_capability)

add_executable(host_test_display_handoff test_display_handoff.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/display/display_handoff.c)
target_include_directories(host_test_display_handoff PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_BINARY_DIR}/generated/include)
target_compile_definitions(host_test_display_handoff PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_display_handoff COMMAND host_test_display_handoff)

add_test(NAME host_test_personality_component_policy
    COMMAND ${CMAKE_COMMAND}
        -DREPO_ROOT=${CMAKE_SOURCE_DIR}
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/personality_component_policy
        -P ${CMAKE_SOURCE_DIR}/quality/tests/host/cmake/test_component_policy.cmake
)
set_tests_properties(host_test_personality_component_policy PROPERTIES
    LABELS "cmake;config"
)

add_executable(host_test_media_player
    test_media_player.c
    ${CMAKE_SOURCE_DIR}/core/stacks/media/player/native_player.c
)
target_include_directories(host_test_media_player PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
add_test(NAME host_test_media_player COMMAND host_test_media_player)
set_tests_properties(host_test_media_player PROPERTIES LABELS "media;core")

# BH-MEDIA-P1-001A/C portable image library host tests
foreach(img_test test_image_basic test_image_transforms test_image_malformed test_image_jpeg)
    add_executable(${img_test}
        ${CMAKE_SOURCE_DIR}/quality/tests/host/image/${img_test}.c
        ${CMAKE_SOURCE_DIR}/core/lib/image/image.c
        ${CMAKE_SOURCE_DIR}/core/lib/image/jpeg.c
        ${CMAKE_SOURCE_DIR}/core/lib/deflate/deflate.c
    )
    target_include_directories(${img_test} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/lib/image
        ${CMAKE_SOURCE_DIR}/core/lib/deflate
        ${CMAKE_SOURCE_DIR}/core/lib/gfx
    )
    target_compile_options(${img_test} PRIVATE -Wall -Wextra)
    add_test(NAME host_${img_test} COMMAND ${img_test})
    set_tests_properties(host_${img_test} PROPERTIES LABELS "image;media" WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endforeach()

add_executable(test_image_jpeg_disabled
    ${CMAKE_SOURCE_DIR}/quality/tests/host/image/test_image_jpeg_disabled.c
    ${CMAKE_SOURCE_DIR}/core/lib/image/image.c
    ${CMAKE_SOURCE_DIR}/core/lib/deflate/deflate.c
)
target_include_directories(test_image_jpeg_disabled PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/image
    ${CMAKE_SOURCE_DIR}/core/lib/deflate
    ${CMAKE_SOURCE_DIR}/core/lib/gfx
)
target_compile_definitions(test_image_jpeg_disabled PRIVATE BH_IMAGE_ENABLE_JPEG=0)
target_compile_options(test_image_jpeg_disabled PRIVATE -Wall -Wextra)
add_test(NAME host_test_image_jpeg_disabled COMMAND test_image_jpeg_disabled)
set_tests_properties(host_test_image_jpeg_disabled PROPERTIES LABELS "image;media" WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# BH-MEDIA-P1-001D portable graphics engine host tests
foreach(gfx_test test_gfx_composite test_gfx_blit test_gfx_damage test_gfx_demo test_gfx_fuzz)
    add_executable(${gfx_test}
        ${CMAKE_SOURCE_DIR}/quality/tests/host/gfx/${gfx_test}.c
        ${CMAKE_SOURCE_DIR}/core/lib/gfx/composite.c
        ${CMAKE_SOURCE_DIR}/core/lib/gfx/blit.c
        ${CMAKE_SOURCE_DIR}/core/lib/gfx/damage.c
        ${CMAKE_SOURCE_DIR}/core/lib/image/image.c
        ${CMAKE_SOURCE_DIR}/core/lib/image/jpeg.c
        ${CMAKE_SOURCE_DIR}/core/lib/deflate/deflate.c
    )
    target_include_directories(${gfx_test} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/lib/image
        ${CMAKE_SOURCE_DIR}/core/lib/gfx
        ${CMAKE_SOURCE_DIR}/core/lib/deflate
    )
    target_compile_options(${gfx_test} PRIVATE -Wall -Wextra)
    add_test(NAME host_${gfx_test} COMMAND ${gfx_test})
    set_tests_properties(host_${gfx_test} PROPERTIES LABELS "gfx;media" WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endforeach()

add_executable(bench_gfx
    ${CMAKE_SOURCE_DIR}/quality/tests/host/gfx/bench_gfx.c
    ${CMAKE_SOURCE_DIR}/core/lib/gfx/composite.c
    ${CMAKE_SOURCE_DIR}/core/lib/gfx/blit.c
    ${CMAKE_SOURCE_DIR}/core/lib/gfx/damage.c
    ${CMAKE_SOURCE_DIR}/core/lib/image/image.c
    ${CMAKE_SOURCE_DIR}/core/lib/image/jpeg.c
    ${CMAKE_SOURCE_DIR}/core/lib/deflate/deflate.c
)
target_include_directories(bench_gfx PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/image
    ${CMAKE_SOURCE_DIR}/core/lib/gfx
    ${CMAKE_SOURCE_DIR}/core/lib/deflate
)
target_compile_options(bench_gfx PRIVATE -Wall -Wextra -D_GNU_SOURCE)

# BH-MEDIA-P1-002B camera frame processing host tests
foreach(cam_test test_camera_frame test_camera_yuv test_camera_tensor test_camera_queue test_camera_demo)
    add_executable(${cam_test}
        ${CMAKE_SOURCE_DIR}/quality/tests/host/camera/${cam_test}.c
        ${CMAKE_SOURCE_DIR}/core/lib/camera/camera.c
        ${CMAKE_SOURCE_DIR}/core/lib/gfx/composite.c
        ${CMAKE_SOURCE_DIR}/core/lib/gfx/blit.c
        ${CMAKE_SOURCE_DIR}/core/lib/gfx/damage.c
        ${CMAKE_SOURCE_DIR}/core/lib/image/image.c
        ${CMAKE_SOURCE_DIR}/core/lib/image/jpeg.c
        ${CMAKE_SOURCE_DIR}/core/lib/deflate/deflate.c
    )
    target_include_directories(${cam_test} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/lib/camera
        ${CMAKE_SOURCE_DIR}/core/lib/image
        ${CMAKE_SOURCE_DIR}/core/lib/gfx
        ${CMAKE_SOURCE_DIR}/core/lib/deflate
    )
    target_compile_options(${cam_test} PRIVATE -Wall -Wextra -D_GNU_SOURCE)
    add_test(NAME host_${cam_test} COMMAND ${cam_test})
    set_tests_properties(host_${cam_test} PROPERTIES LABELS "camera;media" WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endforeach()

add_executable(bench_camera
    ${CMAKE_SOURCE_DIR}/quality/tests/host/camera/bench_camera.c
    ${CMAKE_SOURCE_DIR}/core/lib/camera/camera.c
    ${CMAKE_SOURCE_DIR}/core/lib/gfx/composite.c
    ${CMAKE_SOURCE_DIR}/core/lib/gfx/blit.c
    ${CMAKE_SOURCE_DIR}/core/lib/gfx/damage.c
    ${CMAKE_SOURCE_DIR}/core/lib/image/image.c
    ${CMAKE_SOURCE_DIR}/core/lib/image/jpeg.c
    ${CMAKE_SOURCE_DIR}/core/lib/deflate/deflate.c
)
target_include_directories(bench_camera PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/camera
    ${CMAKE_SOURCE_DIR}/core/lib/image
    ${CMAKE_SOURCE_DIR}/core/lib/gfx
    ${CMAKE_SOURCE_DIR}/core/lib/deflate
)
target_compile_options(bench_camera PRIVATE -Wall -Wextra -D_GNU_SOURCE)

add_executable(host_test_edid test_edid.c ${CMAKE_SOURCE_DIR}/core/kernel/src/display/edid.c)
target_include_directories(host_test_edid PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include)
add_test(NAME host_test_edid COMMAND host_test_edid)

set(BHARAT_DISPLAY_BROKER_DIR ${CMAKE_SOURCE_DIR}/core/services/system/display_broker)
set(BHARAT_DISPLAY_WINDOWS_SOURCES ${BHARAT_DISPLAY_BROKER_DIR}/windows.c
    ${BHARAT_DISPLAY_BROKER_DIR}/keyboard.c ${BHARAT_DISPLAY_BROKER_DIR}/paint.c)
add_executable(host_test_display_windows test_display_windows.c ${BHARAT_DISPLAY_WINDOWS_SOURCES})
set(BHARAT_VIRTIO_GPU_DIR ${CMAKE_SOURCE_DIR}/core/drivers/display/virtio_gpu)
add_executable(host_test_display_broker test_display_broker.c
    ${BHARAT_DISPLAY_BROKER_DIR}/broker.c ${BHARAT_DISPLAY_WINDOWS_SOURCES}
    ${BHARAT_VIRTIO_GPU_DIR}/virtio_gpu_queue.c)
add_executable(host_test_virtio_gpu test_virtio_gpu.c ${BHARAT_VIRTIO_GPU_DIR}/virtio_gpu_queue.c)
foreach(name host_test_display_broker host_test_virtio_gpu)
    target_include_directories(${name} PRIVATE
        ${BHARAT_VIRTIO_GPU_DIR} ${CMAKE_SOURCE_DIR}/core/lib/include)
endforeach()
add_test(NAME host_test_virtio_gpu COMMAND host_test_virtio_gpu)
foreach(name host_test_display_windows host_test_display_broker)
    target_include_directories(${name} PRIVATE
        ${BHARAT_DISPLAY_BROKER_DIR}
        ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
        ${CMAKE_SOURCE_DIR}/core/lib/cap/include
        ${CMAKE_SOURCE_DIR}/interface/include)
    target_compile_definitions(${name} PRIVATE BHARAT_HOST_TEST=1)
    target_link_libraries(${name} PRIVATE bharat_ui_tokens)
    add_test(NAME ${name} COMMAND ${name})
endforeach()

add_executable(host_test_input_service test_input_service.c
    ${CMAKE_SOURCE_DIR}/core/services/device/inputmgr/service.c
    ${CMAKE_SOURCE_DIR}/core/services/device/inputmgr/inputmgr.c
    ${CMAKE_SOURCE_DIR}/core/drivers/input/virtio_input/virtio_input_queue.c)
target_include_directories(host_test_input_service PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/device/inputmgr
    ${CMAKE_SOURCE_DIR}/core/services/device/inputmgr/include
    ${CMAKE_SOURCE_DIR}/core/drivers/input/virtio_input
    ${CMAKE_SOURCE_DIR}/core/drivers/input/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_SOURCE_DIR}/interface/include)
target_compile_definitions(host_test_input_service PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_input_service COMMAND host_test_input_service)

foreach(name host_test_input_handoff host_test_input_handoff_with_screen)
    add_executable(${name} test_input_handoff.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/device/input_handoff.c
        ${CMAKE_SOURCE_DIR}/core/drivers/virtio/pci/virtio_pci_regions.c
        ${CMAKE_SOURCE_DIR}/core/drivers/bus/pcie/pcie_host.c)
    target_include_directories(${name} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/drivers/include
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/hal/include
        ${CMAKE_SOURCE_DIR}/core/boot/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_SOURCE_DIR}/interface
        ${CMAKE_BINARY_DIR}/generated/include)
    target_compile_definitions(${name} PRIVATE BHARAT_HOST_TEST=1)
    add_test(NAME ${name} COMMAND ${name})
endforeach()
target_compile_definitions(host_test_input_handoff_with_screen PRIVATE TEST_HAS_SCREEN=1)
# The test describes the devices itself
set_property(SOURCE ${CMAKE_SOURCE_DIR}/core/kernel/src/device/input_handoff.c APPEND PROPERTY
    COMPILE_DEFINITIONS pci_enumerate=bh_test_pci_enumerate
                        pci_get_device_list=bh_test_pci_get_device_list)

add_executable(host_test_pci_interrupt test_pci_interrupt.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/device/pci_interrupt.c)
target_include_directories(host_test_pci_interrupt BEFORE PRIVATE
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/boot/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_BINARY_DIR}/generated/include)
target_compile_definitions(host_test_pci_interrupt PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_pci_interrupt COMMAND host_test_pci_interrupt)

add_executable(host_test_irq_cpus test_irq_cpus.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/irq/irq_core.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/cpu_partition.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/cpu_partition_validate.c)
target_include_directories(host_test_irq_cpus BEFORE PRIVATE
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/boot/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_BINARY_DIR}/generated/include)
target_compile_definitions(host_test_irq_cpus PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_irq_cpus COMMAND host_test_irq_cpus)

add_executable(host_test_watchdog test_watchdog.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/device/watchdog.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/device/virtual_watchdog.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/trap/syscall_status.c
    ${CMAKE_SOURCE_DIR}/core/drivers/watchdog/i6300esb.c)
target_compile_definitions(host_test_watchdog PRIVATE BHARAT_HOST_TEST=1
    BHARAT_ENABLE_HW_WATCHDOG=1 BHARAT_ENABLE_SW_WATCHDOG=1)
add_test(NAME host_test_watchdog COMMAND host_test_watchdog)

add_executable(host_test_service_supervision test_service_supervision.c
    ${CMAKE_SOURCE_DIR}/core/lib/supervision/heartbeat.c
    ${CMAKE_SOURCE_DIR}/core/lib/supervision/service_supervision.c
    ${CMAKE_SOURCE_DIR}/core/personalities/domain/automotive/auto_watchdog.c)
add_test(NAME host_test_service_supervision COMMAND host_test_service_supervision)

foreach(sm_test lifecycle harden)
    add_executable(host_test_servicemgr_${sm_test}
        "${CMAKE_SOURCE_DIR}/core/services/servicemgr/tests/test_servicemgr_${sm_test}.c"
        "${CMAKE_SOURCE_DIR}/core/services/servicemgr/tests/test_support.c"
        "${CMAKE_SOURCE_DIR}/core/services/servicemgr/servicemgr.c"
        "${CMAKE_SOURCE_DIR}/core/lib/ipc/src/ipc.c")
    get_target_property(sm_test_includes test_servicemgr INCLUDE_DIRECTORIES)
    target_include_directories(host_test_servicemgr_${sm_test} PRIVATE ${sm_test_includes})
    target_compile_definitions(host_test_servicemgr_${sm_test} PRIVATE BHARAT_HOST_TEST)
    add_test(NAME host_test_servicemgr_${sm_test} COMMAND host_test_servicemgr_${sm_test})
endforeach()

add_executable(host_test_sched_selection
    sched/test_sched_selection.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/constraint_apply.c)
target_include_directories(host_test_sched_selection PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/kernel/src/sched
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/boot/include
    ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
    ${CMAKE_BINARY_DIR}/generated/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_BINARY_DIR}/generated/include)
target_compile_definitions(host_test_sched_selection PRIVATE TESTING=1)
add_test(NAME host_test_sched_selection COMMAND host_test_sched_selection)
set_tests_properties(host_test_sched_selection PROPERTIES LABELS "scheduler")

add_executable(host_test_sched_retire
    sched/test_sched_retire.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_queue.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_deadline.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_runqueue.c
    ${CMAKE_SOURCE_DIR}/core/lib/rbtree/rbtree.c)
target_include_directories(host_test_sched_retire PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/kernel/src/sched
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/boot/include
    ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
    ${CMAKE_BINARY_DIR}/generated/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_BINARY_DIR}/generated/include)
target_compile_definitions(host_test_sched_retire PRIVATE TESTING=1)
add_test(NAME host_test_sched_retire COMMAND host_test_sched_retire)
set_tests_properties(host_test_sched_retire PROPERTIES LABELS "scheduler")

# The queue of deadlines in both forms, against a simple model
foreach(form IN ITEMS list tree)
    add_executable(host_test_sched_deadline_${form}
        sched/test_sched_deadline.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_deadline.c
        ${CMAKE_SOURCE_DIR}/core/lib/rbtree/rbtree.c)
    target_include_directories(host_test_sched_deadline_${form} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/hal/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_SOURCE_DIR}/core/boot/include
        ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_BINARY_DIR}/generated/include)
    target_compile_definitions(host_test_sched_deadline_${form} PRIVATE
        SCHED_DEADLINE_LIST=$<STREQUAL:${form},list>)
    add_test(NAME host_test_sched_deadline_${form} COMMAND host_test_sched_deadline_${form})
    set_tests_properties(host_test_sched_deadline_${form} PROPERTIES LABELS "scheduler")
endforeach()

# add_sched_test(name source [cpus profile]): the scheduler's own sources, with the configuration
# of the build or for that many CPUs and that memory profile
function(add_sched_test sched_test source)
    add_executable(${sched_test}
        ${source}
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_core.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_migrate.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_cpu_watch.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_idle.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_budget.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_queue.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_deadline.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_runqueue.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_wait.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/wait_source.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_thread.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_pi.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_policy.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_gp.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_rt.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_completion_protocol.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/constraint_apply.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_invariants.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_test_support.c
        ${CMAKE_SOURCE_DIR}/core/lib/rbtree/rbtree.c)
    target_include_directories(${sched_test} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched
        ${CMAKE_SOURCE_DIR}/core/hal/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_SOURCE_DIR}/core/boot/include
        ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
        ${CMAKE_BINARY_DIR}/generated/include
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_BINARY_DIR}/generated/include)
    target_compile_definitions(${sched_test} PRIVATE TESTING=1 BHARAT_ENABLE_KERNEL_SELFTESTS=1)
    add_test(NAME ${sched_test} COMMAND ${sched_test})
    set_tests_properties(${sched_test} PROPERTIES LABELS "scheduler")
    if(ARGC GREATER 2)
        target_include_directories(${sched_test} BEFORE PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/sched/config)
        target_compile_definitions(${sched_test} PRIVATE
            TEST_SUPPORTED_CORES=${ARGV2} TEST_PROFILE_${ARGV3}=1)
    endif()
endfunction()
add_sched_test(host_test_sched_migration sched/test_sched_migration.c)
add_sched_test(host_test_sched_local sched/test_sched_local.c)
add_sched_test(host_test_sched_budget sched/test_sched_budget.c)
target_compile_definitions(host_test_sched_budget PRIVATE BHARAT_SCHED_BUDGETS_TEST=1)
add_sched_test(host_test_sched_exact_waits sched/test_sched_exact_waits.c)
add_sched_test(host_test_sched_budget_timer sched/test_sched_budget_timer.c)
target_compile_definitions(host_test_sched_budget_timer PRIVATE BHARAT_SCHED_BUDGETS_TEST=1)
# 2 ms of 10 on CPU 0, nothing on CPU 1, and 1 ms on all others
add_sched_test(host_test_sched_system_time sched/test_sched_system_time.c 4 MMU_LITE)
target_compile_definitions(host_test_sched_system_time PRIVATE
    BHARAT_SCHED_BUDGETS_TEST=1 "TEST_SYSTEM_BUDGET_US=2000U,0U,1000U")
# Lock time: 1 ms of 10 on CPU 0, 2 ms on CPU 1, and none on all others
add_sched_test(host_test_sched_lock_time sched/test_sched_lock_time.c 4 MMU_LITE)
target_sources(host_test_sched_lock_time PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/src/process/user_thread.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/trap/syscall_status.c)
target_compile_definitions(host_test_sched_lock_time PRIVATE
    BHARAT_SCHED_BUDGETS_TEST=1 BHARAT_SCHED_BUDGET_REQUIRED=1 "TEST_LOCK_BUDGET_US=1000U,2000U,0U")
# A service works on the budget of who asks it, where programs need one and where they do not
foreach(loan_test host_test_sched_loan host_test_sched_loan_budget_required)
    add_sched_test(${loan_test} sched/test_sched_loan.c 4 MMU_LITE)
    target_sources(${loan_test} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/kernel/src/process/user_thread.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/trap/syscall_status.c)
    target_compile_definitions(${loan_test} PRIVATE BHARAT_SCHED_BUDGETS_TEST=1 BHARAT_IPC_URGENT_REQUESTS=1
        BHARAT_IPC_CALLER_PAYS=1 "TEST_SYSTEM_BUDGET_US=1000U" "TEST_LOCK_BUDGET_US=1000U")
endforeach()
target_compile_definitions(host_test_sched_loan_budget_required PRIVATE BHARAT_SCHED_BUDGET_REQUIRED=1)
add_sched_test(host_test_sched_budget_required sched/test_sched_budget_required.c)
target_sources(host_test_sched_budget_required PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/src/process/user_thread.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/trap/syscall_status.c)
target_compile_definitions(host_test_sched_budget_required PRIVATE
    BHARAT_SCHED_BUDGETS_TEST=1 BHARAT_SCHED_BUDGET_REQUIRED=1)
add_sched_test(host_test_sched_long_work sched/test_sched_long_work.c)
add_sched_test(host_test_sched_long_work_with_budgets sched/test_sched_long_work.c)
target_compile_definitions(host_test_sched_long_work_with_budgets PRIVATE BHARAT_SCHED_BUDGETS_TEST=1)
add_sched_test(host_test_sched_locks sched/test_sched_locks.c)
add_sched_test(host_test_sched_locks_one_cpu sched/test_sched_locks.c 1 MPU_ONLY)
add_sched_test(host_test_aspace_change sched/test_aspace_change.c)
target_sources(host_test_aspace_change PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/aspace/aspace_change.c)
foreach(lock_test host_test_sched_locks host_test_sched_locks_one_cpu host_test_aspace_change)
    target_sources(${lock_test} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/kernel/src/process/user_thread.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/trap/syscall_status.c)
endforeach()
add_executable(host_test_rt_response sched/test_rt_response.c)
target_include_directories(host_test_rt_response PRIVATE ${CMAKE_SOURCE_DIR}/core/lib/include)
target_compile_options(host_test_rt_response PRIVATE -UNDEBUG)
add_test(NAME host_test_rt_response COMMAND host_test_rt_response)
set_tests_properties(host_test_rt_response PROPERTIES LABELS "scheduler")

add_executable(host_test_arm64_tlb_range mm/test_arm64_tlb_range.c)
target_include_directories(host_test_arm64_tlb_range PRIVATE ${CMAKE_SOURCE_DIR}/core/arch/arm/arm64)
target_compile_options(host_test_arm64_tlb_range PRIVATE -UNDEBUG)
add_test(NAME host_test_arm64_tlb_range COMMAND host_test_arm64_tlb_range)
set_tests_properties(host_test_arm64_tlb_range PROPERTIES LABELS "vm")

add_executable(host_test_hold_histogram sched/test_hold_histogram.c)
target_include_directories(host_test_hold_histogram PRIVATE ${CMAKE_SOURCE_DIR}/quality/benchmarks/kernel)
target_compile_options(host_test_hold_histogram PRIVATE -UNDEBUG)
add_test(NAME host_test_hold_histogram COMMAND host_test_hold_histogram)
set_tests_properties(host_test_hold_histogram PROPERTIES LABELS "scheduler")
# The same as without budgets, for programs that have none
add_sched_test(host_test_sched_migration_with_budgets sched/test_sched_migration.c)
target_compile_definitions(host_test_sched_migration_with_budgets PRIVATE BHARAT_SCHED_BUDGETS_TEST=1)
add_sched_test(host_test_sched_one_cpu_mpu sched/test_sched_local.c 1 MPU_ONLY)
add_sched_test(host_test_sched_one_cpu_mmu_lite sched/test_sched_local.c 1 MMU_LITE)
add_sched_test(host_test_sched_one_cpu_mmu_full sched/test_sched_local.c 1 MMU_FULL)
add_sched_test(host_test_sched_capacity_2_cpus sched/test_sched_capacity.c 2 MMU_FULL)
add_sched_test(host_test_sched_capacity_2_cpus_mpu sched/test_sched_capacity.c 2 MPU_ONLY)
add_sched_test(host_test_sched_capacity_4_cpus sched/test_sched_capacity.c 4 MMU_FULL)
add_sched_test(host_test_sched_capacity_4_cpus_mmu_lite sched/test_sched_capacity.c 4 MMU_LITE)
add_sched_test(host_test_sched_capacity_32_cpus sched/test_sched_capacity.c 32 MMU_FULL)

add_executable(host_test_x86_tlb_request
    test_x86_tlb_request.c
    ${CMAKE_SOURCE_DIR}/core/arch/x86/x86_64/tlb_request.c)
target_include_directories(host_test_x86_tlb_request PRIVATE
    ${CMAKE_SOURCE_DIR}/core/arch/x86/x86_64
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/boot/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_BINARY_DIR}/generated/include)
add_test(NAME host_test_x86_tlb_request COMMAND host_test_x86_tlb_request)
set_tests_properties(host_test_x86_tlb_request PROPERTIES LABELS "memory")

add_executable(host_test_sched_diag
    sched/test_sched_diag.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_diag.c)
target_include_directories(host_test_sched_diag PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_BINARY_DIR}/generated/include)
# The level defaults to 0 (diagnostics compiled out); this test needs all of them.
target_compile_definitions(host_test_sched_diag PRIVATE BHARAT_SCHED_DIAG_COMPILE_LEVEL=2)
add_test(NAME host_test_sched_diag COMMAND host_test_sched_diag)
set_tests_properties(host_test_sched_diag PROPERTIES LABELS "scheduler")

add_executable(host_test_cpu_partition
    sched/test_cpu_partition.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/cpu_partition.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/cpu_partition_validate.c)
target_include_directories(host_test_cpu_partition PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/interface/include)
add_test(NAME host_test_cpu_partition COMMAND host_test_cpu_partition)
set_tests_properties(host_test_cpu_partition PROPERTIES LABELS "scheduler")

# Phase 3: Core IPC/Profile Tests
add_executable(test_ipc_profile test_ipc_profile.c ${CMAKE_SOURCE_DIR}/core/kernel/src/profile/profile.c ${CMAKE_SOURCE_DIR}/core/services/core/ipcmgr/ipc_traffic.c ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/ipc_profile_policy.c ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/mem_model.c)
target_include_directories(test_ipc_profile PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/include)
add_test(NAME host_test_ipc_profile COMMAND test_ipc_profile)
set_tests_properties(host_test_ipc_profile PROPERTIES LABELS "ipc")

add_executable(test_ipc_urpc_reliability test_ipc_urpc_reliability.c ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/contract_validate.c ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/ipc_status.c ${CMAKE_SOURCE_DIR}/core/services/core/ipcmgr/ipc_traffic.c ${CMAKE_SOURCE_DIR}/core/kernel/src/urpc/urpc_channel.c ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/ipc_profile_policy.c ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/mem_model.c ${CMAKE_SOURCE_DIR}/core/kernel/src/profile/profile.c)
target_include_directories(test_ipc_urpc_reliability PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/include)
add_test(NAME host_test_ipc_urpc_reliability COMMAND test_ipc_urpc_reliability)
set_tests_properties(host_test_ipc_urpc_reliability PROPERTIES LABELS "ipc")

add_executable(test_ipc_urpc_policy_rt_mpu test_ipc_urpc_policy_matrix.c ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/ipc_profile_policy.c ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/mem_model.c ${CMAKE_SOURCE_DIR}/core/kernel/src/profile/profile.c)
target_include_directories(test_ipc_urpc_policy_rt_mpu PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/include)
target_compile_definitions(test_ipc_urpc_policy_rt_mpu PRIVATE CONFIG_PROFILE_AUTOMOBILE=1 CONFIG_MEM_MODEL_MPU=1 BHARAT_KERNEL_PROFILE_RT=1 EXPECT_PREFER_URPC=1 EXPECT_ALLOW_BULK_IPC=0 EXPECT_URPC_MAX=32 EXPECT_CONTROL_TRANSPORT=IPC_TRANSPORT_URPC EXPECT_BULK_TRANSPORT=IPC_TRANSPORT_URPC)
add_test(NAME host_test_ipc_urpc_policy_rt_mpu COMMAND test_ipc_urpc_policy_rt_mpu)
set_tests_properties(host_test_ipc_urpc_policy_rt_mpu PROPERTIES LABELS "ipc")

add_executable(test_ipc_urpc_policy_gp_mmu_lite test_ipc_urpc_policy_matrix.c ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/ipc_profile_policy.c ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/mem_model.c ${CMAKE_SOURCE_DIR}/core/kernel/src/profile/profile.c)
target_include_directories(test_ipc_urpc_policy_gp_mmu_lite PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/include)
target_compile_definitions(test_ipc_urpc_policy_gp_mmu_lite PRIVATE CONFIG_MEM_MODEL_MMU_LITE=1 EXPECT_PREFER_URPC=0 EXPECT_ALLOW_BULK_IPC=1 EXPECT_URPC_MAX=64 EXPECT_CONTROL_TRANSPORT=IPC_TRANSPORT_ENDPOINT EXPECT_BULK_TRANSPORT=IPC_TRANSPORT_ENDPOINT)
add_test(NAME host_test_ipc_urpc_policy_gp_mmu_lite COMMAND test_ipc_urpc_policy_gp_mmu_lite)
set_tests_properties(host_test_ipc_urpc_policy_gp_mmu_lite PROPERTIES LABELS "ipc")

add_executable(test_ipc_urpc_policy_mix_mmu_full test_ipc_urpc_policy_matrix.c ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/ipc_profile_policy.c ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/mem_model.c ${CMAKE_SOURCE_DIR}/core/kernel/src/profile/profile.c)
target_include_directories(test_ipc_urpc_policy_mix_mmu_full PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/include)
target_compile_definitions(test_ipc_urpc_policy_mix_mmu_full PRIVATE BHARAT_KERNEL_PROFILE_MIX=1 BHARAT_PROFILE_MMU_FULL=1 EXPECT_PREFER_URPC=1 EXPECT_ALLOW_BULK_IPC=1 EXPECT_URPC_MAX=256 EXPECT_CONTROL_TRANSPORT=IPC_TRANSPORT_URPC EXPECT_BULK_TRANSPORT=IPC_TRANSPORT_ENDPOINT)
add_test(NAME host_test_ipc_urpc_policy_mix_mmu_full COMMAND test_ipc_urpc_policy_mix_mmu_full)
set_tests_properties(host_test_ipc_urpc_policy_mix_mmu_full PROPERTIES LABELS "ipc")

# Phase 3: Crypto Tests
add_executable(test_secure_mem
    test_secure_mem.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/crypto/secure_mem.c)
target_include_directories(test_secure_mem PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/interface/include)

add_test(NAME host_test_secure_mem COMMAND test_secure_mem)
set_tests_properties(host_test_secure_mem PROPERTIES LABELS "crypto;core")

add_executable(test_memops_conformance
    test_memops_conformance.c
    ${CMAKE_SOURCE_DIR}/core/arch/x86/x86_64/memops_fast_string.c
    ${CMAKE_SOURCE_DIR}/core/hal/common/memops/mem_scalar.c
    ${CMAKE_SOURCE_DIR}/core/hal/common/memops/mem_dispatch.c)
target_include_directories(test_memops_conformance PRIVATE ${CMAKE_SOURCE_DIR}/core/hal/include)
target_compile_options(test_memops_conformance PRIVATE
    -fno-builtin-memcpy -fno-builtin-memset -fno-builtin-memmove)
add_test(NAME host_test_memops_conformance COMMAND test_memops_conformance)

add_executable(host_test_fbui_widget_shares
    ${CMAKE_SOURCE_DIR}/quality/tests/ui/test_boot_progress.c
    ${CMAKE_SOURCE_DIR}/experience/user/ui/fbui/widgets/fb_widgets.c
    ${CMAKE_SOURCE_DIR}/experience/user/ui/fbui/widgets/fb_widgets_fraction.c)
target_include_directories(host_test_fbui_widget_shares PRIVATE ${CMAKE_SOURCE_DIR}/interface/include)
add_test(NAME host_test_fbui_widget_shares COMMAND host_test_fbui_widget_shares)

add_executable(test_crypto_protocol_dispatch services/test_crypto_protocol_dispatch.c ${CMAKE_SOURCE_DIR}/core/services/security/crypto/protocol.c ${CMAKE_SOURCE_DIR}/core/services/security/crypto/dispatch.c)
target_include_directories(test_crypto_protocol_dispatch PRIVATE ${CMAKE_SOURCE_DIR}/core/services/security/crypto ${CMAKE_SOURCE_DIR}/core/kernel/include)
add_test(NAME host_test_crypto_protocol_dispatch COMMAND test_crypto_protocol_dispatch)

add_executable(test_security_keystore
    test_security_keystore.c
    ${CMAKE_SOURCE_DIR}/core/services/security/crypto/key_store.c
    ${CMAKE_SOURCE_DIR}/core/services/security/crypto/drbg.c
)
target_include_directories(test_security_keystore PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/security/crypto
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_options(test_security_keystore PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_security_keystore COMMAND test_security_keystore)
set_tests_properties(host_test_security_keystore PROPERTIES LABELS "security;crypto")

add_executable(test_storage_integrity_e5s1
    ${CMAKE_SOURCE_DIR}/quality/tests/test_storage_integrity_e5s1.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/block/block.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/persistent/health.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/persistent/durability.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/persistent/event_log.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/persistent/config_store.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/persistent/rollback.c
    ${CMAKE_SOURCE_DIR}/core/drivers/block/memblk/memblk.c
    ${CMAKE_SOURCE_DIR}/core/services/security/crypto/key_store.c
    ${CMAKE_SOURCE_DIR}/core/services/security/crypto/drbg.c
)
target_include_directories(test_storage_integrity_e5s1 PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/services/security/crypto
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_definitions(test_storage_integrity_e5s1 PRIVATE
    BHARAT_ALLOW_INSECURE_TEST_KEYSTORE=1
)
target_compile_options(test_storage_integrity_e5s1 PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_storage_integrity_e5s1 COMMAND test_storage_integrity_e5s1)
set_tests_properties(host_test_storage_integrity_e5s1 PROPERTIES LABELS "storage;persistent;security")

add_executable(test_storage_lifecycle
    ${CMAKE_SOURCE_DIR}/quality/tests/test_storage_lifecycle.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/block/block.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/persistent/health.c
    ${CMAKE_SOURCE_DIR}/core/drivers/block/memblk/memblk.c
)
target_include_directories(test_storage_lifecycle PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_options(test_storage_lifecycle PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_storage_lifecycle COMMAND test_storage_lifecycle)
set_tests_properties(host_test_storage_lifecycle PROPERTIES LABELS "storage;lifecycle")

add_executable(test_storage_cache
    ${CMAKE_SOURCE_DIR}/quality/tests/test_storage_cache.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/cache/cache.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/block/block.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/profile.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/persistent/health.c
)
target_include_directories(test_storage_cache PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_options(test_storage_cache PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_storage_cache COMMAND test_storage_cache)
set_tests_properties(host_test_storage_cache PROPERTIES LABELS "storage;cache;integrity")

add_executable(test_storage_partition
    ${CMAKE_SOURCE_DIR}/quality/tests/host/test_storage_partition.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/partition/partition.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/volume/volume.c
)
target_include_directories(test_storage_partition PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_options(test_storage_partition PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_storage_partition COMMAND test_storage_partition)
set_tests_properties(host_test_storage_partition PROPERTIES LABELS "storage;partition;volume")

# BH-FS-P0-004A read-only FAT32 engine host tests and reference fixtures.
set(BH_FAT32_REF_DIR ${CMAKE_CURRENT_BINARY_DIR}/fat32_reference)
add_custom_target(fat32_reference_fixtures
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${BH_FAT32_REF_DIR}
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/quality/tests/host/fat32_image_gen.py
            ${BH_FAT32_REF_DIR}
    BYPRODUCTS
        ${BH_FAT32_REF_DIR}/fat32.img
        ${BH_FAT32_REF_DIR}/mbr_fat32.img
        ${BH_FAT32_REF_DIR}/gpt_fat32.img
    COMMENT "Generating independent FAT32 reference images"
)
add_executable(test_fat32
    ${CMAKE_SOURCE_DIR}/quality/tests/host/test_fat32.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/fs/fat32/fat32.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/volume/volume.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/partition/partition.c
)
target_include_directories(test_fat32 PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
target_compile_options(test_fat32 PRIVATE -UNDEBUG -Wall -Wextra)
add_dependencies(test_fat32 fat32_reference_fixtures)
add_test(NAME host_test_fat32 COMMAND test_fat32 ${BH_FAT32_REF_DIR})
set_tests_properties(host_test_fat32 PROPERTIES LABELS "storage;fat32;filesystem")

# BH-FS-P0-004C FAT32 integrity checker, recovery assessment and power-loss
# qualification host tests.
add_executable(test_fat32_check
    ${CMAKE_SOURCE_DIR}/quality/tests/host/test_fat32_check.c
    ${CMAKE_SOURCE_DIR}/quality/tests/host/fat32_power_sim.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/fs/fat32/fat32_check.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/fs/fat32/fat32.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/volume/volume.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/partition/partition.c
)
target_include_directories(test_fat32_check PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/quality/tests/host
)
target_compile_options(test_fat32_check PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME host_test_fat32_check COMMAND test_fat32_check)
set_tests_properties(host_test_fat32_check PROPERTIES LABELS "storage;fat32;integrity;powerloss")

add_executable(test_fat32_crash
    ${CMAKE_SOURCE_DIR}/quality/tests/host/test_fat32_crash.c
    ${CMAKE_SOURCE_DIR}/quality/tests/host/fat32_power_sim.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/fs/fat32/fat32_check.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/fs/fat32/fat32.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/volume/volume.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/partition/partition.c
)
target_include_directories(test_fat32_crash PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/quality/tests/host
)
target_compile_definitions(test_fat32_crash PRIVATE
    BH_STORAGE_ENABLE_FAT32_WRITE=1 BH_FAT32_ENABLE_WRITE=1)
target_compile_options(test_fat32_crash PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME host_test_fat32_crash COMMAND test_fat32_crash)
set_tests_properties(host_test_fat32_crash PROPERTIES LABELS "storage;fat32;powerloss;crash")

# BH-STORAGE-P0-007A portable SD protocol, adapter and virtual card host tests.
add_custom_target(sd_reference_fixtures
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/quality/tests/host/sd_fixture_gen.py
            ${BH_FAT32_REF_DIR}
    COMMENT "Generating independent SD metadata fixtures"
)
add_dependencies(sd_reference_fixtures fat32_reference_fixtures)
add_executable(test_sd_protocol
    ${CMAKE_SOURCE_DIR}/quality/tests/host/test_sd_protocol.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/sd/sd_protocol.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/sd/sd_block.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/sd/sd_virtual.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/fs/fat32/fat32.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/volume/volume.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/partition/partition.c
)
target_include_directories(test_sd_protocol PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
target_compile_options(test_sd_protocol PRIVATE -UNDEBUG -Wall -Wextra)
add_dependencies(test_sd_protocol sd_reference_fixtures)
add_test(NAME host_test_sd_protocol COMMAND test_sd_protocol ${BH_FAT32_REF_DIR})
set_tests_properties(host_test_sd_protocol PROPERTIES LABELS "storage;sd;fat32")

add_executable(test_storage_power_loss
    test_storage_power_loss.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/cache/cache.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/block/block.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/profile.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/persistent/health.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/persistent/durability.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/persistent/event_log.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/persistent/config_store.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/persistent/rollback.c
    ${CMAKE_SOURCE_DIR}/core/services/security/crypto/key_store.c
    ${CMAKE_SOURCE_DIR}/core/services/security/crypto/drbg.c
)
target_include_directories(test_storage_power_loss PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/core/services/security/crypto
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_definitions(test_storage_power_loss PRIVATE
    BHARAT_ALLOW_INSECURE_TEST_KEYSTORE=1
)
target_compile_options(test_storage_power_loss PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_storage_power_loss COMMAND test_storage_power_loss)
set_tests_properties(host_test_storage_power_loss PROPERTIES LABELS "storage;persistent;powerloss")

add_executable(test_flash_virt_nor
    ${CMAKE_SOURCE_DIR}/quality/tests/host/test_flash_virt_nor.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/fs/flash/flash_adapter.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/fs/flash/virt_nor.c
)
target_include_directories(test_flash_virt_nor PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
target_compile_options(test_flash_virt_nor PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_flash_virt_nor COMMAND test_flash_virt_nor)
set_tests_properties(host_test_flash_virt_nor PROPERTIES LABELS "storage;flash;virt_nor")

add_executable(test_filesystem_service
    test_filesystem_service.c
    ${CMAKE_SOURCE_DIR}/core/services/system/filesystem/main.c
)
target_include_directories(test_filesystem_service PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/system/filesystem
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_definitions(test_filesystem_service PRIVATE BHARAT_FS_NO_MAIN=1)
target_compile_options(test_filesystem_service PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_filesystem_service COMMAND test_filesystem_service)
set_tests_properties(host_test_filesystem_service PROPERTIES LABELS "storage;filesystem;security")

add_executable(test_filesystem_isolation
    test_filesystem_isolation.c
    ${CMAKE_SOURCE_DIR}/core/services/system/filesystem/main.c
    ${CMAKE_SOURCE_DIR}/core/services/system/filesystem/fd_mgr.c
    ${CMAKE_SOURCE_DIR}/core/services/system/filesystem/fd_mgr_path_helper.c
    ${CMAKE_SOURCE_DIR}/core/services/system/filesystem/mount_mgr.c
    ${CMAKE_SOURCE_DIR}/core/services/system/filesystem/vfs_stub.c
    ${CMAKE_SOURCE_DIR}/core/services/system/filesystem/ramfs/ramfs.c
)
target_include_directories(test_filesystem_isolation PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/system/filesystem
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_definitions(test_filesystem_isolation PRIVATE
    BHARAT_FS_TESTING=1 TESTING=1 BHARAT_FS_NO_MAIN=1)
target_compile_options(test_filesystem_isolation PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_filesystem_isolation COMMAND test_filesystem_isolation)
set_tests_properties(host_test_filesystem_isolation PROPERTIES LABELS "storage;filesystem;security")

add_executable(test_virtio_blk
    test_virtio_blk.c
    ${CMAKE_SOURCE_DIR}/core/drivers/block/virtio_blk/virtio_blk.c
    ${CMAKE_SOURCE_DIR}/core/drivers/block/virtio_blk/virtio_blk_queue.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/block/block.c
    ${CMAKE_SOURCE_DIR}/core/stacks/storage/persistent/health.c
)
target_include_directories(test_virtio_blk PRIVATE
    ${CMAKE_SOURCE_DIR}/core/drivers/block/virtio_blk
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_options(test_virtio_blk PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_virtio_blk COMMAND test_virtio_blk)
set_tests_properties(host_test_virtio_blk PROPERTIES LABELS "storage;virtio;block")

# Phase 3: NetMgr Tests
add_executable(test_netmgr_address_table services/test_netmgr_address_table.c ${CMAKE_SOURCE_DIR}/core/services/netmgr/src/address_table.c ${CMAKE_SOURCE_DIR}/core/lib/runtime/src/freestanding_string.c)
target_include_directories(test_netmgr_address_table PRIVATE ${CMAKE_SOURCE_DIR}/core/services/netmgr/src ${CMAKE_SOURCE_DIR}/core/services/netmgr/include ${CMAKE_SOURCE_DIR}/core/services/core/subsysmgr/include ${CMAKE_SOURCE_DIR}/core/lib/net/include ${CMAKE_SOURCE_DIR}/core/lib/runtime/include)
add_test(NAME host_test_netmgr_address_table COMMAND test_netmgr_address_table)

add_executable(test_pmm_pcache test_pmm_pcache.c ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/pmm/pmm_pcache.c)
target_include_directories(test_pmm_pcache PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/core/kernel/src ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/include ${CMAKE_SOURCE_DIR}/core/boot/include)
add_test(NAME host_test_pmm_pcache COMMAND test_pmm_pcache)
set_tests_properties(host_test_pmm_pcache PROPERTIES LABELS "pmm")

add_executable(test_irq_state test_irq_state.c)
target_include_directories(test_irq_state PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/core/hal/include)
add_test(NAME host_test_irq_state COMMAND test_irq_state)
add_executable(test_netmgr_interface_table services/test_netmgr_interface_table.c ${CMAKE_SOURCE_DIR}/core/services/netmgr/src/interface_table.c ${CMAKE_SOURCE_DIR}/core/lib/runtime/src/freestanding_string.c)
target_include_directories(test_netmgr_interface_table PRIVATE ${CMAKE_SOURCE_DIR}/core/services/netmgr/src ${CMAKE_SOURCE_DIR}/core/services/netmgr/include ${CMAKE_SOURCE_DIR}/core/services/core/subsysmgr/include ${CMAKE_SOURCE_DIR}/core/lib/net/include ${CMAKE_SOURCE_DIR}/core/lib/runtime/include)
add_test(NAME host_test_netmgr_interface_table COMMAND test_netmgr_interface_table)

add_executable(test_smp_tlb_active_cores
    test_smp_tlb_active_cores.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_shootdown.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_pending.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/tlb/tlb_stats.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/time/ktime.c
    ${CMAKE_SOURCE_DIR}/core/lib/msg/wire.c
    host_stubs.c
)
target_include_directories(test_smp_tlb_active_cores PRIVATE ${TLB_HOST_INCLUDES})
target_compile_definitions(test_smp_tlb_active_cores PRIVATE BHARAT_HOST_TEST=1 BHARAT_TLB_LEGACY_MAILBOX_FALLBACK=0)
add_test(NAME host_test_smp_tlb_active_cores COMMAND test_smp_tlb_active_cores)

# Memory host conformance expansion (2026-03-23)
# HAL contracts + generic PT/TLB contracts
add_executable(host_test_hal_pt_common ${CMAKE_SOURCE_DIR}/quality/tests/mm/pt_common_tests.c ${CMAKE_SOURCE_DIR}/core/hal/common/hal_pt.c host_stubs.c)
target_include_directories(host_test_hal_pt_common PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/boot/include)
add_test(NAME host_test_hal_pt_common COMMAND host_test_hal_pt_common)
set_tests_properties(host_test_hal_pt_common PROPERTIES LABELS "vm")

add_executable(host_test_hal_pt_fallbacks ${CMAKE_SOURCE_DIR}/quality/tests/test_hal_pt_fallbacks.c ${CMAKE_SOURCE_DIR}/core/hal/common/hal_pt.c host_stubs.c)
target_include_directories(host_test_hal_pt_fallbacks PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/boot/include)
add_test(NAME host_test_hal_pt_fallbacks COMMAND host_test_hal_pt_fallbacks)
set_tests_properties(host_test_hal_pt_fallbacks PROPERTIES LABELS "vm")

add_executable(host_test_hal_caps_consistency ${CMAKE_SOURCE_DIR}/quality/tests/test_hal_caps_consistency.c ${CMAKE_SOURCE_DIR}/core/hal/common/hal_pt.c host_stubs.c)
target_include_directories(host_test_hal_caps_consistency PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/boot/include)
add_test(NAME host_test_hal_caps_consistency COMMAND host_test_hal_caps_consistency)

add_executable(host_test_mon_vm test_mon_vm.c host_stubs.c ${CMAKE_SOURCE_DIR}/core/services/system/monitord/mon_vm_dispatch.c ${CMAKE_SOURCE_DIR}/core/services/system/monitord/mon_vm_service.c ${CMAKE_SOURCE_DIR}/core/kernel/src/monitor/mon_vm_state.c ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/aspace/vm_space.c ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/distributed/vm_mapping.c)
target_include_directories(host_test_mon_vm PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/core/kernel/src ${CMAKE_SOURCE_DIR}/core/kernel/src/monitor ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/include)
add_test(NAME host_test_mon_vm COMMAND host_test_mon_vm)
set_tests_properties(host_test_mon_vm PROPERTIES LABELS "vm")

# VMM / ASpace / VM base-object conformance currently remains in top-level tests
# (`test_vmm_aspace`) due additional prot-domain and arch-cap dependencies.

# Private memory whose pages come when they are touched, and the same where all of them are
# there from the start
foreach(variant demand_region no_demand_paging)
    add_executable(test_${variant}
        mm/test_demand_region.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/demand_region.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/shared_pages.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_refcount.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/fault/fault.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/user_range.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/objects/vm_object_refcount.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/aspace/aspace.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_access.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/mem_model.c
        host_stubs.c
    )
    target_include_directories(test_${variant} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/kernel/src
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_SOURCE_DIR}/core/boot/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_BINARY_DIR}/generated/include
    )
    target_compile_definitions(test_${variant} PRIVATE BHARAT_HOST_TEST=1 TESTING=1 BHARAT_PROFILE_MMU_FULL=1)
    target_compile_options(test_${variant} PRIVATE -UNDEBUG)
    add_test(NAME host_test_${variant} COMMAND test_${variant})
    set_tests_properties(host_test_${variant} PROPERTIES LABELS "mm;vm")
endforeach()
target_include_directories(test_no_demand_paging BEFORE PRIVATE mm/no_demand_paging)

# Another program in the place of one that runs
add_executable(test_process_replace
    process/test_process_replace.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/process/process_replace.c
)
target_include_directories(test_process_replace PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_BINARY_DIR}/generated/include
)
target_compile_definitions(test_process_replace PRIVATE BHARAT_HOST_TEST=1 TESTING=1)
add_test(NAME host_test_process_replace COMMAND test_process_replace)
set_tests_properties(host_test_process_replace PROPERTIES LABELS "process")

# Loading a program where any step may fail, with page tables and with an MPU
foreach(variant mmu mpu)
    add_executable(test_user_image_loader_${variant}
        process/test_user_image_loader.c
        ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_load_plan.c
        ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_parser.c
    )
    target_include_directories(test_user_image_loader_${variant} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/kernel/src
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_SOURCE_DIR}/core/boot/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_BINARY_DIR}/generated/include
    )
    target_compile_definitions(test_user_image_loader_${variant} PRIVATE BHARAT_HOST_TEST=1 TESTING=1)
    target_compile_options(test_user_image_loader_${variant} PRIVATE -UNDEBUG -fsanitize=address,undefined)
    target_link_options(test_user_image_loader_${variant} PRIVATE -fsanitize=address,undefined)
    add_test(NAME host_test_user_image_loader_${variant} COMMAND test_user_image_loader_${variant})
    set_tests_properties(host_test_user_image_loader_${variant} PROPERTIES LABELS "mm;process")
endforeach()
target_compile_definitions(test_user_image_loader_mmu PRIVATE BHARAT_PROFILE_MMU_FULL=1)
target_compile_definitions(test_user_image_loader_mpu PRIVATE BHARAT_PROFILE_MPU_ONLY=1)

# Fault engine, address space and object model only; PMM, TLB, protection domain
# and page-table backends are replaced by the fakes in the test.
add_executable(host_test_vmm_fault
    ${CMAKE_SOURCE_DIR}/quality/tests/test_vmm_fault.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/fault/fault.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/demand_region.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/shared_pages.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_refcount.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/objects/vm_object.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/objects/vm_object_refcount.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/aspace/aspace.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_access.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/vm/aspace/vm_region_index.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/mem_model.c
    host_stubs.c
)
target_include_directories(host_test_vmm_fault PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/kernel/src
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/boot/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_BINARY_DIR}/generated/include
)
target_compile_definitions(host_test_vmm_fault PRIVATE TESTING=1 BHARAT_PROFILE_MMU_FULL=1)
add_test(NAME host_test_vmm_fault COMMAND host_test_vmm_fault)
set_tests_properties(host_test_vmm_fault PROPERTIES LABELS "vm")

add_executable(test_uapi_abi test_uapi_abi.c)
target_include_directories(test_uapi_abi PRIVATE ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/interface/uapi ${CMAKE_BINARY_DIR}/generated/include)

add_executable(host_test_syscall_return_x86_64
    syscall/test_syscall_extract_x86_64.c
    ${CMAKE_SOURCE_DIR}/core/arch/x86/x86_64/syscall_extract.c)
target_include_directories(host_test_syscall_return_x86_64 PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/arch/x86/x86_64/include
    ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
    ${CMAKE_BINARY_DIR}/generated/include
    ${CMAKE_BINARY_DIR}/generated/include
    ${CMAKE_SOURCE_DIR}/interface/include)
add_test(NAME host_test_syscall_return_x86_64 COMMAND host_test_syscall_return_x86_64)
add_test(NAME host_test_uapi_abi COMMAND test_uapi_abi)

add_executable(host_test_hmem_lifecycle
    mm/test_hmem_lifecycle.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/hmem.c)
target_include_directories(host_test_hmem_lifecycle PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
    ${CMAKE_BINARY_DIR}/generated/include)
target_link_libraries(host_test_hmem_lifecycle PRIVATE Threads::Threads)
add_test(NAME host_test_hmem_lifecycle COMMAND host_test_hmem_lifecycle)
set_tests_properties(host_test_hmem_lifecycle PROPERTIES LABELS "mm;hmem")

add_executable(host_test_hmem_syscall
    mm/test_hmem_syscall.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/hmem.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/personality/native/native_syscall_handlers.c)
target_include_directories(host_test_hmem_syscall PRIVATE ${TLB_HOST_INCLUDES})
target_compile_definitions(host_test_hmem_syscall PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(host_test_hmem_syscall PRIVATE -UNDEBUG -ffunction-sections -fdata-sections)
target_link_options(host_test_hmem_syscall PRIVATE -Wl,--gc-sections)
add_test(NAME host_test_hmem_syscall COMMAND host_test_hmem_syscall)
set_tests_properties(host_test_hmem_syscall PROPERTIES LABELS "mm;hmem;syscall")

add_executable(host_test_robotics_demo
    robotics/test_robotics_demo.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/virtual/virtual_sensors.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/virtual/virtual_encoder.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/replay/sensor_trace_replay.c
    ${CMAKE_SOURCE_DIR}/core/drivers/actuator/virtual/virtual_motors.c
    ${CMAKE_SOURCE_DIR}/core/services/device/sensormgr/sensormgr.c
    ${CMAKE_SOURCE_DIR}/core/services/device/actuator_mgr/actuator_mgr.c
    ${CMAKE_SOURCE_DIR}/core/platform/qemu/robot/robot_platform.c
    ${CMAKE_SOURCE_DIR}/core/stacks/robotics/robotics_demo.c)
target_include_directories(host_test_robotics_demo PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/interface/include)
add_test(NAME host_test_robotics_demo COMMAND host_test_robotics_demo)

add_executable(host_test_robotics_control
    robotics/test_robotics_control.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/virtual/virtual_sensors.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/virtual/virtual_encoder.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/replay/sensor_trace_replay.c
    ${CMAKE_SOURCE_DIR}/core/drivers/actuator/virtual/virtual_motors.c
    ${CMAKE_SOURCE_DIR}/core/services/device/sensormgr/sensormgr.c
    ${CMAKE_SOURCE_DIR}/core/services/device/actuator_mgr/actuator_mgr.c
    ${CMAKE_SOURCE_DIR}/core/platform/qemu/robot/robot_platform.c
    ${CMAKE_SOURCE_DIR}/core/stacks/robotics/robotics_demo.c)
target_include_directories(host_test_robotics_control PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/interface/include)
add_test(NAME host_test_robotics_control COMMAND host_test_robotics_control)
set_tests_properties(host_test_robotics_control PROPERTIES LABELS "robotics;simulation")

add_executable(host_test_robotics_bh_rob_004a
    robotics/test_robotics_bh_rob_004a.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/virtual/virtual_sensors.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/virtual/virtual_encoder.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/replay/sensor_trace_replay.c
    ${CMAKE_SOURCE_DIR}/core/drivers/actuator/virtual/virtual_motors.c
    ${CMAKE_SOURCE_DIR}/core/services/device/sensormgr/sensormgr.c
    ${CMAKE_SOURCE_DIR}/core/services/device/actuator_mgr/actuator_mgr.c
    ${CMAKE_SOURCE_DIR}/core/platform/qemu/robot/robot_platform.c
    ${CMAKE_SOURCE_DIR}/core/stacks/robotics/robotics_demo.c
    ${CMAKE_SOURCE_DIR}/core/stacks/robotics/navigation.c)
target_include_directories(host_test_robotics_bh_rob_004a PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/interface/include)
add_test(NAME host_test_robotics_bh_rob_004a COMMAND host_test_robotics_bh_rob_004a)
set_tests_properties(host_test_robotics_bh_rob_004a PROPERTIES LABELS "robotics;simulation")

add_executable(host_test_robotics_bh_rob_004b
    robotics/test_robotics_bh_rob_004b.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/virtual/virtual_sensors.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/virtual/virtual_encoder.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/replay/sensor_trace_replay.c
    ${CMAKE_SOURCE_DIR}/core/drivers/actuator/virtual/virtual_motors.c
    ${CMAKE_SOURCE_DIR}/core/services/device/sensormgr/sensormgr.c
    ${CMAKE_SOURCE_DIR}/core/services/device/actuator_mgr/actuator_mgr.c
    ${CMAKE_SOURCE_DIR}/core/platform/qemu/robot/robot_platform.c
    ${CMAKE_SOURCE_DIR}/core/stacks/robotics/robotics_demo.c
    ${CMAKE_SOURCE_DIR}/core/stacks/robotics/navigation.c)
target_include_directories(host_test_robotics_bh_rob_004b PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/interface/include)
add_test(NAME host_test_robotics_bh_rob_004b COMMAND host_test_robotics_bh_rob_004b)
set_tests_properties(host_test_robotics_bh_rob_004b PROPERTIES LABELS "robotics;simulation")

set(BH_ROBOTICS_FLEET_HOST_SOURCES
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/virtual/virtual_sensors.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/virtual/virtual_encoder.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/replay/sensor_trace_replay.c
    ${CMAKE_SOURCE_DIR}/core/drivers/actuator/virtual/virtual_motors.c
    ${CMAKE_SOURCE_DIR}/core/services/device/sensormgr/sensormgr.c
    ${CMAKE_SOURCE_DIR}/core/services/device/actuator_mgr/actuator_mgr.c
    ${CMAKE_SOURCE_DIR}/core/platform/qemu/robot/robot_platform.c
    ${CMAKE_SOURCE_DIR}/core/stacks/robotics/robotics_demo.c
    ${CMAKE_SOURCE_DIR}/core/stacks/robotics/navigation.c
    ${CMAKE_SOURCE_DIR}/core/stacks/robotics/fleet.c
    ${CMAKE_SOURCE_DIR}/core/stacks/robotics/fleet_oracle.c
    ${CMAKE_SOURCE_DIR}/core/stacks/robotics/fleet_warehouse.c
)

add_executable(host_test_fleet_bh_rob_011a
    robotics/test_fleet_bh_rob_011a.c
    ${BH_ROBOTICS_FLEET_HOST_SOURCES})
target_include_directories(host_test_fleet_bh_rob_011a PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/interface/include)
add_test(NAME host_test_fleet_bh_rob_011a COMMAND host_test_fleet_bh_rob_011a)
set_tests_properties(host_test_fleet_bh_rob_011a PROPERTIES LABELS "robotics;fleet;simulation")

add_executable(host_robotics_warehouse_demo
    robotics/warehouse_fleet_demo.c
    ${BH_ROBOTICS_FLEET_HOST_SOURCES})
target_include_directories(host_robotics_warehouse_demo PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/interface/include)
add_test(NAME host_robotics_warehouse_demo COMMAND host_robotics_warehouse_demo)
set_tests_properties(host_robotics_warehouse_demo PROPERTIES LABELS "robotics;fleet;demo")

add_executable(host_test_sensor_acquisition
    services/test_sensor_acquisition.c
    ${CMAKE_SOURCE_DIR}/core/services/device/sensormgr/sensormgr.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/virtual/virtual_sensors.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/virtual/virtual_encoder.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/replay/sensor_trace_replay.c)
target_include_directories(host_test_sensor_acquisition PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/interface/include)
target_compile_definitions(host_test_sensor_acquisition PRIVATE BHARAT_HOST_TEST BH_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME host_test_sensor_acquisition COMMAND host_test_sensor_acquisition)

add_executable(test_vehicle_sensor_time
    test_vehicle_sensor_time.c
    ${CMAKE_SOURCE_DIR}/core/services/can/canmgr/main.c
    ${CMAKE_SOURCE_DIR}/core/services/can/canmgr/subscriptions.c
    ${CMAKE_SOURCE_DIR}/core/services/can/cangw/gateway.c
    ${CMAKE_SOURCE_DIR}/core/services/can/candiag/diag_service.c
    ${CMAKE_SOURCE_DIR}/core/stacks/can/core/can_filter.c
    ${CMAKE_SOURCE_DIR}/core/services/sensor_hub/plausibility.c
    ${CMAKE_SOURCE_DIR}/core/services/sensor_hub/freshness.c
    ${CMAKE_SOURCE_DIR}/core/services/sensor_hub/registry.c
    ${CMAKE_SOURCE_DIR}/core/services/time_sync/drift.c
    ${CMAKE_SOURCE_DIR}/core/services/time_sync/quality.c
)
target_include_directories(test_vehicle_sensor_time PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/can
    ${CMAKE_SOURCE_DIR}/core/services/include
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
target_compile_definitions(test_vehicle_sensor_time PRIVATE BHARAT_CAN_NO_MAIN=1)
target_compile_options(test_vehicle_sensor_time PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_vehicle_sensor_time COMMAND test_vehicle_sensor_time)
set_tests_properties(host_test_vehicle_sensor_time PROPERTIES LABELS "can;sensor;time;vehicle")

add_executable(test_ntp_client
    services/test_ntp_client.c
    ${CMAKE_SOURCE_DIR}/core/services/time_sync/ntp_packet.c
    ${CMAKE_SOURCE_DIR}/core/services/time_sync/ntp_timestamp.c
    ${CMAKE_SOURCE_DIR}/core/services/time_sync/ntp_client.c
    ${CMAKE_SOURCE_DIR}/core/services/time_sync/ntp_sim.c
)
target_include_directories(test_ntp_client PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/include
)
target_compile_options(test_ntp_client PRIVATE -UNDEBUG -Wall -Wextra -Werror -pedantic)
add_test(NAME host_test_ntp_client COMMAND test_ntp_client)
set_tests_properties(host_test_ntp_client PROPERTIES LABELS "time;ntp;service")

add_executable(test_ptp_003a
    services/test_ptp_003a.c
    ${CMAKE_SOURCE_DIR}/core/services/time_sync/ptp_packet.c
    ${CMAKE_SOURCE_DIR}/core/services/time_sync/ptp_timestamp.c
    ${CMAKE_SOURCE_DIR}/core/services/time_sync/ptp_engine.c
    ${CMAKE_SOURCE_DIR}/core/services/time_sync/ptp_sim.c
    ${CMAKE_SOURCE_DIR}/core/drivers/devices/ptp_clock/ptp_clock.c
)
target_include_directories(test_ptp_003a PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/include
    ${CMAKE_SOURCE_DIR}/core/drivers/include
)
target_compile_options(test_ptp_003a PRIVATE -UNDEBUG -Wall -Wextra -Werror -pedantic)
add_test(NAME host_test_ptp_003a COMMAND test_ptp_003a)
set_tests_properties(host_test_ptp_003a PROPERTIES LABELS "time;ptp;service;host")

add_executable(test_vehicle_signals
    stacks/can/test_vehicle_signals.c
    ${CMAKE_SOURCE_DIR}/core/stacks/vehicle/signals/bh_vehicle_signals.c
)
target_include_directories(test_vehicle_signals PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/vehicle/include
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_compile_options(test_vehicle_signals PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_vehicle_signals COMMAND test_vehicle_signals)
set_tests_properties(host_test_vehicle_signals PROPERTIES LABELS "vehicle;can;signals")

add_executable(test_isotp_host
    stacks/can/test_isotp.c
    ${CMAKE_SOURCE_DIR}/core/stacks/can/isotp/isotp.c
)
target_include_directories(test_isotp_host PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_compile_options(test_isotp_host PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_isotp_host COMMAND test_isotp_host)
set_tests_properties(host_test_isotp_host PROPERTIES LABELS "can;isotp;transport")

add_executable(test_uds_host
    stacks/can/test_uds.c
    ${CMAKE_SOURCE_DIR}/core/stacks/can/uds/uds.c
)
target_include_directories(test_uds_host PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_compile_options(test_uds_host PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_uds_host COMMAND test_uds_host)
set_tests_properties(host_test_uds_host PROPERTIES LABELS "can;uds;diagnostics")

add_executable(test_can_service_runtime
    test_can_service_runtime.c
    ${CMAKE_SOURCE_DIR}/core/services/can/canmgr/main.c
    ${CMAKE_SOURCE_DIR}/core/services/can/canmgr/subscriptions.c
    ${CMAKE_SOURCE_DIR}/core/services/can/cangw/gateway.c
    ${CMAKE_SOURCE_DIR}/core/services/can/candiag/diag_service.c
    ${CMAKE_SOURCE_DIR}/core/stacks/can/core/can_filter.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_validate.c
)
target_include_directories(test_can_service_runtime PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/can
    ${CMAKE_SOURCE_DIR}/core/services/include
    ${CMAKE_SOURCE_DIR}/core/services/common/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_compile_definitions(test_can_service_runtime PRIVATE BHARAT_CAN_NO_MAIN=1 BHARAT_CAN_TEST_RUNTIME=1)
target_compile_options(test_can_service_runtime PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_can_service_runtime COMMAND test_can_service_runtime)
set_tests_properties(host_test_can_service_runtime PROPERTIES LABELS "can;vehicle;runtime")

add_subdirectory(${CMAKE_SOURCE_DIR}/examples/vehicle/multi_ecu
                 ${CMAKE_CURRENT_BINARY_DIR}/automotive_multi_ecu)

add_executable(test_can_client_sdk
    test_can_client_sdk.c
    ${CMAKE_SOURCE_DIR}/core/lib/can_client/src/can_client.c
    ${CMAKE_SOURCE_DIR}/core/lib/can_client/src/can_client_native_ipc.c
    ${CMAKE_SOURCE_DIR}/core/services/can/canmgr/main.c
    ${CMAKE_SOURCE_DIR}/core/services/can/canmgr/subscriptions.c
    ${CMAKE_SOURCE_DIR}/core/services/can/cangw/gateway.c
    ${CMAKE_SOURCE_DIR}/core/services/can/candiag/diag_service.c
    ${CMAKE_SOURCE_DIR}/core/drivers/class/can/can_controller_core.c
    ${CMAKE_SOURCE_DIR}/core/drivers/devices/virt_can/virt_can.c
    ${CMAKE_SOURCE_DIR}/core/stacks/can/core/can_filter.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_validate.c
)
target_include_directories(test_can_client_sdk PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/can_client/include
    ${CMAKE_SOURCE_DIR}/core/services/can
    ${CMAKE_SOURCE_DIR}/core/services/include
    ${CMAKE_SOURCE_DIR}/core/services/common/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_compile_definitions(test_can_client_sdk PRIVATE BHARAT_CAN_NO_MAIN=1 BHARAT_CAN_TEST_RUNTIME=1)
target_compile_options(test_can_client_sdk PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_can_client_sdk COMMAND test_can_client_sdk)
set_tests_properties(host_test_can_client_sdk PROPERTIES LABELS "can;vehicle;sdk")

add_executable(test_multi_ecu_sim
    test_multi_ecu_sim.c
    ${CMAKE_SOURCE_DIR}/examples/vehicle/multi_ecu/src/ecu_battery.c
    ${CMAKE_SOURCE_DIR}/examples/vehicle/multi_ecu/src/ecu_motor.c
    ${CMAKE_SOURCE_DIR}/examples/vehicle/multi_ecu/src/ecu_thermal.c
    ${CMAKE_SOURCE_DIR}/examples/vehicle/multi_ecu/src/ecu_diag.c
    ${CMAKE_SOURCE_DIR}/examples/vehicle/multi_ecu/src/central_monitor.c
    ${CMAKE_CURRENT_BINARY_DIR}/automotive_multi_ecu/generated/vehicle_signal_catalogue.c
    ${CMAKE_SOURCE_DIR}/core/lib/can_client/src/can_client.c
    ${CMAKE_SOURCE_DIR}/core/lib/can_client/src/can_client_native_ipc.c
    ${CMAKE_SOURCE_DIR}/core/stacks/can/core/can_filter.c
    ${CMAKE_SOURCE_DIR}/core/stacks/can/isotp/isotp.c
    ${CMAKE_SOURCE_DIR}/core/stacks/can/uds/uds.c
    ${CMAKE_SOURCE_DIR}/core/stacks/vehicle/signals/bh_vehicle_signals.c
    ${CMAKE_SOURCE_DIR}/core/services/can/canmgr/main.c
    ${CMAKE_SOURCE_DIR}/core/services/can/canmgr/subscriptions.c
    ${CMAKE_SOURCE_DIR}/core/services/can/cangw/gateway.c
    ${CMAKE_SOURCE_DIR}/core/services/can/candiag/diag_service.c
    ${CMAKE_SOURCE_DIR}/core/drivers/class/can/can_controller_core.c
    ${CMAKE_SOURCE_DIR}/core/drivers/devices/virt_can/virt_can.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_validate.c
)
add_dependencies(test_multi_ecu_sim bharat_automotive_multi_ecu_demo)
target_include_directories(test_multi_ecu_sim PRIVATE
    ${CMAKE_SOURCE_DIR}/examples/vehicle/multi_ecu/include
    ${CMAKE_CURRENT_BINARY_DIR}/automotive_multi_ecu/generated
    ${CMAKE_SOURCE_DIR}/core/lib/can_client/include
    ${CMAKE_SOURCE_DIR}/core/stacks/vehicle/include
    ${CMAKE_SOURCE_DIR}/core/services/can
    ${CMAKE_SOURCE_DIR}/core/services/include
    ${CMAKE_SOURCE_DIR}/core/services/common/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_compile_definitions(test_multi_ecu_sim PRIVATE BHARAT_CAN_NO_MAIN=1 BHARAT_CAN_TEST_RUNTIME=1)
target_compile_options(test_multi_ecu_sim PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_multi_ecu_sim COMMAND test_multi_ecu_sim)
set_tests_properties(host_test_multi_ecu_sim PROPERTIES LABELS "can;vehicle;automotive;demo")

add_executable(test_can_busoff_recovery
    services/test_can_busoff_recovery.c
    ${CMAKE_SOURCE_DIR}/core/drivers/class/can/can_controller_core.c
    ${CMAKE_SOURCE_DIR}/core/drivers/devices/virt_can/virt_can.c
    ${CMAKE_SOURCE_DIR}/core/stacks/can/core/can_filter.c
)
target_include_directories(test_can_busoff_recovery PRIVATE
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
target_compile_options(test_can_busoff_recovery PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_can_busoff_recovery COMMAND test_can_busoff_recovery)
set_tests_properties(host_test_can_busoff_recovery PROPERTIES LABELS "can;vehicle;driver")

set(CAN_VIRTUAL_DEMO_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/can_virtual_ecu_demo")
set(CAN_VIRTUAL_DEMO_CATALOGUE_H
    "${CAN_VIRTUAL_DEMO_GENERATED_DIR}/vehicle_signal_catalogue.h")
set(CAN_VIRTUAL_DEMO_CATALOGUE_C
    "${CAN_VIRTUAL_DEMO_GENERATED_DIR}/vehicle_signal_catalogue.c")
add_custom_command(
    OUTPUT
        "${CAN_VIRTUAL_DEMO_CATALOGUE_H}"
        "${CAN_VIRTUAL_DEMO_CATALOGUE_C}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CAN_VIRTUAL_DEMO_GENERATED_DIR}"
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/vehicle/dbc_codegen.py"
        --input "${CMAKE_SOURCE_DIR}/examples/vehicle/battery.dbc"
        --mapping "${CMAKE_SOURCE_DIR}/examples/vehicle/battery_virtual.mapping.json"
        --output-dir "${CAN_VIRTUAL_DEMO_GENERATED_DIR}"
    DEPENDS
        "${CMAKE_SOURCE_DIR}/tools/vehicle/dbc_codegen.py"
        "${CMAKE_SOURCE_DIR}/examples/vehicle/battery.dbc"
        "${CMAKE_SOURCE_DIR}/examples/vehicle/battery_virtual.mapping.json"
    VERBATIM
)
add_executable(test_can_virtual_pipeline
    services/test_can_virtual_pipeline.c
    "${CAN_VIRTUAL_DEMO_CATALOGUE_C}"
    ${CMAKE_SOURCE_DIR}/core/services/can/canmgr/main.c
    ${CMAKE_SOURCE_DIR}/core/services/can/canmgr/subscriptions.c
    ${CMAKE_SOURCE_DIR}/core/services/can/cangw/gateway.c
    ${CMAKE_SOURCE_DIR}/core/services/can/candiag/diag_service.c
    ${CMAKE_SOURCE_DIR}/core/drivers/class/can/can_controller_core.c
    ${CMAKE_SOURCE_DIR}/core/drivers/devices/virt_can/virt_can.c
    ${CMAKE_SOURCE_DIR}/core/stacks/can/core/can_filter.c
    ${CMAKE_SOURCE_DIR}/core/stacks/can/isotp/isotp.c
    ${CMAKE_SOURCE_DIR}/core/stacks/can/uds/uds.c
    ${CMAKE_SOURCE_DIR}/core/stacks/vehicle/signals/bh_vehicle_signals.c
)
target_include_directories(test_can_virtual_pipeline PRIVATE
    "${CAN_VIRTUAL_DEMO_GENERATED_DIR}"
    ${CMAKE_SOURCE_DIR}/core/services/can
    ${CMAKE_SOURCE_DIR}/core/services/include
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/core/stacks/vehicle/include
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_compile_definitions(test_can_virtual_pipeline PRIVATE BHARAT_CAN_NO_MAIN=1)
target_compile_options(test_can_virtual_pipeline PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_can_virtual_pipeline COMMAND test_can_virtual_pipeline)
set_tests_properties(host_test_can_virtual_pipeline PROPERTIES LABELS "can;vehicle;transport;diagnostics;driver")

add_executable(test_can_gateway
    services/test_can_gateway.c
    ${CMAKE_SOURCE_DIR}/core/services/can/canmgr/subscriptions.c
    ${CMAKE_SOURCE_DIR}/core/services/can/cangw/gateway.c
    ${CMAKE_SOURCE_DIR}/core/stacks/can/core/can_filter.c
)
target_include_directories(test_can_gateway PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/can
    ${CMAKE_SOURCE_DIR}/core/services/include
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
target_compile_options(test_can_gateway PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_can_gateway COMMAND test_can_gateway)
set_tests_properties(host_test_can_gateway PROPERTIES LABELS "can;vehicle;gateway")

add_executable(test_can_subscriptions
    services/test_can_subscriptions.c
    ${CMAKE_SOURCE_DIR}/core/services/can/canmgr/subscriptions.c
    ${CMAKE_SOURCE_DIR}/core/stacks/can/core/can_filter.c
)
target_include_directories(test_can_subscriptions PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/can
    ${CMAKE_SOURCE_DIR}/core/services/include
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
target_compile_options(test_can_subscriptions PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_can_subscriptions COMMAND test_can_subscriptions)
set_tests_properties(host_test_can_subscriptions PROPERTIES LABELS "can;vehicle;subscriptions")

set(POWER_MODE_TEST_SOURCES
    ${CMAKE_SOURCE_DIR}/core/services/power_mode/state_machine.c
    ${CMAKE_SOURCE_DIR}/core/services/power_mode/clients.c
    ${CMAKE_SOURCE_DIR}/core/services/power_mode/policy.c
)
set(POWER_MODE_TEST_INCLUDES
    ${CMAKE_SOURCE_DIR}/core/services/include
    ${CMAKE_SOURCE_DIR}/interface/include
)

add_executable(test_power_mode_state_machine
    services/test_power_mode_state_machine.c
    ${POWER_MODE_TEST_SOURCES}
)
target_include_directories(test_power_mode_state_machine PRIVATE ${POWER_MODE_TEST_INCLUDES})
target_compile_options(test_power_mode_state_machine PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_power_mode_state_machine COMMAND test_power_mode_state_machine)
set_tests_properties(host_test_power_mode_state_machine PROPERTIES LABELS "power;vehicle")

add_executable(test_power_mode_callbacks
    services/test_power_mode_callbacks.c
    ${POWER_MODE_TEST_SOURCES}
)
target_include_directories(test_power_mode_callbacks PRIVATE ${POWER_MODE_TEST_INCLUDES})
target_compile_options(test_power_mode_callbacks PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_power_mode_callbacks COMMAND test_power_mode_callbacks)
set_tests_properties(host_test_power_mode_callbacks PROPERTIES LABELS "power;vehicle")

add_executable(test_power_mode_limp_home
    services/test_power_mode_limp_home.c
    ${POWER_MODE_TEST_SOURCES}
)
target_include_directories(test_power_mode_limp_home PRIVATE ${POWER_MODE_TEST_INCLUDES})
target_compile_options(test_power_mode_limp_home PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_power_mode_limp_home COMMAND test_power_mode_limp_home)
set_tests_properties(host_test_power_mode_limp_home PROPERTIES LABELS "power;vehicle")

add_executable(host_test_libmsg_crc
    test_libmsg_crc.c
    ${CMAKE_SOURCE_DIR}/core/lib/msg/crc.c
    ${CMAKE_SOURCE_DIR}/core/lib/msg/crc_generic.c)
target_include_directories(host_test_libmsg_crc PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/msg)
add_test(NAME host_test_libmsg_crc COMMAND host_test_libmsg_crc)

add_executable(test_rbtree_invariants
    ds/test_rbtree_invariants.c
    ${CMAKE_SOURCE_DIR}/core/lib/rbtree/rbtree.c
)
target_include_directories(test_rbtree_invariants PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/include
)
target_compile_options(test_rbtree_invariants PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_rbtree_invariants COMMAND test_rbtree_invariants)
set_tests_properties(host_test_rbtree_invariants PROPERTIES LABELS "ds;algorithm;rbtree")

add_executable(test_bh_mpsc_queue_stress
    ds/test_bh_mpsc_queue_stress.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_mpsc_queue.c
)
target_include_directories(test_bh_mpsc_queue_stress PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_link_libraries(test_bh_mpsc_queue_stress PRIVATE pthread)
target_compile_options(test_bh_mpsc_queue_stress PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_bh_mpsc_queue_stress COMMAND test_bh_mpsc_queue_stress)
set_tests_properties(host_test_bh_mpsc_queue_stress PROPERTIES LABELS "ds;concurrency;mpsc")

add_executable(host_test_framebuffer gfx/test_framebuffer.c ${CMAKE_SOURCE_DIR}/core/lib/gfx/framebuffer.c)
target_include_directories(host_test_framebuffer PRIVATE ${CMAKE_SOURCE_DIR}/core/lib/gfx ../../)
add_test(NAME host_test_framebuffer COMMAND host_test_framebuffer)

add_executable(host_test_boot_display_bridge gfx/test_boot_display_bridge.c)
target_include_directories(host_test_boot_display_bridge PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include ../../interface/include ${CMAKE_SOURCE_DIR}/core/boot/include ${CMAKE_SOURCE_DIR}/core/hal/include ../../)
add_test(NAME host_test_boot_display_bridge COMMAND host_test_boot_display_bridge)

add_executable(host_test_region gfx/test_region.c ${CMAKE_SOURCE_DIR}/core/lib/gfx/region.c)
target_include_directories(host_test_region PRIVATE ${CMAKE_SOURCE_DIR}/core/lib/gfx ../../)
add_test(NAME host_test_region COMMAND host_test_region)

add_executable(host_test_input_layout input/test_input_layout.c)
target_include_directories(host_test_input_layout PRIVATE ../../interface/include)
add_test(NAME host_test_input_layout COMMAND host_test_input_layout)

add_executable(test_hal_cpu_features
    test_hal_cpu_features.c
    ${CMAKE_SOURCE_DIR}/core/arch/common/cpu_caps_state.c
    ${CMAKE_SOURCE_DIR}/core/hal/common/cpu_features.c
    ${CMAKE_SOURCE_DIR}/core/hal/common/memops/mem_scalar.c
    ${CMAKE_SOURCE_DIR}/core/hal/common/memops/mem_dispatch.c)
target_include_directories(test_hal_cpu_features PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR})
add_test(NAME host_test_hal_cpu_features COMMAND test_hal_cpu_features)

add_executable(test_hal_capability_lifecycle
    test_hal_capability_lifecycle.c
    ${CMAKE_SOURCE_DIR}/core/arch/common/cpu_caps_state.c
    ${CMAKE_SOURCE_DIR}/core/hal/common/cpu_features.c
    ${CMAKE_SOURCE_DIR}/core/hal/common/memops/mem_scalar.c
    ${CMAKE_SOURCE_DIR}/core/hal/common/memops/mem_dispatch.c
    ${CMAKE_SOURCE_DIR}/core/hal/common/hw_caps.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/core/primitive_registry.c)
target_include_directories(test_hal_capability_lifecycle PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR})
add_test(NAME host_test_hal_capability_lifecycle COMMAND test_hal_capability_lifecycle)
set_tests_properties(host_test_hal_capability_lifecycle PROPERTIES LABELS "capability")

# ---------------------------------------------------------
# Phase 2: Runtime completeness Tests
# ---------------------------------------------------------
add_executable(test_process_manager
    test_process_manager.c
    process_vm/test_stubs.c
    ${CMAKE_SOURCE_DIR}/core/services/process_manager/process_manager.c
    ${CMAKE_SOURCE_DIR}/core/lib/handle/handle_table.c
    ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_load_plan.c
    ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_parser.c
)
target_include_directories(test_process_manager PRIVATE ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/ipc/include ${CMAKE_SOURCE_DIR}/core/lib/cap/include ${CMAKE_SOURCE_DIR}/core/kernel/include)
add_test(NAME host_test_process_manager COMMAND test_process_manager)

add_executable(test_namesvc_registry test_namesvc_registry.c
    ${CMAKE_SOURCE_DIR}/core/services/namesvc/src/registry.c
    ${CMAKE_SOURCE_DIR}/core/services/namesvc/src/ipc_dispatch.c)
target_include_directories(test_namesvc_registry PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
    ${CMAKE_SOURCE_DIR}/core/services/namesvc/include
    ${CMAKE_SOURCE_DIR}/core/services/namesvc/src)
add_test(NAME host_test_namesvc_registry COMMAND test_namesvc_registry)
set_tests_properties(host_test_namesvc_registry PROPERTIES LABELS "capability")

add_executable(test_pm_authorization
    process_vm/test_pm_authorization.c
    ${CMAKE_SOURCE_DIR}/core/services/process_manager/process_manager.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_validate.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_authz.c
    ${CMAKE_SOURCE_DIR}/core/lib/handle/handle_table.c
    ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_load_plan.c
    ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_parser.c
)
target_include_directories(test_pm_authorization PRIVATE ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/ipc/include ${CMAKE_SOURCE_DIR}/core/lib/cap/include ${CMAKE_SOURCE_DIR}/core/kernel/include)
add_test(NAME host_test_pm_authorization COMMAND test_pm_authorization)
set_tests_properties(host_test_pm_authorization PROPERTIES LABELS "capability")

add_executable(test_console_format console/test_console_format.c ${CMAKE_SOURCE_DIR}/core/kernel/src/console/console_format.c)
target_include_directories(test_console_format PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/src)
add_test(NAME host_test_console_format COMMAND test_console_format)

add_executable(test_diagnostic_rings
    console/test_diagnostic_rings.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/console/console_buffer.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/trace/trace.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/trace/bh_fast_trace.c
)
target_include_directories(test_diagnostic_rings PRIVATE
    ${CMAKE_BINARY_DIR}/generated/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/kernel/src/console
    ${CMAKE_SOURCE_DIR}/core/lib/base/include
)
target_compile_definitions(test_diagnostic_rings PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_diagnostic_rings COMMAND test_diagnostic_rings)

add_executable(test_dma_grant
    test_dma_grant.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/dma/dma_grant.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_id_allocator.c
)
target_include_directories(test_dma_grant PRIVATE
    ${CMAKE_BINARY_DIR}/generated/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_compile_definitions(test_dma_grant PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_dma_grant COMMAND test_dma_grant)
set_tests_properties(host_test_dma_grant PROPERTIES LABELS "dma;mm;ds")

add_executable(test_dma_lifecycle_host
    ../test_dma_lifecycle_host.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/dma/dma.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/dma/iova.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/accel/accel_iova.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_bitmap.c
    ${CMAKE_SOURCE_DIR}/core/hal/common/hal_dma_coherency.c
)
target_include_directories(test_dma_lifecycle_host BEFORE PRIVATE
    ${CMAKE_BINARY_DIR}/generated/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
)
target_compile_definitions(test_dma_lifecycle_host PRIVATE BHARAT_HOST_TEST=1)
target_link_libraries(test_dma_lifecycle_host PRIVATE pthread)
add_test(NAME host_test_dma_lifecycle COMMAND test_dma_lifecycle_host)
set_tests_properties(host_test_dma_lifecycle PROPERTIES LABELS "dma;mm;ds")

# Denial-path coverage uses real service dispatch; transport is an adversarial fixture.
add_executable(test_vm_ipc_boundary
    test_vm_ipc_boundary.c
    ${CMAKE_SOURCE_DIR}/core/services/vm_manager/vm_manager.c
    ${CMAKE_SOURCE_DIR}/core/lib/handle/handle_table.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_validate.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_authz.c
)
target_include_directories(test_vm_ipc_boundary PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/vm_manager
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
    ${CMAKE_SOURCE_DIR}/core/lib/handle
)
add_test(NAME host_test_vm_ipc_boundary COMMAND test_vm_ipc_boundary)
set_tests_properties(host_test_vm_ipc_boundary PROPERTIES LABELS "ipc;security;p0;vm")

add_executable(test_vm_manager test_vm_manager.c ${CMAKE_SOURCE_DIR}/core/services/vm_manager/vm_manager.c ${CMAKE_SOURCE_DIR}/core/lib/handle/handle_table.c ${CMAKE_SOURCE_DIR}/core/lib/ipc/src/ipc.c)
target_include_directories(test_vm_manager PRIVATE ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/ipc/include ${CMAKE_SOURCE_DIR}/core/lib/cap/include ${CMAKE_SOURCE_DIR}/core/kernel/include)
add_test(NAME host_test_vm_manager COMMAND test_vm_manager)
set_tests_properties(host_test_vm_manager PROPERTIES LABELS "vm")

# Modern PROCVM-P0-001 Vertical Slice Tests
add_executable(test_elf_load_plan
    process_vm/test_elf_load_plan.c
    ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_load_plan.c
    ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_parser.c
)
target_include_directories(test_elf_load_plan PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ../../interface/include
)
# target_link_libraries(test_elf_load_plan PRIVATE bharat_freestanding)
add_test(NAME host_test_elf_load_plan COMMAND test_elf_load_plan)

add_executable(test_pm_handle_lifecycle
    process_vm/test_pm_handle_lifecycle.c
    ${CMAKE_SOURCE_DIR}/core/lib/handle/handle_table.c
)
target_include_directories(test_pm_handle_lifecycle PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ../../interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/handle
)
# target_link_libraries(test_pm_handle_lifecycle PRIVATE bharat_freestanding)
add_test(NAME host_test_pm_handle_lifecycle COMMAND test_pm_handle_lifecycle)

add_executable(test_vm_handle_lifecycle
    process_vm/test_vm_handle_lifecycle.c
    ${CMAKE_SOURCE_DIR}/core/lib/handle/handle_table.c
)
target_include_directories(test_vm_handle_lifecycle PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ../../interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/handle
)
# target_link_libraries(test_vm_handle_lifecycle PRIVATE bharat_freestanding)
add_test(NAME host_test_vm_handle_lifecycle COMMAND test_vm_handle_lifecycle)
set_tests_properties(host_test_vm_handle_lifecycle PROPERTIES LABELS "vm")

add_executable(test_pm_contract_v1
    process_vm/test_pm_contract_v1.c
)
target_include_directories(test_pm_contract_v1 PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ../../interface/include
)
# target_link_libraries(test_pm_contract_v1 PRIVATE bharat_freestanding)
add_test(NAME host_test_pm_contract_v1 COMMAND test_pm_contract_v1)

add_executable(test_pm_spawn_transaction
    process_vm/test_pm_spawn_transaction.c
    process_vm/test_stubs.c
    ${CMAKE_SOURCE_DIR}/core/services/process_manager/process_manager.c
    ${CMAKE_SOURCE_DIR}/core/lib/handle/handle_table.c
    ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_load_plan.c
    ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_parser.c
)
target_include_directories(test_pm_spawn_transaction PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ../../interface/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ../../lib/handle
)
# target_link_libraries(test_pm_spawn_transaction PRIVATE bharat_freestanding)
add_test(NAME host_test_pm_spawn_transaction COMMAND test_pm_spawn_transaction)

add_executable(test_pm_wait_reap
    process_vm/test_pm_wait_reap.c
    process_vm/test_stubs.c
    ${CMAKE_SOURCE_DIR}/core/services/process_manager/process_manager.c
    ${CMAKE_SOURCE_DIR}/core/lib/handle/handle_table.c
    ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_load_plan.c
    ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_parser.c
)
target_include_directories(test_pm_wait_reap PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ../../interface/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ../../lib/handle
)
# target_link_libraries(test_pm_wait_reap PRIVATE bharat_freestanding)
add_test(NAME host_test_pm_wait_reap COMMAND test_pm_wait_reap)

add_executable(test_vm_authority_integration
    process_vm/test_vm_authority_integration.c
    ${CMAKE_SOURCE_DIR}/core/services/vm_manager/vm_manager.c
    ${CMAKE_SOURCE_DIR}/core/lib/handle/handle_table.c
)
target_include_directories(test_vm_authority_integration PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ../../interface/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ../../lib/handle
)
# target_link_libraries(test_vm_authority_integration PRIVATE bharat_freestanding)
add_test(NAME host_test_vm_authority_integration COMMAND test_vm_authority_integration)
set_tests_properties(host_test_vm_authority_integration PROPERTIES LABELS "vm")

add_executable(test_procvm_e2e
    process_vm/test_procvm_e2e.c
    process_vm/test_stubs.c
    ${CMAKE_SOURCE_DIR}/core/services/process_manager/process_manager.c
    ${CMAKE_SOURCE_DIR}/core/lib/handle/handle_table.c
    ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_load_plan.c
    ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_parser.c
)
target_include_directories(test_procvm_e2e PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ../../interface/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ../../lib/handle
)
# target_link_libraries(test_procvm_e2e PRIVATE bharat_freestanding)
add_test(NAME host_test_procvm_e2e COMMAND test_procvm_e2e)
set_tests_properties(host_test_procvm_e2e PROPERTIES LABELS "vm")

add_executable(test_procvm_stress
    process_vm/test_procvm_stress.c
    process_vm/test_stubs.c
    ${CMAKE_SOURCE_DIR}/core/services/process_manager/process_manager.c
    ${CMAKE_SOURCE_DIR}/core/lib/handle/handle_table.c
    ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_load_plan.c
    ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_parser.c
)
target_include_directories(test_procvm_stress PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ../../interface/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ../../lib/handle
)
# target_link_libraries(test_procvm_stress PRIVATE bharat_freestanding)
add_test(NAME host_test_procvm_stress COMMAND test_procvm_stress)
set_tests_properties(host_test_procvm_stress PROPERTIES LABELS "vm")


add_executable(test_init test_init.c ${CMAKE_SOURCE_DIR}/core/services/core/init/init_runtime.c ${CMAKE_SOURCE_DIR}/core/services/core/init/init_manifest.c ${CMAKE_SOURCE_DIR}/core/services/core/init/init_graph.c ${CMAKE_SOURCE_DIR}/core/services/core/init/init_events.c ${CMAKE_SOURCE_DIR}/core/services/core/init/init_profile.c ${CMAKE_SOURCE_DIR}/core/services/core/init/init_status.c ${CMAKE_SOURCE_DIR}/core/services/core/init/init_rollback.c)
target_include_directories(test_init PRIVATE ${CMAKE_SOURCE_DIR}/core/lib/vm/include ${CMAKE_SOURCE_DIR}/core/lib/include ${CMAKE_SOURCE_DIR}/interface ${CMAKE_SOURCE_DIR}/core/lib/namesvc/include ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/core/lib/runtime/include ${CMAKE_SOURCE_DIR}/core/lib/cap/include ${CMAKE_SOURCE_DIR}/core/lib/ipc/include)
add_test(NAME host_test_init COMMAND test_init)

add_executable(test_init_rollback test_init_rollback.c ${CMAKE_SOURCE_DIR}/core/services/core/init/init_rollback.c)
target_include_directories(test_init_rollback PRIVATE ../../interface/include ${CMAKE_SOURCE_DIR}/core/services/core/init)
add_test(NAME host_test_init_rollback COMMAND test_init_rollback)

add_executable(test_runtime_host
    runtime/test_runtime_host.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/host/runtime_host.c
)
target_include_directories(test_runtime_host PRIVATE
    "${CMAKE_SOURCE_DIR}/core/kernel/include"
    "${CMAKE_SOURCE_DIR}/interface/uapi/runtime"
    "${CMAKE_SOURCE_DIR}"
)
add_test(NAME host_test_runtime_host COMMAND test_runtime_host)

# Where each processor expects the thread-local variables of a native program
add_executable(test_thread_storage runtime/test_thread_storage.c)
target_include_directories(test_thread_storage PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/vm/include
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_BINARY_DIR}/generated/include
)
target_compile_options(test_thread_storage PRIVATE -UNDEBUG)
add_test(NAME host_test_thread_storage COMMAND test_thread_storage)

add_executable(test_ktime time/test_ktime.c ${CMAKE_SOURCE_DIR}/core/kernel/src/time/ktime.c ${CMAKE_SOURCE_DIR}/core/hal/common/hal_timer_common.c ${CMAKE_SOURCE_DIR}/core/kernel/src/cpu_local.c)

target_include_directories(test_ktime PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include ../../interface/include ${CMAKE_SOURCE_DIR}/core/hal/include ${CMAKE_SOURCE_DIR}/core/boot/include)

add_test(NAME host_test_ktime COMMAND test_ktime)


add_executable(test_e2e_service_runtime test_e2e_service_runtime.c ${CMAKE_SOURCE_DIR}/core/services/process_manager/process_manager.c ${CMAKE_SOURCE_DIR}/core/services/vm_manager/vm_manager.c ${CMAKE_SOURCE_DIR}/core/services/servicemgr/servicemgr.c ${CMAKE_SOURCE_DIR}/core/lib/handle/handle_table.c ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_validate.c ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_authz.c ${CMAKE_SOURCE_DIR}/core/lib/ipc/src/ipc.c ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_load_plan.c ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_parser.c)
target_compile_definitions(test_e2e_service_runtime PRIVATE BHARAT_HOST_TEST)
target_include_directories(test_e2e_service_runtime PRIVATE ${CMAKE_SOURCE_DIR}/core/lib/namesvc/include ${CMAKE_SOURCE_DIR}/core/lib/runtime/include ${CMAKE_SOURCE_DIR}/core/lib/handle ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/ipc/include ${CMAKE_SOURCE_DIR}/core/lib/cap/include ${CMAKE_SOURCE_DIR}/core/kernel/include)
add_test(NAME host_test_e2e_service_runtime COMMAND test_e2e_service_runtime)

add_executable(test_runtime_startup
    test_runtime_startup.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/src/runtime.c
)
target_include_directories(test_runtime_startup PRIVATE
    ../../interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
)
add_test(NAME host_test_runtime_startup COMMAND test_runtime_startup)

if(BHARAT_BUILD_HOST_TESTS)
    # VirtIO transport mechanism tests use a synthetic register window. They
    # exercise no QEMU policy or service-layer device selection.
    add_executable(test_virtio_mmio
        drivers/test_virtio_mmio.c
        ${CMAKE_SOURCE_DIR}/core/drivers/virtio/mmio/virtio_mmio.c
    )
    target_include_directories(test_virtio_mmio PRIVATE
        ${CMAKE_SOURCE_DIR}/core/drivers/virtio/mmio
    )
    add_test(NAME host_test_virtio_mmio COMMAND test_virtio_mmio)

    # I2C Core Host Tests
    add_executable(test_i2c_registry drivers/test_i2c_registry.c ${CMAKE_SOURCE_DIR}/core/drivers/bus/i2c/i2c_core.c ${CMAKE_SOURCE_DIR}/core/drivers/bus/i2c/i2c_registry.c)
    target_include_directories(test_i2c_registry PRIVATE ${CMAKE_SOURCE_DIR}/core/drivers/bus/i2c)
    add_test(NAME host_test_i2c_registry COMMAND test_i2c_registry)

    add_executable(test_i2c_transfer_mock drivers/test_i2c_transfer_mock.c ${CMAKE_SOURCE_DIR}/core/drivers/bus/i2c/i2c_core.c ${CMAKE_SOURCE_DIR}/core/drivers/bus/i2c/i2c_registry.c)
    target_include_directories(test_i2c_transfer_mock PRIVATE ${CMAKE_SOURCE_DIR}/core/drivers/bus/i2c)
    add_test(NAME host_test_i2c_transfer_mock COMMAND test_i2c_transfer_mock)

    add_executable(test_i2c_core drivers/test_i2c_core.c ${CMAKE_SOURCE_DIR}/core/drivers/bus/i2c/i2c_core.c ${CMAKE_SOURCE_DIR}/core/drivers/bus/i2c/i2c_registry.c ${CMAKE_SOURCE_DIR}/core/drivers/bus/i2c/i2c_virtual.c)
    target_include_directories(test_i2c_core PRIVATE ${CMAKE_SOURCE_DIR}/core/drivers/bus/i2c)
    add_test(NAME host_test_i2c_core COMMAND test_i2c_core)

    # SPI Core Host Tests
    add_executable(test_spi_registry drivers/test_spi_registry.c ${CMAKE_SOURCE_DIR}/core/drivers/bus/spi/spi_core.c ${CMAKE_SOURCE_DIR}/core/drivers/bus/spi/spi_registry.c)
    target_include_directories(test_spi_registry PRIVATE ${CMAKE_SOURCE_DIR}/core/drivers/bus/spi)
    add_test(NAME host_test_spi_registry COMMAND test_spi_registry)

    add_executable(test_spi_transfer_mock drivers/test_spi_transfer_mock.c ${CMAKE_SOURCE_DIR}/core/drivers/bus/spi/spi_core.c ${CMAKE_SOURCE_DIR}/core/drivers/bus/spi/spi_registry.c)
    target_include_directories(test_spi_transfer_mock PRIVATE ${CMAKE_SOURCE_DIR}/core/drivers/bus/spi)
    add_test(NAME host_test_spi_transfer_mock COMMAND test_spi_transfer_mock)

    # DRM Core Host Tests
    add_executable(test_drm_registry drivers/test_drm_registry.c ${CMAKE_SOURCE_DIR}/core/drivers/display/drm/drm_core.c ${CMAKE_SOURCE_DIR}/core/drivers/display/drm/drm_registry.c)
    target_include_directories(test_drm_registry PRIVATE ${CMAKE_SOURCE_DIR}/core/drivers/display/drm)
    add_test(NAME host_test_drm_registry COMMAND test_drm_registry)

    add_executable(test_drm_mode_validation drivers/test_drm_mode_validation.c ${CMAKE_SOURCE_DIR}/core/drivers/display/drm/drm_core.c ${CMAKE_SOURCE_DIR}/core/drivers/display/drm/drm_registry.c)
    target_include_directories(test_drm_mode_validation PRIVATE ${CMAKE_SOURCE_DIR}/core/drivers/display/drm)
    add_test(NAME host_test_drm_mode_validation COMMAND test_drm_mode_validation)

    # NVMe Core Host Tests
    add_executable(test_nvme_init_mock drivers/test_nvme_init_mock.c ${CMAKE_SOURCE_DIR}/core/drivers/storage/nvme/nvme_core.c ${CMAKE_SOURCE_DIR}/core/drivers/storage/nvme/nvme_admin.c)
    target_include_directories(test_nvme_init_mock PRIVATE ${CMAKE_SOURCE_DIR}/core/drivers/storage/nvme)
    add_test(NAME host_test_nvme_init_mock COMMAND test_nvme_init_mock)

    # BH-STORAGE-P0-006A portable NVMe codec/queue/namespace/block engine tests
    set(BHARAT_NVME_ENGINE_SOURCES
        ${CMAKE_SOURCE_DIR}/core/drivers/storage/nvme/nvme_protocol.c
        ${CMAKE_SOURCE_DIR}/core/drivers/storage/nvme/nvme_namespace.c
        ${CMAKE_SOURCE_DIR}/core/drivers/storage/nvme/nvme_queue.c
        ${CMAKE_SOURCE_DIR}/core/drivers/storage/nvme/nvme_block.c
        ${CMAKE_SOURCE_DIR}/core/drivers/storage/nvme/nvme_sim.c)
    set(BHARAT_NVME_STRICT_FLAGS
        -Wall -Wextra -Werror -Wpedantic -Wconversion -Wshadow
        -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith
        -Wcast-align -Wwrite-strings)
    foreach(nvme_test test_nvme_protocol test_nvme_queue test_nvme_stress)
        add_executable(host_${nvme_test} drivers/${nvme_test}.c ${BHARAT_NVME_ENGINE_SOURCES})
        target_include_directories(host_${nvme_test} PRIVATE
            ${CMAKE_SOURCE_DIR}/core/drivers/storage/nvme
            ${CMAKE_SOURCE_DIR}/interface/include)
        target_compile_options(host_${nvme_test} PRIVATE ${BHARAT_NVME_STRICT_FLAGS})
        add_test(NAME host_${nvme_test} COMMAND host_${nvme_test})
        set_tests_properties(host_${nvme_test} PROPERTIES LABELS "storage;nvme")
    endforeach()
    add_executable(bench_nvme_engine drivers/bench_nvme_engine.c ${BHARAT_NVME_ENGINE_SOURCES})
    target_include_directories(bench_nvme_engine PRIVATE
        ${CMAKE_SOURCE_DIR}/core/drivers/storage/nvme
        ${CMAKE_SOURCE_DIR}/interface/include)
    target_compile_options(bench_nvme_engine PRIVATE ${BHARAT_NVME_STRICT_FLAGS})

    # BH-STORAGE-P0-006B integrated NVMe storage pipeline host test
    add_executable(test_nvme_storage_integration
        drivers/test_nvme_storage_integration.c
        ${BHARAT_NVME_ENGINE_SOURCES}
        ${CMAKE_SOURCE_DIR}/core/drivers/storage/nvme/nvme_block_device.c
        ${CMAKE_SOURCE_DIR}/core/stacks/storage/partition/partition.c
        ${CMAKE_SOURCE_DIR}/core/stacks/storage/volume/volume.c
        ${CMAKE_SOURCE_DIR}/core/stacks/storage/fs/fat32/fat32.c)
    target_include_directories(test_nvme_storage_integration PRIVATE
        ${CMAKE_SOURCE_DIR}/core/drivers/storage/nvme
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_SOURCE_DIR}/core/stacks/include
        ${CMAKE_SOURCE_DIR}/core/kernel/include)
    target_compile_definitions(test_nvme_storage_integration PRIVATE _FILE_OFFSET_BITS=64 _POSIX_C_SOURCE=200809L)
    target_compile_options(test_nvme_storage_integration PRIVATE ${BHARAT_NVME_STRICT_FLAGS})
    add_dependencies(test_nvme_storage_integration fat32_reference_fixtures)
    add_test(NAME host_test_nvme_storage_integration COMMAND test_nvme_storage_integration ${BH_FAT32_REF_DIR})
    set_tests_properties(host_test_nvme_storage_integration PROPERTIES LABELS "storage;nvme;integration")

    # I2C HID Host Tests
    add_executable(test_i2c_hid_probe drivers/test_i2c_hid_probe.c ${CMAKE_SOURCE_DIR}/core/drivers/input/i2c_hid/i2c_hid.c ${CMAKE_SOURCE_DIR}/core/drivers/bus/i2c/i2c_core.c ${CMAKE_SOURCE_DIR}/core/drivers/bus/i2c/i2c_registry.c)
    target_include_directories(test_i2c_hid_probe PRIVATE ${CMAKE_SOURCE_DIR}/core/drivers/input/i2c_hid ${CMAKE_SOURCE_DIR}/core/drivers/bus/i2c)
    add_test(NAME host_test_i2c_hid_probe COMMAND test_i2c_hid_probe)

    add_executable(test_i2c_hid_failures drivers/test_i2c_hid_failures.c ${CMAKE_SOURCE_DIR}/core/drivers/input/i2c_hid/i2c_hid.c ${CMAKE_SOURCE_DIR}/core/drivers/bus/i2c/i2c_core.c ${CMAKE_SOURCE_DIR}/core/drivers/bus/i2c/i2c_registry.c)
    target_include_directories(test_i2c_hid_failures PRIVATE ${CMAKE_SOURCE_DIR}/core/drivers/input/i2c_hid ${CMAKE_SOURCE_DIR}/core/drivers/bus/i2c)
    add_test(NAME host_test_i2c_hid_failures COMMAND test_i2c_hid_failures)

    # VirtIO Input Host Tests
    add_executable(test_virtio_input
        drivers/test_virtio_input.c
        ${CMAKE_SOURCE_DIR}/core/drivers/input/virtio_input/virtio_input.c
        ${CMAKE_SOURCE_DIR}/core/drivers/virtio/core/virtqueue.c
        ${CMAKE_SOURCE_DIR}/core/drivers/virtio/pci/virtio_pci.c
        ${CMAKE_SOURCE_DIR}/core/drivers/bus/pcie/pcie_host.c
        ${CMAKE_SOURCE_DIR}/core/services/device/inputmgr/inputmgr.c
        ${CMAKE_SOURCE_DIR}/experience/user/ui/fbui/input/fbui_input_bridge.c
    )
    target_include_directories(test_virtio_input PRIVATE
        ${CMAKE_SOURCE_DIR}/experience/user/ui/fbui/input
        ${CMAKE_SOURCE_DIR}/core/drivers/include
        ${CMAKE_SOURCE_DIR}/core/drivers/input/virtio_input
        ${CMAKE_SOURCE_DIR}/core/drivers/input/include
        ${CMAKE_SOURCE_DIR}/interface/uapi
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_SOURCE_DIR}/core/drivers/virtio/core
        ${CMAKE_SOURCE_DIR}/core/drivers/virtio/pci
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/services/device/inputmgr/include
    )
    add_test(NAME host_test_virtio_input COMMAND test_virtio_input)

    # Memory Model AI-adjacent Primitives Host Test
    add_executable(test_mem_model_ai test_mem_model_ai.c ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/mem_class.c)
    target_include_directories(test_mem_model_ai PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/include)
    add_test(NAME host_test_mem_model_ai COMMAND test_mem_model_ai)
endif()
add_executable(test_fdt_parser test_fdt_parser.c ${CMAKE_SOURCE_DIR}/core/hal/common/fdt_parser.c)
target_include_directories(test_fdt_parser PRIVATE ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/core/boot/include)

# Personality Compatibility Tests
if(BHARAT_BUILD_HOST_TESTS)
    add_executable(test_linux_syscalls
        compat/linux/test_linux_syscalls.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_compat.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_syscall.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_process.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_start.c
        ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_parser.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_futex.c
        ${CMAKE_SOURCE_DIR}/quality/tests/host/compat/linux/linux_lock_kernel_stub.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_copy.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_exec.c
        ${CMAKE_SOURCE_DIR}/quality/tests/host/compat/linux/linux_exec_kernel_stub.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_family.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_group.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_thread.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_schedule.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_signal.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_stop.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_signal_frame.c
        ${CMAKE_SOURCE_DIR}/quality/tests/host/compat/linux/linux_thread_kernel_stub.c
        ${CMAKE_SOURCE_DIR}/quality/tests/host/compat/linux/linux_signal_kernel_stub.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_pipe.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_eventfd.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_timerfd.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_epoll.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_wait.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/wait_source.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_procfs.c
        ${CMAKE_SOURCE_DIR}/core/personalities/abi/linux/src/linux_errno.c
    )
    target_include_directories(test_linux_syscalls PRIVATE
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/include
        ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
    ${CMAKE_BINARY_DIR}/generated/include
        ${CMAKE_SOURCE_DIR}/core/personalities/abi/linux/include
        ${CMAKE_SOURCE_DIR}/core/personalities/abi/posix/include
        ${CMAKE_SOURCE_DIR}/core/services/core/subsysmgr/include
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/lib/cap/include
        ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_BINARY_DIR}/generated/include
    )
    target_compile_definitions(test_linux_syscalls PRIVATE BHARAT_HOST_TEST=1)
    add_test(NAME host_test_linux_syscalls COMMAND test_linux_syscalls)

    get_target_property(LINUX_LAYER_INCLUDES test_linux_syscalls INCLUDE_DIRECTORIES)
    add_executable(test_linux_start
        compat/linux/test_linux_start.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_personality.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_syscall.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_process.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_start.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_futex.c
        ${CMAKE_SOURCE_DIR}/quality/tests/host/compat/linux/linux_lock_kernel_stub.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_copy.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_exec.c
        ${CMAKE_SOURCE_DIR}/quality/tests/host/compat/linux/linux_exec_kernel_stub.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_family.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_group.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_thread.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_schedule.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_signal.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_stop.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_signal_frame.c
        ${CMAKE_SOURCE_DIR}/quality/tests/host/compat/linux/linux_thread_kernel_stub.c
        ${CMAKE_SOURCE_DIR}/quality/tests/host/compat/linux/linux_signal_kernel_stub.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_pipe.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_eventfd.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_timerfd.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_epoll.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_wait.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/wait_source.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_procfs.c
        ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_parser.c
        ${CMAKE_SOURCE_DIR}/core/personalities/abi/linux/src/linux_errno.c
    )
    target_include_directories(test_linux_start PRIVATE ${LINUX_LAYER_INCLUDES})
    target_compile_definitions(test_linux_start PRIVATE BHARAT_HOST_TEST=1)
    add_test(NAME host_test_linux_start COMMAND test_linux_start)

    add_executable(test_linux_threads
        compat/linux/test_linux_threads.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_thread.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_schedule.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_futex.c
        ${CMAKE_SOURCE_DIR}/quality/tests/host/compat/linux/linux_lock_kernel_stub.c
    )
    target_include_directories(test_linux_threads PRIVATE ${LINUX_LAYER_INCLUDES})
    target_compile_definitions(test_linux_threads PRIVATE BHARAT_HOST_TEST=1)
    add_test(NAME host_test_linux_threads COMMAND test_linux_threads)
    add_executable(test_linux_threads_budget_required
        compat/linux/test_linux_threads.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_thread.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_schedule.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_futex.c
        ${CMAKE_SOURCE_DIR}/quality/tests/host/compat/linux/linux_lock_kernel_stub.c
    )
    target_include_directories(test_linux_threads_budget_required PRIVATE ${LINUX_LAYER_INCLUDES})
    target_compile_definitions(test_linux_threads_budget_required PRIVATE BHARAT_HOST_TEST=1
        BHARAT_SCHED_BUDGETS_TEST=1 BHARAT_SCHED_BUDGET_REQUIRED=1)
    add_test(NAME host_test_linux_threads_budget_required COMMAND test_linux_threads_budget_required)

    add_sched_test(host_test_linux_locks compat/linux/test_linux_locks.c)
    target_sources(host_test_linux_locks PRIVATE
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_futex.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/process/user_thread.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/trap/syscall_status.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/trap/user_word.c)
    target_include_directories(host_test_linux_locks PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/sched ${LINUX_LAYER_INCLUDES})

    add_executable(test_linux_exec
        compat/linux/test_linux_exec.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_exec.c
    )
    target_include_directories(test_linux_exec PRIVATE ${LINUX_LAYER_INCLUDES})
    target_compile_definitions(test_linux_exec PRIVATE BHARAT_HOST_TEST=1 BHARAT_PROFILE_MMU_LITE=1)
    target_compile_options(test_linux_exec PRIVATE -fsanitize=address,undefined)
    target_link_options(test_linux_exec PRIVATE -fsanitize=address,undefined)
    add_test(NAME host_test_linux_exec COMMAND test_linux_exec)

    add_executable(test_linux_copy
        compat/linux/test_linux_copy.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_copy.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_procfs.c
    )
    target_include_directories(test_linux_copy PRIVATE ${LINUX_LAYER_INCLUDES})
    target_compile_definitions(test_linux_copy PRIVATE BHARAT_HOST_TEST=1)
    target_compile_options(test_linux_copy PRIVATE -fsanitize=address,undefined)
    target_link_options(test_linux_copy PRIVATE -fsanitize=address,undefined)
    add_test(NAME host_test_linux_copy COMMAND test_linux_copy)

    add_executable(test_linux_family
        compat/linux/test_linux_family.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_family.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_copy.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_group.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/wait_source.c
    )
    target_include_directories(test_linux_family PRIVATE ${LINUX_LAYER_INCLUDES})
    target_compile_definitions(test_linux_family PRIVATE BHARAT_HOST_TEST=1)
    add_test(NAME host_test_linux_family COMMAND test_linux_family)

    add_executable(test_linux_signals
        compat/linux/test_linux_signals.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_signal.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_stop.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_signal_frame.c
    )
    target_include_directories(test_linux_signals PRIVATE ${LINUX_LAYER_INCLUDES})
    target_compile_definitions(test_linux_signals PRIVATE BHARAT_HOST_TEST=1)
    target_compile_options(test_linux_signals PRIVATE -fsanitize=address,undefined)
    target_link_options(test_linux_signals PRIVATE -fsanitize=address,undefined)
    add_test(NAME host_test_linux_signals COMMAND test_linux_signals)

    add_executable(test_linux_ecosystem_phase4
        ../core/personality/test_linux_ecosystem_phase4.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_compat.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_syscall.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_process.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_start.c
        ${CMAKE_SOURCE_DIR}/core/lib/elf/elf_parser.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_futex.c
        ${CMAKE_SOURCE_DIR}/quality/tests/host/compat/linux/linux_lock_kernel_stub.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_copy.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_exec.c
        ${CMAKE_SOURCE_DIR}/quality/tests/host/compat/linux/linux_exec_kernel_stub.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_family.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_group.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_thread.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_schedule.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_signal.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_stop.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_signal_frame.c
        ${CMAKE_SOURCE_DIR}/quality/tests/host/compat/linux/linux_thread_kernel_stub.c
        ${CMAKE_SOURCE_DIR}/quality/tests/host/compat/linux/linux_signal_kernel_stub.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_pipe.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_eventfd.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_timerfd.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_epoll.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_wait.c
        ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/wait_source.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/linux_procfs.c
        ${CMAKE_SOURCE_DIR}/core/personalities/abi/linux/src/linux_errno.c
    )
    target_include_directories(test_linux_ecosystem_phase4 PRIVATE
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/linux/include
        ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
    ${CMAKE_BINARY_DIR}/generated/include
        ${CMAKE_SOURCE_DIR}/core/personalities/abi/linux/include
        ${CMAKE_SOURCE_DIR}/core/personalities/abi/posix/include
        ${CMAKE_SOURCE_DIR}/core/services/core/subsysmgr/include
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/lib/cap/include
        ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_BINARY_DIR}/generated/include
    )
    target_compile_definitions(test_linux_ecosystem_phase4 PRIVATE BHARAT_HOST_TEST=1)
    add_test(NAME host_test_linux_ecosystem_phase4 COMMAND test_linux_ecosystem_phase4)
    set_tests_properties(host_test_linux_ecosystem_phase4 PROPERTIES LABELS "personality;linux")

    add_executable(test_android_binder
        compat/android/test_android_binder.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_binder_dist.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_personality.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_security.c
    )
    target_include_directories(test_android_binder PRIVATE
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/include
        ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
    ${CMAKE_BINARY_DIR}/generated/include
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_BINARY_DIR}/generated/include
    )
    target_compile_definitions(test_android_binder PRIVATE BHARAT_HOST_TEST=1)
    add_test(NAME host_test_android_binder COMMAND test_android_binder)
    set_tests_properties(host_test_android_binder PROPERTIES LABELS "personality;android")

    add_executable(test_android_binder_protocol
        compat/android/test_android_binder_protocol.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_binder_protocol.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_binder_dist.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_personality.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_security.c
    )
    target_include_directories(test_android_binder_protocol PRIVATE
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/include
        ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
        ${CMAKE_BINARY_DIR}/generated/include
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_BINARY_DIR}/generated/include
    )
    target_compile_definitions(test_android_binder_protocol PRIVATE BHARAT_HOST_TEST=1)
    add_test(NAME host_test_android_binder_protocol COMMAND test_android_binder_protocol)
    set_tests_properties(host_test_android_binder_protocol PROPERTIES LABELS "personality;android")

    add_executable(demo_android_binder_protocol
        compat/android/demo_android_binder_protocol.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_binder_protocol.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_binder_dist.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_personality.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_security.c
    )
    target_include_directories(demo_android_binder_protocol PRIVATE
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/include
        ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
        ${CMAKE_BINARY_DIR}/generated/include
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_BINARY_DIR}/generated/include
    )
    target_compile_definitions(demo_android_binder_protocol PRIVATE BHARAT_HOST_TEST=1)
    add_test(NAME host_demo_android_binder_protocol COMMAND demo_android_binder_protocol)
    set_tests_properties(host_demo_android_binder_protocol PROPERTIES LABELS "personality;android")

    add_executable(test_android_binder_lifecycle
        compat/android/test_android_binder_lifecycle.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_binder_fd.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_binder_protocol.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_binder_dist.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_personality.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_security.c
    )
    target_include_directories(test_android_binder_lifecycle PRIVATE
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/include
        ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
        ${CMAKE_BINARY_DIR}/generated/include
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_BINARY_DIR}/generated/include
    )
    target_compile_definitions(test_android_binder_lifecycle PRIVATE BHARAT_HOST_TEST=1)
    add_test(NAME host_test_android_binder_lifecycle COMMAND test_android_binder_lifecycle)
    set_tests_properties(host_test_android_binder_lifecycle PROPERTIES LABELS "personality;android")

    add_executable(test_android_binder_concurrency
        compat/android/test_android_binder_concurrency.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_binder_protocol.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_binder_dist.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_personality.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_security.c
    )
    target_include_directories(test_android_binder_concurrency PRIVATE
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/include
        ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
        ${CMAKE_BINARY_DIR}/generated/include
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_BINARY_DIR}/generated/include
    )
    target_compile_definitions(test_android_binder_concurrency PRIVATE BHARAT_HOST_TEST=1)
    target_link_libraries(test_android_binder_concurrency PRIVATE Threads::Threads)
    add_test(NAME host_test_android_binder_concurrency COMMAND test_android_binder_concurrency)
    set_tests_properties(host_test_android_binder_concurrency PROPERTIES LABELS "personality;android;concurrency")

    add_executable(test_android_security
        compat/android/test_android_security.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_security.c
    )
    target_include_directories(test_android_security PRIVATE
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/include
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_BINARY_DIR}/generated/include
    )
    target_compile_definitions(test_android_security PRIVATE BHARAT_HOST_TEST=1)
    add_test(NAME host_test_android_security COMMAND test_android_security)
    set_tests_properties(host_test_android_security PROPERTIES LABELS "personality;android")

    add_executable(test_android_process
        compat/android/test_android_process.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_process.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_boot.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_personality.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_binder_dist.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/android_security.c
    )
    target_include_directories(test_android_process PRIVATE
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/android/include
        ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
    ${CMAKE_BINARY_DIR}/generated/include
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_BINARY_DIR}/generated/include
    )
    target_compile_definitions(test_android_process PRIVATE BHARAT_HOST_TEST=1)
    add_test(NAME host_test_android_process COMMAND test_android_process)
    set_tests_properties(host_test_android_process PROPERTIES LABELS "personality;android")

    add_executable(test_windows_personality
        compat/windows/test_windows_personality.c
        compat/windows/windows_kernel_stub.c
        ${CMAKE_SOURCE_DIR}/core/personalities/abi/windows/src/nt_status.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/windows/win_compat.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/windows/windows_syscall.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/windows/windows_process.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/windows/windows_handle.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/windows/windows_thread.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/windows/windows_sync.c
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/windows/windows_teb_peb.c
    )
    target_include_directories(test_windows_personality PRIVATE
        ${CMAKE_SOURCE_DIR}/core/personalities/compat/windows
        ${CMAKE_SOURCE_DIR}/core/personalities/abi/windows/include
        ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
        ${CMAKE_SOURCE_DIR}/core/services/core/subsysmgr/include
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_BINARY_DIR}/generated/include
    )
    target_compile_definitions(test_windows_personality PRIVATE BHARAT_HOST_TEST=1)
    add_test(NAME host_test_windows_personality COMMAND test_windows_personality)
    set_tests_properties(host_test_windows_personality PROPERTIES LABELS "personality;windows")
endif()

# Heterogeneous Compute Host Tests
# The virtual accelerator driver and the driver core it registers with.
set(VIRT_ACCEL_SOURCES
    ${CMAKE_SOURCE_DIR}/core/drivers/accel/virt_accel.c
    ${CMAKE_SOURCE_DIR}/core/drivers/core/binding.c
    ${CMAKE_SOURCE_DIR}/core/drivers/core/device_registry.c
    ${CMAKE_SOURCE_DIR}/core/drivers/core/driver_registry.c
    ${CMAKE_SOURCE_DIR}/core/drivers/core/event.c
    ${CMAKE_SOURCE_DIR}/core/drivers/core/match.c
    ${CMAKE_SOURCE_DIR}/core/hal/common/memops/mem_scalar.c
    ${CMAKE_SOURCE_DIR}/core/hal/common/memops/mem_dispatch.c
)

add_executable(test_accel_dispatch
    accel/test_accel_dispatch.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/backend_dispatch/backend_registry.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/accel/tensor_dispatch.c
    ${VIRT_ACCEL_SOURCES}
)
target_include_directories(test_accel_dispatch PRIVATE
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ../../interface/include
    ../../interface
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ../../
)
add_test(NAME host_test_accel_dispatch COMMAND test_accel_dispatch)

add_executable(test_accel_handle_security
    accel/test_accel_handle_security.c
    ${CMAKE_SOURCE_DIR}/core/services/device/accelmgr/accelmgr_broker.c
    ${VIRT_ACCEL_SOURCES}
    ${CMAKE_SOURCE_DIR}/core/drivers/accel/virt/virt_gpu.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_validate.c
    accel/fake_accelmgr_ipc.c
)
target_include_directories(test_accel_handle_security PRIVATE
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ../../interface/include
    ../../interface
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
    ${CMAKE_SOURCE_DIR}/core/drivers/accel
    ${CMAKE_SOURCE_DIR}/core/drivers/accel/virt
    ${CMAKE_SOURCE_DIR}/core/services/device/accelmgr
    ${CMAKE_SOURCE_DIR}/core/services/common/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_CURRENT_SOURCE_DIR}/accel
    ../../
)
target_compile_definitions(test_accel_handle_security PRIVATE ACCELMGR_NO_MAIN=1)
add_test(NAME host_test_accel_handle_security COMMAND test_accel_handle_security)

add_executable(test_accelmgr_broker
    accel/test_accelmgr_broker.c
    ${CMAKE_SOURCE_DIR}/core/services/device/accelmgr/accelmgr_broker.c
    ${VIRT_ACCEL_SOURCES}
    ${CMAKE_SOURCE_DIR}/core/drivers/accel/virt/virt_gpu.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_validate.c
    accel/fake_accelmgr_ipc.c
)
target_include_directories(test_accelmgr_broker PRIVATE
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ../../interface/include
    ../../interface
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
    ${CMAKE_SOURCE_DIR}/core/drivers/accel
    ${CMAKE_SOURCE_DIR}/core/drivers/accel/virt
    ${CMAKE_SOURCE_DIR}/core/services/device/accelmgr
    ${CMAKE_SOURCE_DIR}/core/services/common/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_CURRENT_SOURCE_DIR}/accel
    ../../
)
target_compile_definitions(test_accelmgr_broker PRIVATE ACCELMGR_NO_MAIN=1)
add_test(NAME host_test_accelmgr_broker COMMAND test_accelmgr_broker)

add_executable(test_accel_broker_e2e
    accel/test_accel_broker_e2e.c
    ${CMAKE_SOURCE_DIR}/core/services/device/accelmgr/accelmgr_broker.c
    ${VIRT_ACCEL_SOURCES}
    ${CMAKE_SOURCE_DIR}/core/drivers/accel/virt/virt_gpu.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_validate.c
    accel/fake_accelmgr_ipc.c
)
target_include_directories(test_accel_broker_e2e PRIVATE
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ../../interface/include
    ../../interface
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
    ${CMAKE_SOURCE_DIR}/core/drivers/accel
    ${CMAKE_SOURCE_DIR}/core/drivers/accel/virt
    ${CMAKE_SOURCE_DIR}/core/services/device/accelmgr
    ${CMAKE_SOURCE_DIR}/core/services/common/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_CURRENT_SOURCE_DIR}/accel
    ../../
)
target_compile_definitions(test_accel_broker_e2e PRIVATE ACCELMGR_NO_MAIN=1 BHARAT_HOST_TEST=1)
add_test(NAME host_test_accel_broker_e2e COMMAND test_accel_broker_e2e)

add_executable(test_execution_planner
    accel/test_execution_planner.c
    ${CMAKE_SOURCE_DIR}/core/services/device/accelmgr/execution_planner.c
)
target_include_directories(test_execution_planner PRIVATE
    ../../interface/include
    ${CMAKE_SOURCE_DIR}/core/services/device/accelmgr
)
add_test(NAME host_test_execution_planner COMMAND test_execution_planner)

add_executable(test_netstack_phase2
    ${CMAKE_SOURCE_DIR}/quality/tests/test_netstack_phase2.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/arp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/driver_virtio_adapter.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ethernet.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmpv6.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv6.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv6_route.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv6_udp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ndp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
    ${CMAKE_SOURCE_DIR}/core/lib/packet/src/packet.c
)
target_include_directories(test_netstack_phase2 PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
    ${CMAKE_SOURCE_DIR}/core/lib/packet/include
)
target_compile_definitions(test_netstack_phase2 PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_netstack_phase2 COMMAND test_netstack_phase2)

add_executable(test_ipv6_foundation
    ${CMAKE_SOURCE_DIR}/quality/tests/test_ipv6_foundation.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/arp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/driver_virtio_adapter.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ethernet.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmpv6.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv6.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv6_route.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv6_udp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ndp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
    ${CMAKE_SOURCE_DIR}/core/lib/packet/src/packet.c
)
target_include_directories(test_ipv6_foundation PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
    ${CMAKE_SOURCE_DIR}/core/lib/packet/include
)
target_compile_definitions(test_ipv6_foundation PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_ipv6_foundation COMMAND test_ipv6_foundation)
set_tests_properties(host_test_ipv6_foundation PROPERTIES LABELS "netstack;network;ipv6")

set(BHARAT_IPV6_PATH_TEST_SRC
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/arp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/driver_virtio_adapter.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ethernet.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmpv6.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv6.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv6_route.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv6_udp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ndp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
    ${CMAKE_SOURCE_DIR}/core/lib/packet/src/packet.c
    ${CMAKE_CURRENT_SOURCE_DIR}/ipv6_vnet.c
)

add_executable(test_ipv6_udp_routing
    ${CMAKE_SOURCE_DIR}/quality/tests/test_ipv6_udp_routing.c
    ${BHARAT_IPV6_PATH_TEST_SRC}
)
target_include_directories(test_ipv6_udp_routing PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
    ${CMAKE_SOURCE_DIR}/core/lib/packet/include
)
target_compile_definitions(test_ipv6_udp_routing PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_ipv6_udp_routing PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_ipv6_udp_routing COMMAND test_ipv6_udp_routing)
set_tests_properties(host_test_ipv6_udp_routing PROPERTIES
    LABELS "netstack;network;ipv6;udp;routing"
    TIMEOUT 120)

add_executable(demo_ipv6_network
    ${CMAKE_CURRENT_SOURCE_DIR}/demo_ipv6_network.c
    ${BHARAT_IPV6_PATH_TEST_SRC}
)
target_include_directories(demo_ipv6_network PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
    ${CMAKE_SOURCE_DIR}/core/lib/packet/include
)
target_compile_definitions(demo_ipv6_network PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(demo_ipv6_network PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_demo_ipv6_network COMMAND demo_ipv6_network)
set_tests_properties(host_demo_ipv6_network PROPERTIES
    LABELS "netstack;network;ipv6;demo")

add_executable(bench_netstack_ipv6
    ${CMAKE_CURRENT_SOURCE_DIR}/bench_netstack_ipv6.c
    ${BHARAT_IPV6_PATH_TEST_SRC}
)
target_include_directories(bench_netstack_ipv6 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
    ${CMAKE_SOURCE_DIR}/core/lib/packet/include
)
target_compile_definitions(bench_netstack_ipv6 PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(bench_netstack_ipv6 PRIVATE -O2 -Wall -Wextra)

# BH-NET-RUNTIME-001C1: VirtIO-Net driver hardening and explicit netstack backend
add_executable(test_virtio_net
    drivers/test_virtio_net.c
    ${CMAKE_SOURCE_DIR}/core/drivers/net/virtio_net/virtio_net.c
    ${CMAKE_SOURCE_DIR}/core/drivers/net/core/net_driver_core.c
    ${CMAKE_SOURCE_DIR}/core/drivers/virtio/core/virtqueue.c
    ${CMAKE_SOURCE_DIR}/core/drivers/virtio/pci/virtio_pci.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/arp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/driver_virtio_adapter.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ethernet.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmpv6.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv6.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv6_route.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv6_udp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ndp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
    ${CMAKE_SOURCE_DIR}/core/lib/packet/src/packet.c
)
target_include_directories(test_virtio_net PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/core/drivers/net/virtio_net
    ${CMAKE_SOURCE_DIR}/core/drivers/net
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/drivers/virtio/core
    ${CMAKE_SOURCE_DIR}/core/drivers/virtio/pci
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/packet/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/boot/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_BINARY_DIR}/generated/include
)
target_compile_definitions(test_virtio_net PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_virtio_net PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_virtio_net COMMAND test_virtio_net)
set_tests_properties(host_test_virtio_net PROPERTIES LABELS "drivers;virtio;netstack")

# BH-NET-P0-002A: packet buffer lifetime/ownership host tests
add_executable(test_packet
    net/test_packet.c
    ${CMAKE_SOURCE_DIR}/core/lib/packet/src/packet.c
)
target_include_directories(test_packet PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/packet/include
)
target_compile_options(test_packet PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME host_test_packet COMMAND test_packet)
set_tests_properties(host_test_packet PROPERTIES LABELS "net;packet")

add_executable(test_netstack_boundary
    ${CMAKE_SOURCE_DIR}/quality/tests/test_netstack_boundary.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
    ${CMAKE_SOURCE_DIR}/core/lib/packet/src/packet.c
)
target_include_directories(test_netstack_boundary PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
    ${CMAKE_SOURCE_DIR}/core/lib/packet/include
)
target_compile_options(test_netstack_boundary PRIVATE -UNDEBUG)
add_test(NAME host_test_netstack_boundary COMMAND test_netstack_boundary)
set_tests_properties(host_test_netstack_boundary PROPERTIES LABELS "netstack;network")

add_executable(test_netstack_tcp
    test_netstack_tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
)
target_include_directories(test_netstack_tcp PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_definitions(test_netstack_tcp PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_netstack_tcp PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_netstack_tcp COMMAND test_netstack_tcp)
set_tests_properties(host_test_netstack_tcp PROPERTIES LABELS "netstack;network;tcp")

add_executable(test_net_dhcp_dns
    test_net_dhcp_dns.c
    ${CMAKE_SOURCE_DIR}/core/lib/net/src/dhcp_client.c
    ${CMAKE_SOURCE_DIR}/core/lib/net/src/dns_client.c
    ${CMAKE_SOURCE_DIR}/core/lib/net/src/netif.c
    ${CMAKE_SOURCE_DIR}/core/lib/packet/src/packet.c
)
target_include_directories(test_net_dhcp_dns PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/net/include
    ${CMAKE_SOURCE_DIR}/core/lib/packet/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_compile_options(test_net_dhcp_dns PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_net_dhcp_dns COMMAND test_net_dhcp_dns)
set_tests_properties(host_test_net_dhcp_dns PROPERTIES LABELS "netstack;network;dhcp;dns")

add_executable(test_netstack_dhcp_dns_tcp
    test_netstack_dhcp_dns_tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_services.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
    ${CMAKE_SOURCE_DIR}/core/lib/net/src/dhcp_client.c
    ${CMAKE_SOURCE_DIR}/core/lib/net/src/dns_client.c
    ${CMAKE_SOURCE_DIR}/core/lib/net/src/netif.c
)
target_include_directories(test_netstack_dhcp_dns_tcp PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/net/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_definitions(test_netstack_dhcp_dns_tcp PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_netstack_dhcp_dns_tcp PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_netstack_dhcp_dns_tcp COMMAND test_netstack_dhcp_dns_tcp)
set_tests_properties(host_test_netstack_dhcp_dns_tcp PROPERTIES LABELS "netstack;network;dhcp;dns;tcp")

add_executable(test_netstack_ipc
    test_netstack_ipc.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_ipc.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
)
target_include_directories(test_netstack_ipc PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_definitions(test_netstack_ipc PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_netstack_ipc PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_netstack_ipc COMMAND test_netstack_ipc)
set_tests_properties(host_test_netstack_ipc PROPERTIES LABELS "netstack;network;ipc;security")

add_executable(test_netstack_tcp_lifecycle
    test_netstack_tcp_lifecycle.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_ipc.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
)
target_include_directories(test_netstack_tcp_lifecycle PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_definitions(test_netstack_tcp_lifecycle PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_netstack_tcp_lifecycle PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_netstack_tcp_lifecycle COMMAND test_netstack_tcp_lifecycle)
set_tests_properties(host_test_netstack_tcp_lifecycle PROPERTIES LABELS "netstack;network;ipc;tcp;lifecycle")

add_executable(test_netstack_tcp_flow_control
    test_netstack_tcp_flow_control.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_ipc.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
)
target_include_directories(test_netstack_tcp_flow_control PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_definitions(test_netstack_tcp_flow_control PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_netstack_tcp_flow_control PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_netstack_tcp_flow_control COMMAND test_netstack_tcp_flow_control)
set_tests_properties(host_test_netstack_tcp_flow_control PROPERTIES LABELS "netstack;network;ipc;tcp;flowcontrol")

add_executable(test_netstack_tcp_reliability
    test_netstack_tcp_reliability.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_ipc.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
)
target_include_directories(test_netstack_tcp_reliability PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_definitions(test_netstack_tcp_reliability PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_netstack_tcp_reliability PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_netstack_tcp_reliability COMMAND test_netstack_tcp_reliability)
set_tests_properties(host_test_netstack_tcp_reliability PROPERTIES LABELS "netstack;network;ipc;tcp;reliability")

# BH-NET-P0-010A2: simulated backend failure harness
add_executable(test_net_backend_sim
    test_net_backend_sim.c
    net_backend_sim.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/driver_virtio_adapter.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/lib/packet/src/packet.c
)
target_include_directories(test_net_backend_sim PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/packet/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_definitions(test_net_backend_sim PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_net_backend_sim PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_net_backend_sim COMMAND test_net_backend_sim)
set_tests_properties(host_test_net_backend_sim PROPERTIES LABELS "netstack;network;backend;sim")

# BH-NET-P0-010A2: multi-profile qualification
add_executable(test_netstack_multi_profile
    test_netstack_multi_profile.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_ipc.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
)
target_include_directories(test_netstack_multi_profile PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_definitions(test_netstack_multi_profile PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_netstack_multi_profile PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_netstack_multi_profile COMMAND test_netstack_multi_profile)
set_tests_properties(host_test_netstack_multi_profile PROPERTIES LABELS "netstack;network;profile")

# Multi-profile variants
foreach(profdef MPU_ONLY MMU_LITE)
    add_executable(test_netstack_multi_profile_${profdef}
        test_netstack_multi_profile.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_ipc.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
    )
    target_include_directories(test_netstack_multi_profile_${profdef} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src
        ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_SOURCE_DIR}/interface/uapi
    )
    if(profdef STREQUAL "MPU_ONLY")
        target_compile_definitions(test_netstack_multi_profile_${profdef} PRIVATE BHARAT_HOST_TEST=1 BHARAT_PROFILE_MPU_ONLY=1)
    else()
        target_compile_definitions(test_netstack_multi_profile_${profdef} PRIVATE BHARAT_HOST_TEST=1 BHARAT_PROFILE_MMU_LITE=1)
    endif()
    target_compile_options(test_netstack_multi_profile_${profdef} PRIVATE -UNDEBUG -Wall -Wextra)
    add_test(NAME host_test_netstack_multi_profile_${profdef} COMMAND test_netstack_multi_profile_${profdef})
    set_tests_properties(host_test_netstack_multi_profile_${profdef} PROPERTIES LABELS "netstack;network;profile")
endforeach()

# BH-NET-P0-010A3: sustained traffic (production TCP stack)
add_executable(test_netstack_sustained
    test_netstack_sustained.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_ipc.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
)
target_include_directories(test_netstack_sustained PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_definitions(test_netstack_sustained PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_netstack_sustained PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_netstack_sustained COMMAND test_netstack_sustained)
set_tests_properties(host_test_netstack_sustained PROPERTIES LABELS "netstack;network;sustained")

foreach(profdef MPU_ONLY MMU_LITE)
    add_executable(test_netstack_sustained_${profdef}
        test_netstack_sustained.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_ipc.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
    )
    target_include_directories(test_netstack_sustained_${profdef} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src
        ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_SOURCE_DIR}/interface/uapi
    )
    if(profdef STREQUAL "MPU_ONLY")
        target_compile_definitions(test_netstack_sustained_${profdef} PRIVATE BHARAT_HOST_TEST=1 BHARAT_PROFILE_MPU_ONLY=1)
    else()
        target_compile_definitions(test_netstack_sustained_${profdef} PRIVATE BHARAT_HOST_TEST=1 BHARAT_PROFILE_MMU_LITE=1)
    endif()
    target_compile_options(test_netstack_sustained_${profdef} PRIVATE -UNDEBUG -Wall -Wextra)
    add_test(NAME host_test_netstack_sustained_${profdef} COMMAND test_netstack_sustained_${profdef})
    set_tests_properties(host_test_netstack_sustained_${profdef} PROPERTIES LABELS "netstack;network;sustained")
endforeach()

# BH-NET-P0-010A: extended congestion-window qualification (developer)
option(BHARAT_HOST_NETSTACK_EXTENDED_STRESS
    "Build the larger provisioned TCP congestion-window qualification" OFF)
if(BHARAT_HOST_NETSTACK_EXTENDED_STRESS)
    add_executable(test_netstack_tcp_extended_cwnd
        test_netstack_tcp_reliability.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_ipc.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
    )
    target_include_directories(test_netstack_tcp_extended_cwnd PRIVATE
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src
        ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_SOURCE_DIR}/interface/uapi
    )
    target_compile_definitions(test_netstack_tcp_extended_cwnd PRIVATE
        BHARAT_HOST_TEST=1
        BH_NETSTACK_EXTENDED_CWND_TEST=1
        TCP_CC_MAX_CWND=262144u
        TCP_RETX_POOL_SIZE=128u
    )
    target_compile_options(test_netstack_tcp_extended_cwnd PRIVATE -UNDEBUG -Wall -Wextra)
    add_test(NAME host_test_netstack_tcp_extended_cwnd
        COMMAND test_netstack_tcp_extended_cwnd)
    set_tests_properties(host_test_netstack_tcp_extended_cwnd PROPERTIES
        LABELS "netstack;network;tcp;stress"
        TIMEOUT 60)
endif()



add_executable(test_netstack_udp_dns
    test_netstack_udp_dns.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_ipc.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_services.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
    ${CMAKE_SOURCE_DIR}/core/lib/net/src/dhcp_client.c
    ${CMAKE_SOURCE_DIR}/core/lib/net/src/dns_client.c
    ${CMAKE_SOURCE_DIR}/core/lib/net/src/netif.c
)
target_include_directories(test_netstack_udp_dns PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/net/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_definitions(test_netstack_udp_dns PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_netstack_udp_dns PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_netstack_udp_dns COMMAND test_netstack_udp_dns)
set_tests_properties(host_test_netstack_udp_dns PROPERTIES LABELS "netstack;network;udp;dns;security")

add_executable(test_netstack_stream
    test_netstack_stream.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_ipc.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
)
target_include_directories(test_netstack_stream PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_definitions(test_netstack_stream PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_netstack_stream PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_netstack_stream COMMAND test_netstack_stream)
set_tests_properties(host_test_netstack_stream PROPERTIES LABELS "netstack;network;ipc;tcp;security")

# Profile-aware IPC payload ceiling tests. Each profile is compiled with the
# same contract header the kernel/service uses for that build configuration.
function(add_netstack_ipc_profile_test target_name endpoint_max compact_fits extra_defs)
    add_executable(${target_name} test_netstack_ipc_profile.c)
    target_include_directories(${target_name} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/services/netstack/src
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_SOURCE_DIR}/interface/uapi
        ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    )
    target_compile_definitions(${target_name} PRIVATE
        TEST_EXPECTED_ENDPOINT_MAX=${endpoint_max}
        TEST_EXPECT_COMPACT_FITS=${compact_fits}
        ${extra_defs}
    )
    target_compile_options(${target_name} PRIVATE -UNDEBUG -Wall -Wextra)
    add_test(NAME host_test_netstack_ipc_profile_${target_name} COMMAND ${target_name})
    set_tests_properties(host_test_netstack_ipc_profile_${target_name} PROPERTIES LABELS "netstack;network;ipc;profile")
endfunction()

add_netstack_ipc_profile_test(test_netstack_ipc_profile_default 128 1 "")
add_netstack_ipc_profile_test(test_netstack_ipc_profile_rtos 64 0 "Profile_RTOS=1")
add_netstack_ipc_profile_test(test_netstack_ipc_profile_numa 256 1 "FEATURE_NUMA_AWARE=1")

add_executable(test_netstack_native_service
    test_netstack_native_service.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/checksum.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/icmp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/ipv4.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/loopback.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netbuf.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_auth.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_ipc.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_runtime.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_transfer.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/netstack_transport.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/socket_table.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/tcp.c
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src/udp.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_validate.c
)
target_include_directories(test_netstack_native_service PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/netstack/src
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface/uapi
)
target_compile_definitions(test_netstack_native_service PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_netstack_native_service PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_netstack_native_service COMMAND test_netstack_native_service)
set_tests_properties(host_test_netstack_native_service PROPERTIES LABELS "netstack;network;ipc;tcp;security;runtime")

add_subdirectory(ipc)

# SPDX-License-Identifier: MIT
add_executable(host_test_diag_ring test_diag_ring.c ${CMAKE_SOURCE_DIR}/core/lib/diag/src/diag_ring.c ${CMAKE_SOURCE_DIR}/core/lib/diag/src/diag_emit.c)
target_include_directories(host_test_diag_ring PRIVATE ${CMAKE_SOURCE_DIR}/core/lib/diag/include ../../interface/uapi ../../interface/include)
target_compile_definitions(host_test_diag_ring PRIVATE BHARAT_DIAG_ENABLED=1 BHARAT_DIAG_MAX_PAYLOAD=256)
add_test(NAME host_test_diag_ring COMMAND host_test_diag_ring)
add_executable(host_test_diag_contract test_diag_contract.c)
target_include_directories(host_test_diag_contract PRIVATE ../../interface/uapi)
add_test(NAME host_test_diag_contract COMMAND host_test_diag_contract)
add_executable(host_test_diag_collector test_diag_collector.c ${CMAKE_SOURCE_DIR}/core/lib/diag/src/diag_ring.c ${CMAKE_SOURCE_DIR}/core/services/system/diag/src/diag_collector.c)
target_include_directories(host_test_diag_collector PRIVATE ${CMAKE_SOURCE_DIR}/core/lib/diag/include ${CMAKE_SOURCE_DIR}/core/services/system/diag/include ../../interface/uapi ../../interface/include)
add_test(NAME host_test_diag_collector COMMAND host_test_diag_collector)

# Seqlock Concurrency Test
add_executable(test_bh_seqlock_concurrency
    test_bh_seqlock_concurrency.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_seqlock.c
    ${CMAKE_SOURCE_DIR}/core/arch/x86/x86_64/cpu_relax.c
)
target_include_directories(test_bh_seqlock_concurrency PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_link_libraries(test_bh_seqlock_concurrency PRIVATE pthread)
add_test(NAME host_test_bh_seqlock_concurrency COMMAND test_bh_seqlock_concurrency)

# URPC SPSC Concurrency Test
add_executable(host_test_urpc_concurrency
    test_urpc_concurrency.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/lib/ds/urpc_ring.c
)
target_include_directories(host_test_urpc_concurrency PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
)
target_link_libraries(host_test_urpc_concurrency PRIVATE pthread)
add_test(NAME host_test_urpc_concurrency COMMAND host_test_urpc_concurrency)

# Tiny UI Userspace Stack Test
add_executable(host_test_tiny_ui_stack
    ../test_tiny_ui_stack.c
    ${CMAKE_SOURCE_DIR}/core/stacks/ui/lcd/tiny_ui.c
    ${CMAKE_SOURCE_DIR}/core/stacks/ui/theme/default_theme.c
)
target_include_directories(host_test_tiny_ui_stack PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_link_libraries(host_test_tiny_ui_stack PRIVATE bharat_ui_tokens)
add_test(NAME host_test_tiny_ui_stack COMMAND host_test_tiny_ui_stack)
set_tests_properties(host_test_tiny_ui_stack PROPERTIES LABELS "ui")

# UI Theme Host Test
add_executable(host_test_theme
    ../ui/test_theme.c
    ${CMAKE_SOURCE_DIR}/core/stacks/ui/theme/default_theme.c
)
target_include_directories(host_test_theme PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_link_libraries(host_test_theme PRIVATE bharat_ui_tokens)
add_test(NAME host_test_theme COMMAND host_test_theme)
set_tests_properties(host_test_theme PROPERTIES LABELS "ui")

# Pictures made from delivery/assets
add_executable(host_test_ui_images ../ui/test_images.c)
target_link_libraries(host_test_ui_images PRIVATE bharat_ui_images bharat_ui_tokens)
add_test(NAME host_test_ui_images COMMAND host_test_ui_images)
set_tests_properties(host_test_ui_images PROPERTIES LABELS "ui")


add_executable(host_test_ai_sched_fallback
    sched/test_ai_sched_fallback.c
)
target_include_directories(host_test_ai_sched_fallback PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_BINARY_DIR}/generated/include
    ${CMAKE_SOURCE_DIR}/staging/ai)
target_compile_definitions(host_test_ai_sched_fallback PRIVATE TESTING=1 BHARAT_HOST_TEST)
add_test(NAME host_test_ai_sched_fallback COMMAND host_test_ai_sched_fallback)
set_tests_properties(host_test_ai_sched_fallback PROPERTIES LABELS "scheduler")

add_executable(host_test_robot_platform
    platform/qemu/robot/test_robot_platform.c
    ${CMAKE_SOURCE_DIR}/core/platform/qemu/robot/robot_platform.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/virtual/virtual_sensors.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/virtual/virtual_encoder.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/replay/sensor_trace_replay.c
    ${CMAKE_SOURCE_DIR}/core/drivers/actuator/virtual/virtual_motors.c)
target_include_directories(host_test_robot_platform PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/interface/include)
add_test(NAME host_test_robot_platform COMMAND host_test_robot_platform)

# Unified Boot Event Pipeline Host Test
add_executable(host_test_boot_events
    ../boot/test_boot_events.c
    host_stubs.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/boot/boot_events.c
)
target_include_directories(host_test_boot_events PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
)
# BHARAT_KERNEL and BHARAT_BOOT_GUI enable the boot GUI progress hook that this test fakes.
target_compile_definitions(host_test_boot_events PRIVATE BHARAT_HOST_TEST=1 BHARAT_KERNEL=1 BHARAT_BOOT_GUI=1)
add_test(NAME host_test_boot_events COMMAND host_test_boot_events)
set_tests_properties(host_test_boot_events PROPERTIES LABELS "boot")

# The identity of a boot, and the seed for it in a device tree
add_executable(host_test_boot_session
    ../boot/test_boot_session.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/boot/boot_session.c
    ${CMAKE_SOURCE_DIR}/core/boot/src/adapters/fdt/fdt_adapter.c
    ${CMAKE_SOURCE_DIR}/core/boot/src/boot_info.c
)
target_include_directories(host_test_boot_session PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/kernel/src
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/core/boot/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
)
target_compile_definitions(host_test_boot_session PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(host_test_boot_session PRIVATE -UNDEBUG -fsanitize=address,undefined)
target_link_options(host_test_boot_session PRIVATE -fsanitize=address,undefined)
add_test(NAME host_test_boot_session COMMAND host_test_boot_session)
set_tests_properties(host_test_boot_session PROPERTIES LABELS "boot;security")

# Graphical Boot Diagnostics Host Test
add_executable(host_test_boot_diagnostics
    ../ui/test_boot_diagnostics.c
    host_stubs.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/boot/boot_events.c
)
target_include_directories(host_test_boot_diagnostics PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/experience/shell
)
target_compile_definitions(host_test_boot_diagnostics PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_boot_diagnostics COMMAND host_test_boot_diagnostics)
set_tests_properties(host_test_boot_diagnostics PROPERTIES LABELS "ui")

# What the system reports about itself: kernel, then process manager with client library
add_executable(host_test_system_query
    ../system_info/test_system_query.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/process/system_query.c
)
target_include_directories(host_test_system_query PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
)
target_compile_definitions(host_test_system_query PRIVATE BHARAT_HOST_TEST=1 BHARAT_BOOT_GUI=1)
add_test(NAME host_test_system_query COMMAND host_test_system_query)
set_tests_properties(host_test_system_query PROPERTIES LABELS "kernel")

add_executable(host_test_system_info
    ../system_info/test_system_info.c
    ${CMAKE_SOURCE_DIR}/core/services/process_manager/system_info.c
    ${CMAKE_SOURCE_DIR}/core/lib/system_info/src/client.c
)
target_include_directories(host_test_system_info PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/services/process_manager
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/system_info/include
    ${CMAKE_SOURCE_DIR}/core/lib/namesvc/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_SOURCE_DIR}/core/lib/handle
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
)
target_compile_definitions(host_test_system_info PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_system_info COMMAND host_test_system_info)
set_tests_properties(host_test_system_info PROPERTIES LABELS "services")

# The commands of the terminal program
set(SYSTEM_SHELL_DIR ${CMAKE_SOURCE_DIR}/core/services/system/shell)
add_executable(host_test_terminal_commands
    ../ui/test_terminal_commands.c
    ${CMAKE_SOURCE_DIR}/experience/apps/terminal/terminal_commands.c
    ${SYSTEM_SHELL_DIR}/src/shell_auth.c
    ${SYSTEM_SHELL_DIR}/src/shell_dispatch.c
    ${SYSTEM_SHELL_DIR}/src/shell_parser.c
    ${SYSTEM_SHELL_DIR}/src/shell_session.c
    ${SYSTEM_SHELL_DIR}/src/commands/shell_commands.c
)
target_include_directories(host_test_terminal_commands PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/experience/apps/terminal
    ${CMAKE_SOURCE_DIR}/core/lib/system_info/include
    ${SYSTEM_SHELL_DIR}/include
)
target_compile_definitions(host_test_terminal_commands PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_terminal_commands COMMAND host_test_terminal_commands)
set_tests_properties(host_test_terminal_commands PROPERTIES LABELS "ui")

# Shell Model Host Test
add_executable(host_test_shell_model
    ../ui/test_shell_model.c
    ${CMAKE_SOURCE_DIR}/experience/shell/shell_model.c
)
target_include_directories(host_test_shell_model PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/experience/shell
)
target_compile_definitions(host_test_shell_model PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_shell_model COMMAND host_test_shell_model)
set_tests_properties(host_test_shell_model PROPERTIES LABELS "ui")

# Shell Layout Host Test. The shell itself is tested with the real LVGL in tools/ui_simulator.
add_executable(host_test_shell_layout
    ../ui/test_shell_layout.c
    ${CMAKE_SOURCE_DIR}/experience/shell/shell_layout.c
)
target_include_directories(host_test_shell_layout PRIVATE ${CMAKE_SOURCE_DIR}/experience/shell)
add_test(NAME host_test_shell_layout COMMAND host_test_shell_layout)
set_tests_properties(host_test_shell_layout PROPERTIES LABELS "ui")

# EDU DMA Mock Host Test
add_executable(host_test_edu_dma_mock
    test_edu_dma_mock.c
    ${CMAKE_SOURCE_DIR}/core/drivers/dma/edu_dma.c
)
target_include_directories(host_test_edu_dma_mock PRIVATE
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_compile_definitions(host_test_edu_dma_mock PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_edu_dma_mock COMMAND host_test_edu_dma_mock)
set_tests_properties(host_test_edu_dma_mock PROPERTIES LABELS "dma")

# Protection Domain Backend-Truth & Fail-Closed Host Test
add_executable(host_test_prot_domain_truth
    mm/test_prot_domain_truth.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/prot_domain.c
)
target_include_directories(host_test_prot_domain_truth PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
    ${CMAKE_BINARY_DIR}/generated/include
    ${CMAKE_BINARY_DIR}/generated/include
)
target_compile_definitions(host_test_prot_domain_truth PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_prot_domain_truth COMMAND host_test_prot_domain_truth)
set_tests_properties(host_test_prot_domain_truth PROPERTIES LABELS "mm;protection")

add_executable(host_test_mpu_user_window mm/test_mpu_user_window.c)
target_include_directories(host_test_mpu_user_window PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_BINARY_DIR}/generated/include
)
target_compile_definitions(host_test_mpu_user_window PRIVATE BHARAT_HOST_TEST=1)
find_package(Threads REQUIRED)
target_link_libraries(host_test_mpu_user_window PRIVATE Threads::Threads)
add_test(NAME host_test_mpu_user_window COMMAND host_test_mpu_user_window)
set_tests_properties(host_test_mpu_user_window PROPERTIES LABELS "mm;protection")

add_executable(host_test_mpu_user_window_small mm/test_mpu_user_window_small.c)
target_include_directories(host_test_mpu_user_window_small PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_BINARY_DIR}/generated/include
)
target_compile_definitions(host_test_mpu_user_window_small PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_mpu_user_window_small COMMAND host_test_mpu_user_window_small)
set_tests_properties(host_test_mpu_user_window_small PROPERTIES LABELS "mm;protection")

add_executable(host_test_trap_fault
    syscall/test_trap_fault.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/trap/trap_fault.c
)
target_include_directories(host_test_trap_fault PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/core/arch/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_BINARY_DIR}/generated/include
)
target_compile_definitions(host_test_trap_fault PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_trap_fault COMMAND host_test_trap_fault)
set_tests_properties(host_test_trap_fault PROPERTIES LABELS "trap")




add_executable(host_test_sched_deadline_protocol
    sched/test_sched_deadline_protocol.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/sched/sched_completion_protocol.c
)
target_include_directories(host_test_sched_deadline_protocol PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/kernel/src/sched
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/hal/include
    ${CMAKE_SOURCE_DIR}/core/lib/rbtree/include
    ${CMAKE_SOURCE_DIR}/core/boot/include
    ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include
    ${CMAKE_BINARY_DIR}/generated/include
)
target_compile_definitions(host_test_sched_deadline_protocol PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_sched_deadline_protocol COMMAND host_test_sched_deadline_protocol)
set_tests_properties(host_test_sched_deadline_protocol PROPERTIES LABELS "scheduler")

add_executable(host_test_ipc_urgent_requests ipc/test_ipc_urgent_requests.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/endpoint_ipc.c)
target_include_directories(host_test_ipc_urgent_requests PRIVATE ${TLB_HOST_INCLUDES})
target_compile_definitions(host_test_ipc_urgent_requests PRIVATE BHARAT_HOST_TEST=1 BHARAT_IPC_URGENT_REQUESTS=1)
target_compile_options(host_test_ipc_urgent_requests PRIVATE -UNDEBUG)
add_test(NAME host_test_ipc_urgent_requests COMMAND host_test_ipc_urgent_requests)
set_tests_properties(host_test_ipc_urgent_requests PROPERTIES LABELS "ipc")

add_executable(host_test_ipc_loans ipc/test_ipc_loans.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/endpoint_ipc.c)
target_include_directories(host_test_ipc_loans PRIVATE ${TLB_HOST_INCLUDES})
target_compile_definitions(host_test_ipc_loans PRIVATE BHARAT_HOST_TEST=1 BHARAT_SCHED_BUDGETS_TEST=1
    BHARAT_IPC_URGENT_REQUESTS=1 BHARAT_IPC_CALLER_PAYS=1)
target_compile_options(host_test_ipc_loans PRIVATE -UNDEBUG)
add_test(NAME host_test_ipc_loans COMMAND host_test_ipc_loans)
set_tests_properties(host_test_ipc_loans PROPERTIES LABELS "ipc")

# Pending endpoint transfers exercise the actual CSpace/revocation boundary.
add_executable(test_ipc_transfer_lifetime
    test_ipc_transfer_lifetime.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_same_object.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/endpoint_ipc.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_cspace.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_dispatch.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_revoke.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_access.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_copies.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_remote.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_mpsc_ring.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_endpoint.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_transaction.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_replay.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_fabric.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_policy.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_id_allocator.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_validate.c
)
target_include_directories(test_ipc_transfer_lifetime PRIVATE
    ${TLB_HOST_INCLUDES}
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
)
target_compile_definitions(test_ipc_transfer_lifetime PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_ipc_transfer_lifetime COMMAND test_ipc_transfer_lifetime)
set_tests_properties(host_test_ipc_transfer_lifetime PROPERTIES LABELS "ipc;capability;p0-security")
option(BHARAT_IPC_TRANSFER_SANITIZERS "Instrument pending IPC transfer regression with ASan/UBSan" OFF)
if(BHARAT_IPC_TRANSFER_SANITIZERS)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        message(FATAL_ERROR "BHARAT_IPC_TRANSFER_SANITIZERS requires GCC or Clang")
    endif()
    target_compile_options(test_ipc_transfer_lifetime PRIVATE
        -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(test_ipc_transfer_lifetime PRIVATE
        -fsanitize=address,undefined)
endif()

# One slot used more often than a handle can count, and millions of random operations
add_executable(test_cap_stress
    test_cap_stress.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_cspace.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_dispatch.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_revoke.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_access.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_copies.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_remote.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_policy.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_mpsc_ring.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_endpoint.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_transaction.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_replay.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_fabric.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_id_allocator.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_validate.c
)
target_include_directories(test_cap_stress PRIVATE
    ${TLB_HOST_INCLUDES}
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
)
target_compile_definitions(test_cap_stress PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_cap_stress PRIVATE -O2 -UNDEBUG)
add_test(NAME host_test_cap_stress COMMAND test_cap_stress)
set_tests_properties(host_test_cap_stress PROPERTIES LABELS "capability")

# System calls that use capabilities away from the home CPU of their program
add_executable(test_cap_copies
    test_cap_copies.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/endpoint_ipc.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_cspace.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_dispatch.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_revoke.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_access.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_copies.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_remote.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/cap/cap_policy.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_mpsc_ring.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_endpoint.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_transaction.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_replay.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ipc/fabric/mk_fabric.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_id_allocator.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_validate.c
)
target_include_directories(test_cap_copies PRIVATE
    ${TLB_HOST_INCLUDES}
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
)
target_compile_definitions(test_cap_copies PRIVATE BHARAT_HOST_TEST=1)
add_test(NAME host_test_cap_copies COMMAND test_cap_copies)
set_tests_properties(host_test_cap_copies PROPERTIES LABELS "ipc;capability;p0-security")

add_executable(test_slab_stock mm/test_slab_stock.c ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/pmm/slab.c)
target_include_directories(test_slab_stock PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/core/kernel/src ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/include ${CMAKE_SOURCE_DIR}/core/hal/include)
target_compile_options(test_slab_stock PRIVATE -UNDEBUG -ffunction-sections -fdata-sections)
target_link_options(test_slab_stock PRIVATE -Wl,--gc-sections)
target_link_libraries(test_slab_stock PRIVATE pthread)
add_test(NAME host_test_slab_stock COMMAND test_slab_stock)
set_tests_properties(host_test_slab_stock PROPERTIES LABELS "pmm")

# The same allocator with objects that each CPU reserves for real-time threads
add_executable(test_rt_pool mm/test_rt_pool.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/pmm/rt_pool.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/pmm/slab.c
)
target_include_directories(test_rt_pool BEFORE PRIVATE mm/rt_pool ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/core/kernel/src ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/include ${CMAKE_SOURCE_DIR}/core/hal/include ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include)
target_compile_options(test_rt_pool PRIVATE -UNDEBUG)
target_link_libraries(test_rt_pool PRIVATE pthread)
add_test(NAME host_test_rt_pool COMMAND test_rt_pool)
set_tests_properties(host_test_rt_pool PROPERTIES LABELS "pmm")

# The same with BHARAT_KMEM_ALLOCATOR=RT_POOL_STRICT
add_executable(test_rt_pool_strict mm/test_rt_pool.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/pmm/rt_pool.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/pmm/slab.c
)
target_include_directories(test_rt_pool_strict BEFORE PRIVATE mm/rt_pool ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/core/kernel/src ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/include ${CMAKE_SOURCE_DIR}/core/hal/include ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include)
target_compile_definitions(test_rt_pool_strict PRIVATE BHARAT_KMEM_RT_STRICT=1)
target_compile_options(test_rt_pool_strict PRIVATE -UNDEBUG)
target_link_libraries(test_rt_pool_strict PRIVATE pthread)
add_test(NAME host_test_rt_pool_strict COMMAND test_rt_pool_strict)
set_tests_properties(host_test_rt_pool_strict PROPERTIES LABELS "pmm")

add_executable(test_page_allocator mm/test_page_allocator.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/pmm/pmm_buddy.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/pmm/pmm_pcache.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/pmm/pmm_lifecycle.c
    ${CMAKE_SOURCE_DIR}/core/kernel/src/ds/bh_refcount.c
)
target_include_directories(test_page_allocator PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include ${CMAKE_SOURCE_DIR}/core/kernel/src ${CMAKE_SOURCE_DIR}/core/kernel/src/mm/pmm ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/include ${CMAKE_SOURCE_DIR}/core/hal/include ${CMAKE_SOURCE_DIR}/core/boot/include ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include)
target_compile_options(test_page_allocator PRIVATE -UNDEBUG -ffunction-sections -fdata-sections)
target_link_options(test_page_allocator PRIVATE -Wl,--gc-sections)
target_link_libraries(test_page_allocator PRIVATE pthread)
add_test(NAME host_test_page_allocator COMMAND test_page_allocator)
set_tests_properties(host_test_page_allocator PROPERTIES LABELS "pmm")

add_executable(test_scpi
    protocols/scpi/test_scpi.c
    ${CMAKE_SOURCE_DIR}/core/stacks/scpi/scpi_core.c
    ${CMAKE_SOURCE_DIR}/core/stacks/scpi/scpi_virt_instr.c
)
target_include_directories(test_scpi PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
target_compile_options(test_scpi PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_scpi COMMAND test_scpi)
set_tests_properties(host_test_scpi PROPERTIES LABELS "protocol;scpi;semiconductor")

add_executable(test_modbus
    protocols/modbus/test_modbus.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/modbus_crc.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/modbus_frame.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/modbus_stream.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/modbus_rtu_stream.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/modbus_server.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/modbus_client.c
)
target_include_directories(test_modbus PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
target_compile_options(test_modbus PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_modbus COMMAND test_modbus)
set_tests_properties(host_test_modbus PROPERTIES LABELS "protocol;modbus;industrial")

add_executable(test_industrial_alarm
    test_industrial_alarm.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/industrial_alarm.c
)
target_include_directories(test_industrial_alarm PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
target_compile_options(test_industrial_alarm PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_industrial_alarm COMMAND test_industrial_alarm)
set_tests_properties(host_test_industrial_alarm PROPERTIES LABELS "alarm;industrial;anomaly")

add_executable(bench_industrial_alarm
    bench_industrial_alarm.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/industrial_alarm.c
)
target_include_directories(bench_industrial_alarm PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
target_compile_options(bench_industrial_alarm PRIVATE -UNDEBUG -Wall -Wextra)

add_executable(test_energy_monitor
    protocols/modbus/test_energy_monitor.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/modbus_crc.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/modbus_frame.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/modbus_stream.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/modbus_rtu_stream.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/modbus_server.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/modbus_client.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/energy_monitor.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/device_health.c
    ${CMAKE_SOURCE_DIR}/core/stacks/modbus/polling.c
)
target_include_directories(test_energy_monitor PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
)
target_compile_options(test_energy_monitor PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_energy_monitor COMMAND test_energy_monitor)
set_tests_properties(host_test_energy_monitor PROPERTIES LABELS "protocol;modbus;industrial;energy")

add_executable(test_sensor_hub_universal
    services/test_sensor_hub_universal.c
    ${CMAKE_SOURCE_DIR}/core/services/sensor_hub/hub_core.c
)
target_include_directories(test_sensor_hub_universal PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/sensor_hub
)
target_compile_options(test_sensor_hub_universal PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_sensor_hub_universal COMMAND test_sensor_hub_universal)
set_tests_properties(host_test_sensor_hub_universal PROPERTIES LABELS "sensor;service")

add_executable(test_actuator_mgr_universal
    services/test_actuator_mgr_universal.c
    ${CMAKE_SOURCE_DIR}/core/services/device/actuator_mgr/policy.c
)
target_include_directories(test_actuator_mgr_universal PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/device/actuator_mgr
)
target_compile_options(test_actuator_mgr_universal PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_actuator_mgr_universal COMMAND test_actuator_mgr_universal)
set_tests_properties(host_test_actuator_mgr_universal PROPERTIES LABELS "actuator;service")

add_executable(test_conveyor
    services/test_conveyor.c
    ${CMAKE_SOURCE_DIR}/core/services/sensor_hub/hub_core.c
    ${CMAKE_SOURCE_DIR}/core/services/device/actuator_mgr/policy.c
    ${CMAKE_SOURCE_DIR}/experience/apps/machine_controller/belt_control.c
    ${CMAKE_SOURCE_DIR}/experience/apps/conveyor_simulator/conveyor_model.c
)
target_include_directories(test_conveyor PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/services/sensor_hub
    ${CMAKE_SOURCE_DIR}/core/services/device/actuator_mgr
    ${CMAKE_SOURCE_DIR}/experience/apps/machine_controller
    ${CMAKE_SOURCE_DIR}/experience/apps/conveyor_simulator
)
target_compile_options(test_conveyor PRIVATE -UNDEBUG -Wall -Wextra)
target_link_libraries(test_conveyor PRIVATE m)
add_test(NAME host_test_conveyor COMMAND test_conveyor)
set_tests_properties(host_test_conveyor PROPERTIES LABELS "sensor;actuator;service")

set(MOBILE_HOST_TEST_SOURCES
    ${CMAKE_SOURCE_DIR}/core/services/mobile/telephony_service_ipc.c
    ${CMAKE_SOURCE_DIR}/core/services/mobile/sim_cellular_service.c
    ${CMAKE_SOURCE_DIR}/core/drivers/modem/modem_backend.c
    ${CMAKE_SOURCE_DIR}/interface/sdk/mobile/bharat_mobile_sdk.c
    ${CMAKE_SOURCE_DIR}/core/services/device_power/power_backend_adapter.c
    ${CMAKE_SOURCE_DIR}/core/services/device_power/battery_monitor.c
    ${CMAKE_SOURCE_DIR}/core/services/device_power/charging_policy.c
    ${CMAKE_SOURCE_DIR}/core/services/device_power/power_events.c
    ${CMAKE_SOURCE_DIR}/core/services/device_power/power_state.c
    ${CMAKE_SOURCE_DIR}/core/services/device_power/thermal_policy_svc.c
    ${CMAKE_SOURCE_DIR}/core/drivers/power/power_framework.c
    ${CMAKE_SOURCE_DIR}/core/drivers/power/simulation/sim_power_backend.c
    ${CMAKE_SOURCE_DIR}/interface/sdk/power/bharat_power_sdk.c
    ${CMAKE_SOURCE_DIR}/interface/sdk/power/battery_client.c
)
set(MOBILE_HOST_TEST_INCLUDES
    ${CMAKE_SOURCE_DIR}/interface/contracts/mobile
    ${CMAKE_SOURCE_DIR}/interface/contracts/power
    ${CMAKE_SOURCE_DIR}/interface/sdk/mobile
    ${CMAKE_SOURCE_DIR}/interface/sdk/power
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/services/mobile
    ${CMAKE_SOURCE_DIR}/core/services/device_power
    ${CMAKE_SOURCE_DIR}/core/drivers/modem
    ${CMAKE_SOURCE_DIR}/core/drivers/power
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
)

add_executable(test_mobile_runtime_wp003
    ${CMAKE_SOURCE_DIR}/quality/tests/mobile/host/test_mobile_runtime_wp003.c
    ${MOBILE_HOST_TEST_SOURCES}
)
target_include_directories(test_mobile_runtime_wp003 PRIVATE ${MOBILE_HOST_TEST_INCLUDES})
target_compile_options(test_mobile_runtime_wp003 PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME host_test_mobile_runtime_wp003 COMMAND test_mobile_runtime_wp003)
set_tests_properties(host_test_mobile_runtime_wp003 PROPERTIES LABELS "mobile;security;service")

add_executable(test_mobile_security_wp003r
    ${CMAKE_SOURCE_DIR}/quality/tests/mobile/host/test_mobile_security_wp003r.c
    ${MOBILE_HOST_TEST_SOURCES}
)
target_include_directories(test_mobile_security_wp003r PRIVATE ${MOBILE_HOST_TEST_INCLUDES})
target_compile_options(test_mobile_security_wp003r PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME host_test_mobile_security_wp003r COMMAND test_mobile_security_wp003r)
set_tests_properties(host_test_mobile_security_wp003r PROPERTIES LABELS "mobile;security;service")

add_executable(test_at_response_parser
    ${CMAKE_SOURCE_DIR}/quality/tests/mobile/host/test_at_response_parser.c
    ${CMAKE_SOURCE_DIR}/core/drivers/modem/at_response_parser.c
)
target_include_directories(test_at_response_parser PRIVATE
    ${CMAKE_SOURCE_DIR}/core/drivers/modem
)
target_compile_options(test_at_response_parser PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME host_test_at_response_parser COMMAND test_at_response_parser)
set_tests_properties(host_test_at_response_parser PROPERTIES LABELS "mobile;driver")

add_executable(test_at_transaction_client
    ${CMAKE_SOURCE_DIR}/quality/tests/mobile/host/test_at_transaction_client.c
    ${CMAKE_SOURCE_DIR}/core/drivers/modem/at_response_parser.c
    ${CMAKE_SOURCE_DIR}/core/drivers/modem/at_transaction_client.c
)
target_include_directories(test_at_transaction_client PRIVATE
    ${CMAKE_SOURCE_DIR}/core/drivers/modem
)
target_compile_options(test_at_transaction_client PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME host_test_at_transaction_client COMMAND test_at_transaction_client)
set_tests_properties(host_test_at_transaction_client PROPERTIES LABELS "mobile;driver")

add_executable(test_modem_status_monitor
    ${CMAKE_SOURCE_DIR}/quality/tests/mobile/host/test_modem_status_monitor.c
    ${CMAKE_SOURCE_DIR}/core/drivers/modem/at_response_parser.c
    ${CMAKE_SOURCE_DIR}/core/drivers/modem/at_transaction_client.c
    ${CMAKE_SOURCE_DIR}/core/drivers/modem/modem_status_monitor.c
)
target_include_directories(test_modem_status_monitor PRIVATE
    ${CMAKE_SOURCE_DIR}/core/drivers/modem
    ${CMAKE_SOURCE_DIR}/interface/contracts/mobile
)
target_compile_options(test_modem_status_monitor PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME host_test_modem_status_monitor COMMAND test_modem_status_monitor)
set_tests_properties(host_test_modem_status_monitor PROPERTIES LABELS "mobile;driver")

add_executable(test_devmgr
    test_devmgr.c
    ${CMAKE_SOURCE_DIR}/core/services/devmgr/devmgr_core.c
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/src/ipc.c
    ${CMAKE_SOURCE_DIR}/core/lib/cap/src/cap_validate.c
)
target_include_directories(test_devmgr PRIVATE
    ${CMAKE_SOURCE_DIR}/core/services/devmgr
    ${CMAKE_SOURCE_DIR}/core/services/common/runtime/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_SOURCE_DIR}/core/lib/cap/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
)
target_compile_definitions(test_devmgr PRIVATE BHARAT_HOST_TEST=1)
target_compile_options(test_devmgr PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME host_test_devmgr COMMAND test_devmgr)
set_tests_properties(host_test_devmgr PROPERTIES LABELS "devmgr;services;security")

# What starts and ends programs, in tests without the scheduler
foreach(long_work_test test_capability_ownership test_demand_region test_no_demand_paging
        test_process_replace test_user_image_loader_mmu test_user_image_loader_mpu
        host_test_vmm_fault test_linux_syscalls test_linux_start test_linux_family
        test_linux_ecosystem_phase4 test_ipc_transfer_lifetime test_cap_copies test_cap_stress)
    if(TARGET ${long_work_test})
        target_sources(${long_work_test} PRIVATE sched/long_work_stub.c)
        target_include_directories(${long_work_test} PRIVATE ${CMAKE_SOURCE_DIR}/core/kernel/include)
    endif()
endforeach()

add_executable(host_test_sensor_trace_replay
    drivers/test_sensor_trace_replay.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/replay/sensor_trace_replay.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/virtual/virtual_sensors.c
    ${CMAKE_SOURCE_DIR}/core/drivers/sensor/virtual/virtual_encoder.c
)
target_include_directories(host_test_sensor_trace_replay PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/interface/include
)
target_compile_options(host_test_sensor_trace_replay PRIVATE -Wall -Wextra -Werror)
add_test(NAME host_test_sensor_trace_replay COMMAND host_test_sensor_trace_replay)
set_tests_properties(host_test_sensor_trace_replay PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# BH-MEDIA-P1-003A portable PCM/WAV audio foundation host tests
set(BHARAT_AUDIO_SOURCES
    ${CMAKE_SOURCE_DIR}/core/stacks/media/audio/bh_pcm.c
    ${CMAKE_SOURCE_DIR}/core/stacks/media/audio/bh_wav.c
    ${CMAKE_SOURCE_DIR}/core/stacks/media/audio/bh_audio_sink.c
    ${CMAKE_SOURCE_DIR}/core/stacks/media/audio/bh_audio_playback.c
)
foreach(audio_test test_audio_pcm test_audio_wav test_audio_playback test_audio_stress)
    add_executable(${audio_test} ${audio_test}.c ${BHARAT_AUDIO_SOURCES})
    target_include_directories(${audio_test} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/stacks/include)
    target_compile_options(${audio_test} PRIVATE -UNDEBUG -Wall -Wextra -Werror)
    add_test(NAME host_${audio_test} COMMAND ${audio_test})
    set_tests_properties(host_${audio_test} PROPERTIES LABELS "media;audio")
endforeach()
set_tests_properties(host_test_audio_stress PROPERTIES LABELS "media;audio;stress")

add_executable(bench_audio bench_audio.c ${BHARAT_AUDIO_SOURCES})
target_include_directories(bench_audio PRIVATE
    ${CMAKE_SOURCE_DIR}/core/stacks/include)
target_compile_options(bench_audio PRIVATE -Wall -Wextra -Werror)


# BH-NET-P1-012A: VLAN + L2 bridge host tests
set(BH_BRIDGE_SRCS
    ${CMAKE_SOURCE_DIR}/core/lib/bridge/vlan.c
    ${CMAKE_SOURCE_DIR}/core/lib/bridge/bridge.c
    ${CMAKE_SOURCE_DIR}/core/lib/packet/src/packet.c
)
set(BH_BRIDGE_INCLUDES
    ${CMAKE_SOURCE_DIR}/core/lib/bridge
    ${CMAKE_SOURCE_DIR}/core/lib/packet/include
)

foreach(t test_vlan test_bridge test_bridge_fuzz test_fdb_lifecycle test_packet_ownership)
    add_executable(${t}
        ${CMAKE_SOURCE_DIR}/quality/tests/host/bridge/${t}.c
        ${BH_BRIDGE_SRCS}
    )
    target_include_directories(${t} PRIVATE ${BH_BRIDGE_INCLUDES})
    target_compile_options(${t} PRIVATE -UNDEBUG -Wall -Wextra)
    add_test(NAME host_${t} COMMAND ${t})
    set_tests_properties(host_${t} PROPERTIES LABELS "net;bridge" WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endforeach()

# BH-NET-P0-013A: firewall engine host tests and benchmark
set(BH_FIREWALL_SRCS
    ${CMAKE_SOURCE_DIR}/core/lib/firewall/bh_firewall.c
    ${CMAKE_SOURCE_DIR}/core/lib/bridge/vlan.c
    ${CMAKE_SOURCE_DIR}/core/lib/packet/src/packet.c
)
set(BH_FIREWALL_INCLUDES
    ${CMAKE_SOURCE_DIR}/core/lib/firewall
    ${CMAKE_SOURCE_DIR}/core/lib/bridge
    ${CMAKE_SOURCE_DIR}/core/lib/packet/include
    ${CMAKE_CURRENT_SOURCE_DIR}/firewall
)
foreach(t test_firewall_classify test_firewall_rules test_firewall_conntrack
          test_firewall_fuzz test_firewall_lifecycle test_firewall_oracle
          test_virtual_appliance)
    add_executable(${t}
        ${CMAKE_SOURCE_DIR}/quality/tests/host/firewall/${t}.c
        ${BH_FIREWALL_SRCS}
    )
    target_include_directories(${t} PRIVATE ${BH_FIREWALL_INCLUDES})
    target_compile_options(${t} PRIVATE -UNDEBUG -Wall -Wextra)
    add_test(NAME host_${t} COMMAND ${t})
    set_tests_properties(host_${t} PROPERTIES LABELS "net;firewall" WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endforeach()

add_executable(bench_firewall
    ${CMAKE_SOURCE_DIR}/quality/tests/host/firewall/bench_firewall.c
    ${BH_FIREWALL_SRCS}
)
target_include_directories(bench_firewall PRIVATE ${BH_FIREWALL_INCLUDES})
target_compile_options(bench_firewall PRIVATE -Wall -Wextra)

# ASan/UBSan handled by preset; ensure -fsanitize not duplicated here.

# BH-GPIO-P0-002A GPIO / pinctrl / event / debounce host tests
add_subdirectory(${CMAKE_SOURCE_DIR}/quality/tests/gpio ${CMAKE_CURRENT_BINARY_DIR}/gpio)
