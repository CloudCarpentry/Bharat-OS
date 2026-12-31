#include <bharat/hmem.h>
#include <bharat/os.h>
#include <stdint.h>

/* HMEM example using the SDK public API. It has no hosted libc dependency so it
 * builds unchanged for both the HOST and NATIVE SDK backends. */
int main(void) {
    bharat_hmem_desc_v1_t desc = {
        .version = BH_HMEM_DESC_VERSION_1,
        .struct_size = sizeof(desc),
        .size = 64u,
        .alignment = 16u,
        .usage_flags = BH_HMEM_USAGE_CPU_READ | BH_HMEM_USAGE_CPU_WRITE,
        .property_flags = BH_HMEM_PROP_ZERO_ON_ALLOC,
        .preferred_domain = BH_HMEM_DOMAIN_SYSTEM,
    };
    bharat_hmem_handle_t handle = 0u;
    void *mapped = NULL;
    if (bh_hmem_create(&desc, &handle) != BH_OK)
        return 1;
    if (bh_hmem_map_cpu(handle, BH_HMEM_ACCESS_READ | BH_HMEM_ACCESS_WRITE, &mapped) != BH_OK)
        return 2;
    for (size_t i = 0u; i < 64u; ++i) {
        if (((const unsigned char *)mapped)[i] != 0u)
            return 3;
    }
    for (size_t i = 0u; i < 64u; ++i)
        ((volatile unsigned char *)mapped)[i] = 0x5au;
    if (bh_hmem_sync_for_device(handle, 0u, 64u) != BH_OK)
        return 4;
    if (bh_hmem_unmap_cpu(handle) != BH_OK)
        return 5;
    return bh_hmem_destroy(handle) == BH_OK ? 0 : 6;
}
