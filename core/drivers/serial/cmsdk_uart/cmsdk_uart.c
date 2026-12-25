#include "cmsdk_uart.h"

#include <stddef.h>
#include <stdint.h>

/* Arm CMSDK APB UART */
#define UART_DATA    0x00U
#define UART_STATE   0x04U
#define UART_CTRL    0x08U
#define UART_BAUDDIV 0x10U

#define STATE_TX_FULL (1U << 0)
#define CTRL_TX_ON    (1U << 0)
#define BAUDDIV_MIN   16U
#define TX_POLLS      100000U

static volatile uint32_t *uart_reg(const uart_device_t *dev, uint32_t offset) {
    return (volatile uint32_t *)(uintptr_t)(dev->base + offset);
}

static bool cmsdk_init(uart_device_t *dev) {
    if (!dev || !dev->base || dev->baud_rate == 0U) return false;
    uint32_t divider = dev->input_clock_hz / dev->baud_rate;
    *uart_reg(dev, UART_BAUDDIV) = divider < BAUDDIV_MIN ? BAUDDIV_MIN : divider;
    *uart_reg(dev, UART_CTRL) = CTRL_TX_ON;
    return true;
}

static bool cmsdk_tx_ready(uart_device_t *dev) {
    return !dev || !dev->base || (*uart_reg(dev, UART_STATE) & STATE_TX_FULL) == 0U;
}

static void cmsdk_flush(uart_device_t *dev) {
    for (uint32_t i = 0; i < TX_POLLS && !cmsdk_tx_ready(dev); ++i) {
    }
}

/* The transmit buffer holds one character, and a second one would replace it. */
static void cmsdk_putc(uart_device_t *dev, char c) {
    if (!dev || !dev->base) return;
    cmsdk_flush(dev);
    *uart_reg(dev, UART_DATA) = (uint8_t)c;
}

static size_t cmsdk_write(uart_device_t *dev, const char *data, size_t len) {
    if (!dev || !dev->base || !data) return 0;
    for (size_t i = 0; i < len; i++) {
        if (data[i] == '\n') cmsdk_putc(dev, '\r');
        cmsdk_putc(dev, data[i]);
    }
    return len;
}

static console_caps_t cmsdk_query_caps(uart_device_t *dev) {
    (void)dev;
    return CON_CAP_WRITE_POLL | CON_CAP_PANIC_SAFE;
}

const uart_driver_ops_t uart_cmsdk_ops = {
    .init = cmsdk_init,
    .tx_ready = cmsdk_tx_ready,
    .putc = cmsdk_putc,
    .write = cmsdk_write,
    .flush = cmsdk_flush,
    .query_caps = cmsdk_query_caps,
};
