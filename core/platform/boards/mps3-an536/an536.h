#ifndef BHARAT_BOARD_MPS3_AN536_H
#define BHARAT_BOARD_MPS3_AN536_H

/* Arm MPS3 board with the AN536 image: two Cortex-R52 cores (Arm DAI 0536). It has no
 * device tree and no firmware, so these facts replace a discovery. */
#define AN536_RAM_BASE   0x20000000U
#define AN536_RAM_SIZE   0x10000000U /* the part of the 3 GiB that the kernel uses */
#define AN536_UART_BASE  0xE0205000U /* the first UART that both cores can reach */
#define AN536_UART_CLOCK 50000000U
#define AN536_GICD_BASE  0xF0000000U
#define AN536_GICR_BASE  0xF0100000U
/* The loader puts the package with the user programs here. */
#define AN536_MODULE_BASE 0x28000000U

#endif
