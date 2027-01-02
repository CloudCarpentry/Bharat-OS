#include <bharat/uapi/ipc/contract.h>
#include <bharat/uapi/ipc/status.h>
#include <bharat/uapi/namesvc/contract.h>
#include <ipc_dispatch.h>
#include <registry.h>
#include <service_manifest.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../mock_same_object.h"

long bh_syscall(long nr, long a1, long a2, long a3, long a4, long a5, long a6) {
    (void)nr; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return mock_invoke((const void *)(uintptr_t)a1);
}

void test_namesvc_registry() {
    namesvc_registry_init();
    for (uint32_t i = 10U; i <= 12U; ++i) mock_cap(i, i, BH_CAP_RIGHT_ENDPOINT_SEND);

    // Register
    int result = namesvc_registry_add("com.bharat.net", 0, 1, 0, 10, 1);
    assert(result == NAMESVC_STATUS_OK);

    // Duplicate incompatible registration (same exact version)
    result = namesvc_registry_add("com.bharat.net", 0, 1, 0, 11, 1);
    assert(result == NAMESVC_STATUS_ERR_EXISTS);

    // Register newer version
    result = namesvc_registry_add("com.bharat.net", 0, 2, 0, 12, 1);
    assert(result == NAMESVC_STATUS_OK);

    bharat_cap_handle_t endpoint;
    uint32_t version;
    uint32_t flags;

    // Lookup exact version 1
    result = namesvc_registry_lookup("com.bharat.net", 1, true, &endpoint, NULL, &version, &flags);
    assert(result == NAMESVC_STATUS_OK);
    assert(endpoint == 10);

    // Lookup compatible version (should get highest >= 1)
    result = namesvc_registry_lookup("com.bharat.net", 1, false, &endpoint, NULL, &version, &flags);
    assert(result == NAMESVC_STATUS_OK);
    assert(endpoint == 12); // Got v2

    // Remove version 1
    result = namesvc_registry_remove("com.bharat.net", 10, 1);
    assert(result == NAMESVC_STATUS_OK);

    // Exact lookup v1 should now fail
    result = namesvc_registry_lookup("com.bharat.net", 1, true, &endpoint, NULL, &version, &flags);
    assert(result == NAMESVC_STATUS_ERR_NOTFOUND);

    printf("test_namesvc_registry passed\n");
}

void test_namesvc_manifest() {
    assert(strcmp(namesvc_service_manifest.service_name, "namesvc") == 0);
    assert(namesvc_service_manifest.interface_version == 1);
    assert(namesvc_service_manifest.operation_count > 0);
    printf("test_namesvc_manifest passed\n");
}

int main() {
    test_namesvc_registry();
    test_namesvc_manifest();
    return 0;
}
