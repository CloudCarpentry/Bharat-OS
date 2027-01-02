#include <stdio.h>
#include <assert.h>
#include <string.h>
#include <stdint.h>
#include "i2c_core.h"
#include "i2c_registry.h"
#include "thejas32_i2c_adapter.h"
#include "thejas32_i2c.h"

/* Simulated register file for one THEJAS32 I2C controller. */
static uint32_t sim_cr_sr = 0; /* read returns SR, write goes to CR */
static uint32_t sim_regs[16];
static uint32_t sim_time = 0;

static uint32_t sim_read(void *ctx, uintptr_t base, uint32_t off) {
    (void)ctx; (void)base;
    if (off == THEJAS32_I2C_SR || off == THEJAS32_I2C_CR) return sim_cr_sr;
    if (off / 4 < 16) return sim_regs[off / 4];
    return 0;
}

static void sim_write(void *ctx, uintptr_t base, uint32_t off, uint32_t val) {
    (void)ctx; (void)base;
    if (off == THEJAS32_I2C_CR || off == THEJAS32_I2C_SR) {
        /* Accept write, TIP clears immediately (simulated completion) */
        sim_cr_sr = 0; /* no TIP, no RXACK */
        return;
    }
    if (off / 4 < 16) sim_regs[off / 4] = val;
}

static uint32_t sim_now(void *ctx) { (void)ctx; return sim_time; }

static thejas32_i2c_hw_ops_t sim_ops = {
    .read_reg = sim_read,
    .write_reg = sim_write,
    .now_ms = sim_now,
};

int main(void) {
    printf("Running THEJAS32 I2C adapter tests...\n");
    i2c_registry_init();

    thejas32_i2c_backend_t backend;
    memset(&backend, 0, sizeof(backend));

    /* Set up simulated device: present at addr 0x50 */
    /* Simulate: SR TIP initially 0, RXACK 0 */
    sim_regs[THEJAS32_I2C_SR / 4] = 0; /* no TIP, no RXACK */

    int ret = thejas32_i2c_backend_init(&backend, 0, "thejas_i2c0",
                                         THEJAS32_I2C0_BASE, 50000000U, 100000U,
                                         NULL, &sim_ops);
    assert(ret == 0);
    printf("backend init ok\n");

    assert(i2c_controller_is_registered(&backend.controller));
    printf("controller registered ok\n");

    /* Functionality: 7-bit only; TENBIT not advertised */
    printf("capability (7-bit only) = 0x%08x\n", (unsigned)(thejas32_i2c_functionality(&backend.controller)));

    /* 10-bit transfer rejected because controller does not implement ten-bit */
    i2c_msg_t m10 = { .addr = 0x0100, .flags = I2C_M_TEN, .len = 1, .buf = (uint8_t*)"x" };
    assert(i2c_transfer(&backend.controller, &m10, 1) != 0);
    printf("10-bit rejected ok\n");

    /* Master send through device */
    i2c_device_t *dev = i2c_device_create(&backend.controller, 0x50, "dev");
    assert(dev != NULL);
    char buf[] = "hi";
    assert(i2c_master_send(dev, buf, 2) == 0);
    printf("master send ok\n");

    /* Master recv */
    char rbuf[2];
    assert(i2c_master_recv(dev, rbuf, 2) == 0);
    printf("master recv ok\n");

    /* Cleanup */
    i2c_device_destroy(dev);
    thejas32_i2c_backend_deinit(&backend);
    assert(!i2c_controller_is_registered(&backend.controller));
    printf("cleanup ok\n");

    printf("All THEJAS32 I2C adapter tests passed!\n");
    return 0;
}