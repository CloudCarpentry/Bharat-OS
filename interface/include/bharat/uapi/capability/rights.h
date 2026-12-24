#ifndef BHARAT_UAPI_CAPABILITY_RIGHTS_H
#define BHARAT_UAPI_CAPABILITY_RIGHTS_H

#include <stdint.h>

/**
 * Bharat-OS Standard Capability Rights.
 * These are generic rights that can be applied to various kernel objects.
 * Defined as stable public bitmasks.
 */

#define BH_CAP_RIGHT_READ                 (1ULL << 31)
#define BH_CAP_RIGHT_WRITE                (1ULL << 32)
#define BH_CAP_RIGHT_EXECUTE              (1ULL << 33)
#define BH_CAP_RIGHT_CREATE               (1ULL << 3)
#define BH_CAP_RIGHT_DESTROY              (1ULL << 4)
#define BH_CAP_RIGHT_MAP                  (1ULL << 5)
#define BH_CAP_RIGHT_UNMAP                (1ULL << 6)
#define BH_CAP_RIGHT_SEND                 (1ULL << 7)
#define BH_CAP_RIGHT_RECEIVE              (1ULL << 8)
#define BH_CAP_RIGHT_DELEGATE             (1ULL << 7)
#define BH_CAP_RIGHT_CONTROL              (1ULL << 10)
#define BH_CAP_RIGHT_QUERY                (1ULL << 20)

/*
 * Semantic rights: same names and bits as CAP_RIGHT_BIT_* in the kernel's
 * capability.h. cap_policy.c asserts every pair at build time.
 *
 * CREATE, DESTROY, MAP, UNMAP, SEND, RECEIVE and CONTROL above have no kernel
 * counterpart, and their bits mean something else there (SEND is DELEGATE).
 * Do not use them for kernel objects.
 */
#define BH_CAP_RIGHT_ENDPOINT_SEND        (1ULL << 0)
#define BH_CAP_RIGHT_ENDPOINT_RECEIVE     (1ULL << 1)
#define BH_CAP_RIGHT_MEMORY_MAP           (1ULL << 2)
#define BH_CAP_RIGHT_MEMORY_UNMAP         (1ULL << 3)
#define BH_CAP_RIGHT_SCHEDULE             (1ULL << 6)
#define BH_CAP_RIGHT_CRYPT_USE            (1ULL << 8)
#define BH_CAP_RIGHT_FAULT_DOMAIN_MANAGE  (1ULL << 35)
#define BH_CAP_RIGHT_PROCESS_MANAGE       (1ULL << 36)
#define BH_CAP_RIGHT_RESOURCE_ALLOC       (1ULL << 37)

#define BH_CAP_RIGHT_HMEM_CREATE          (1ULL << 38)
#define BH_CAP_RIGHT_HMEM_MAP_CPU         (1ULL << 39)
#define BH_CAP_RIGHT_HMEM_MAP_DEVICE      (1ULL << 40)
#define BH_CAP_RIGHT_HMEM_PIN             (1ULL << 41)
#define BH_CAP_RIGHT_HMEM_SHARE           (1ULL << 42)
#define BH_CAP_RIGHT_HMEM_MIGRATE         (1ULL << 43)
#define BH_CAP_RIGHT_HMEM_QUERY           (1ULL << 44)
#define BH_CAP_RIGHT_HMEM_DESTROY         (1ULL << 45)

#endif /* BHARAT_UAPI_CAPABILITY_RIGHTS_H */
