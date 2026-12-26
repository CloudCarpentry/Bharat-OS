#include <stdbool.h>
#include <stdint.h>

#define CPUID_1_ECX_RDRAND (1U << 30)
#define RDRAND_TRIES 10U /* Intel's advice: more failures in a row mean a broken unit */

bool arch_random_u64(uint64_t *out);

bool arch_random_u64(uint64_t *out) {
    uint32_t eax = 1U, ebx, ecx = 0U, edx;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
    if ((ecx & CPUID_1_ECX_RDRAND) == 0U) return false;
    for (uint32_t i = 0; i < RDRAND_TRIES; ++i) {
        bool valid;
        __asm__ volatile("rdrand %0" : "=r"(*out), "=@ccc"(valid));
        if (valid) return true;
    }
    return false;
}
