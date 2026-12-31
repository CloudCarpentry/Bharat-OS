#include <bharat/actuator.h>
#include <bharat/capability.h>
#include <bharat/compute/tensor.h>
#include <bharat/device.h>
#include <bharat/hmem.h>
#include <bharat/ipc.h>
#include <bharat/os.h>
#include <bharat/process.h>
#include <bharat/sensor.h>
#include <bharat/thread.h>
#include <stdint.h>

int main(void) {
    bh_system_info_t info;
    if (bh_system_info(&info) != BH_OK)
        return 1;
    if (info.abi_version != BH_SDK_ABI_VERSION || info.struct_size != sizeof(info))
        return 2;

#if defined(BHARAT_SDK_BACKEND_HOST)
    bh_sensor_handle_t sensor = 0u;
    if (bh_sensor_open(BH_SENSOR_TEMPERATURE, &sensor) != BH_ERR_UNSUPPORTED)
        return 3;
    bh_actuator_handle_t actuator = 0u;
    if (bh_actuator_open(BH_ACTUATOR_MOTOR, 0u, &actuator) != BH_ERR_UNSUPPORTED)
        return 4;
    bh_endpoint_t endpoint = 0u;
    if (bh_endpoint_open("consumer", &endpoint) != BH_ERR_UNSUPPORTED)
        return 5;
    bh_cap_info_t cap_info = {.struct_size = sizeof(cap_info)};
    if (bh_cap_query(1u, &cap_info) != BH_ERR_UNSUPPORTED)
        return 6;
    if (bh_process_spawn("none", 0, 0, 0) != BH_ERR_UNSUPPORTED)
        return 7;

    bharat_hmem_desc_v1_t desc = {
        .version = BH_HMEM_DESC_VERSION_1,
        .struct_size = sizeof(desc),
        .size = 32u,
        .alignment = 8u,
        .usage_flags = BH_HMEM_USAGE_CPU_READ | BH_HMEM_USAGE_CPU_WRITE,
        .property_flags = 0u,
        .preferred_domain = BH_HMEM_DOMAIN_SYSTEM,
    };
    bharat_hmem_handle_t hmem = 0u;
    if (bh_hmem_create(&desc, &hmem) != BH_OK)
        return 8;
    if (bh_hmem_destroy(hmem) != BH_OK)
        return 9;
#elif defined(BHARAT_SDK_BACKEND_NATIVE)
    /* Native consumer is compile/link-only in this host test. Reference the
     * public entry points so every NATIVE SDK library takes part in the link. */
    uint64_t now = 0u;
    (void)bh_time_now(&now);
    (void)bh_sleep(0u);
    bh_endpoint_t endpoint = 0u;
    (void)bh_endpoint_open("consumer", &endpoint);
    bh_cap_info_t cap_info = {.struct_size = sizeof(cap_info)};
    (void)bh_cap_query(1u, &cap_info);
    bh_handle_t thread = 0u;
    (void)bh_thread_create(0, 0, 0, &thread);
    (void)bh_thread_join(thread, 0u);
    bharat_hmem_desc_v1_t desc = {
        .version = BH_HMEM_DESC_VERSION_1,
        .struct_size = sizeof(desc),
        .size = 32u,
        .alignment = 8u,
        .usage_flags = BH_HMEM_USAGE_CPU_READ | BH_HMEM_USAGE_CPU_WRITE,
        .property_flags = 0u,
        .preferred_domain = BH_HMEM_DOMAIN_SYSTEM,
    };
    bharat_hmem_handle_t hmem = 0u;
    (void)bh_hmem_create(&desc, &hmem);
    bharat_hmem_info_v1_t hmem_info;
    (void)bh_hmem_get_info(hmem, &hmem_info);
    (void)bh_hmem_destroy(hmem);
#endif

    return bh_console_write("BharatSDK consumer ok\n") == BH_OK ? 0 : 10;
}
