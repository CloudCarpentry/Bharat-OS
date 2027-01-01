#ifndef BHARAT_ARCH_RISCV64_RVV_CONTEXT_H
#define BHARAT_ARCH_RISCV64_RVV_CONTEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Standalone RVV 1.0 foundation. This is deliberately not a public ABI. */
typedef enum riscv_rvv_status {
    RISCV_RVV_OK = 0,
    RISCV_RVV_UNSUPPORTED,
    RISCV_RVV_INVALID_SIZE,
    RISCV_RVV_INVALID_ALIGNMENT,
    RISCV_RVV_OVERFLOW,
} riscv_rvv_status_t;

typedef struct riscv_rvv_context {
    uint64_t size_bytes;
    uint64_t vlenb;
    uint64_t vl;
    uint64_t vtype;
    uint64_t vstart;
    uint32_t vcsr;
    uint32_t initialized;
    uint8_t registers[];
} riscv_rvv_context_t;

_Static_assert(sizeof(riscv_rvv_context_t) == 48, "RVV context header layout");

riscv_rvv_status_t riscv_rvv_calculate_context_size(
    uint64_t vlenb,
    size_t alignment,
    size_t *out_size
);
riscv_rvv_status_t riscv_rvv_context_init(
    void *buffer,
    size_t size,
    uint64_t vlenb
);
riscv_rvv_status_t riscv_rvv_context_validate(
    const void *buffer,
    size_t size,
    uint64_t vlenb
);
void riscv_rvv_context_clear(void *buffer, size_t size);
int riscv_rvv_context_probe_vlenb(bool hardware_available, uint64_t *out_vlenb);
void riscv_rvv_context_save(riscv_rvv_context_t *context);
void riscv_rvv_context_restore(const riscv_rvv_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
