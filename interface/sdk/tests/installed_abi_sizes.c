/* Compile-only ABI checks for installed public SDK headers. */
#include <bharat/actuator.h>
#include <bharat/capability.h>
#include <bharat/device.h>
#include <bharat/hmem.h>
#include <bharat/ipc.h>
#include <bharat/os.h>
#include <bharat/process.h>
#include <bharat/sensor.h>
#include <bharat/thread.h>
#include <bharat/compute/tensor.h>
#include <stddef.h>
#include <stdint.h>

#define BH_ABI_ASSERT(name, condition) _Static_assert((condition), name)

BH_ABI_ASSERT("bh_system_info_t size", sizeof(bh_system_info_t) == 64u);
BH_ABI_ASSERT("bh_cap_info_t size", sizeof(bh_cap_info_t) == 24u);
BH_ABI_ASSERT("bh_device_info_t size", sizeof(bh_device_info_t) == 48u);
BH_ABI_ASSERT("bh_message_t size",
              sizeof(bh_message_t) == (8u + sizeof(void *) + 2u * sizeof(size_t)));
BH_ABI_ASSERT("bh_process_options_t size", sizeof(bh_process_options_t) == 16u);
BH_ABI_ASSERT("bh_thread_options_t size",
              sizeof(bh_thread_options_t) ==
                  (sizeof(size_t) == 8u ? 24u : 16u));
BH_ABI_ASSERT("bh_mutex_t size", sizeof(bh_mutex_t) == 4u);
BH_ABI_ASSERT("bh_rt_mutex_t size", sizeof(bh_rt_mutex_t) == 4u);
BH_ABI_ASSERT("bh_condition_t size", sizeof(bh_condition_t) == 8u);
BH_ABI_ASSERT("bh_sensor_sample_t size", sizeof(bh_sensor_sample_t) == 40u);
BH_ABI_ASSERT("bh_sensor_sample_t values offset", offsetof(bh_sensor_sample_t, values) == 24u);
BH_ABI_ASSERT("bh_actuator_command_t size", sizeof(bh_actuator_command_t) == 24u);
BH_ABI_ASSERT("bh_actuator_command_t request offset",
              offsetof(bh_actuator_command_t, request_id) == 8u);
BH_ABI_ASSERT("bharat_hmem_desc_v1_t size", sizeof(bharat_hmem_desc_v1_t) == 80u);
BH_ABI_ASSERT("bharat_hmem_info_v1_t size", sizeof(bharat_hmem_info_v1_t) == 80u);
BH_ABI_ASSERT("bh_hmem_create_args_t size", sizeof(bh_hmem_create_args_t) == 112u);
BH_ABI_ASSERT("bh_hmem_query_args_t size", sizeof(bh_hmem_query_args_t) == 96u);
BH_ABI_ASSERT("bh_hmem_map_cpu_args_t size", sizeof(bh_hmem_map_cpu_args_t) == 32u);
BH_ABI_ASSERT("bh_hmem_unmap_cpu_args_t size", sizeof(bh_hmem_unmap_cpu_args_t) == 16u);
BH_ABI_ASSERT("bh_hmem_sync_args_t size", sizeof(bh_hmem_sync_args_t) == 32u);
BH_ABI_ASSERT("bh_tensor_t size", sizeof(bh_tensor_t) == 168u);
BH_ABI_ASSERT("bh_tensor_desc_t size", sizeof(bh_tensor_desc_t) == 152u);
BH_ABI_ASSERT("bh_tensor_view_desc_t size", sizeof(bh_tensor_view_desc_t) == 144u);
BH_ABI_ASSERT("BH_SDK_ABI_VERSION", BH_SDK_ABI_VERSION == 1u);
