.text
.option arch, +v
.align 4

.global riscv_rvv_context_probe_vlenb
.type riscv_rvv_context_probe_vlenb, @function
# int riscv_rvv_context_probe_vlenb(bool hardware_available, uint64_t *out)
riscv_rvv_context_probe_vlenb:
    beqz a0, 1f
    beqz a1, 2f
    csrr t0, vlenb
    li t1, 16
    bltu t0, t1, 2f
    sd t0, 0(a1)
    li a0, 0
    ret
1:
2:
    li a0, -1
    ret

.global riscv_rvv_context_save
.type riscv_rvv_context_save, @function
# void riscv_rvv_context_save(riscv_rvv_context_t *context)
riscv_rvv_context_save:
    ld t6, 8(a0)
    csrr t0, vl
    sd t0, 16(a0)
    csrr t0, vtype
    sd t0, 24(a0)
    csrr t0, vstart
    sd t0, 32(a0)
    csrr t0, vcsr
    sw t0, 40(a0)

    addi t5, a0, 48
    vs1r.v v0, (t5)
    add t5, t5, t6
    vs1r.v v1, (t5)
    add t5, t5, t6
    vs1r.v v2, (t5)
    add t5, t5, t6
    vs1r.v v3, (t5)
    add t5, t5, t6
    vs1r.v v4, (t5)
    add t5, t5, t6
    vs1r.v v5, (t5)
    add t5, t5, t6
    vs1r.v v6, (t5)
    add t5, t5, t6
    vs1r.v v7, (t5)
    add t5, t5, t6
    vs1r.v v8, (t5)
    add t5, t5, t6
    vs1r.v v9, (t5)
    add t5, t5, t6
    vs1r.v v10, (t5)
    add t5, t5, t6
    vs1r.v v11, (t5)
    add t5, t5, t6
    vs1r.v v12, (t5)
    add t5, t5, t6
    vs1r.v v13, (t5)
    add t5, t5, t6
    vs1r.v v14, (t5)
    add t5, t5, t6
    vs1r.v v15, (t5)
    add t5, t5, t6
    vs1r.v v16, (t5)
    add t5, t5, t6
    vs1r.v v17, (t5)
    add t5, t5, t6
    vs1r.v v18, (t5)
    add t5, t5, t6
    vs1r.v v19, (t5)
    add t5, t5, t6
    vs1r.v v20, (t5)
    add t5, t5, t6
    vs1r.v v21, (t5)
    add t5, t5, t6
    vs1r.v v22, (t5)
    add t5, t5, t6
    vs1r.v v23, (t5)
    add t5, t5, t6
    vs1r.v v24, (t5)
    add t5, t5, t6
    vs1r.v v25, (t5)
    add t5, t5, t6
    vs1r.v v26, (t5)
    add t5, t5, t6
    vs1r.v v27, (t5)
    add t5, t5, t6
    vs1r.v v28, (t5)
    add t5, t5, t6
    vs1r.v v29, (t5)
    add t5, t5, t6
    vs1r.v v30, (t5)
    add t5, t5, t6
    vs1r.v v31, (t5)
    ret

.global riscv_rvv_context_restore
.type riscv_rvv_context_restore, @function
# void riscv_rvv_context_restore(const riscv_rvv_context_t *context)
riscv_rvv_context_restore:
    ld t6, 8(a0)
    ld t1, 16(a0)
    ld t2, 24(a0)
    vsetvl zero, t1, t2
    ld t0, 32(a0)
    csrw vstart, t0
    lw t0, 40(a0)
    csrw vcsr, t0

    addi t5, a0, 48
    vl1re8.v v0, (t5)
    add t5, t5, t6
    vl1re8.v v1, (t5)
    add t5, t5, t6
    vl1re8.v v2, (t5)
    add t5, t5, t6
    vl1re8.v v3, (t5)
    add t5, t5, t6
    vl1re8.v v4, (t5)
    add t5, t5, t6
    vl1re8.v v5, (t5)
    add t5, t5, t6
    vl1re8.v v6, (t5)
    add t5, t5, t6
    vl1re8.v v7, (t5)
    add t5, t5, t6
    vl1re8.v v8, (t5)
    add t5, t5, t6
    vl1re8.v v9, (t5)
    add t5, t5, t6
    vl1re8.v v10, (t5)
    add t5, t5, t6
    vl1re8.v v11, (t5)
    add t5, t5, t6
    vl1re8.v v12, (t5)
    add t5, t5, t6
    vl1re8.v v13, (t5)
    add t5, t5, t6
    vl1re8.v v14, (t5)
    add t5, t5, t6
    vl1re8.v v15, (t5)
    add t5, t5, t6
    vl1re8.v v16, (t5)
    add t5, t5, t6
    vl1re8.v v17, (t5)
    add t5, t5, t6
    vl1re8.v v18, (t5)
    add t5, t5, t6
    vl1re8.v v19, (t5)
    add t5, t5, t6
    vl1re8.v v20, (t5)
    add t5, t5, t6
    vl1re8.v v21, (t5)
    add t5, t5, t6
    vl1re8.v v22, (t5)
    add t5, t5, t6
    vl1re8.v v23, (t5)
    add t5, t5, t6
    vl1re8.v v24, (t5)
    add t5, t5, t6
    vl1re8.v v25, (t5)
    add t5, t5, t6
    vl1re8.v v26, (t5)
    add t5, t5, t6
    vl1re8.v v27, (t5)
    add t5, t5, t6
    vl1re8.v v28, (t5)
    add t5, t5, t6
    vl1re8.v v29, (t5)
    add t5, t5, t6
    vl1re8.v v30, (t5)
    add t5, t5, t6
    vl1re8.v v31, (t5)
    ret
