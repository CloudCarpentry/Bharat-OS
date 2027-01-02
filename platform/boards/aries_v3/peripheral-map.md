# THEJAS32 / ARIES v3.0 Memory & Peripheral Map

## Memory Map

| Region | Start | End (Exclusive) | Size | Attributes | Notes |
|---|---|---|---|---|---|
| Usable SRAM | `0x00200000` | `0x0023E800` | 250 KiB | `rwx` | Code, `.rodata`, `.data`, `.bss`, heap, stacks |
| BootROM Reserved | `0x0023E800` | `0x00240000` | 6 KiB | `reserved` | Owned by BootROM; excluded from all allocations |
| External SPI Flash | N/A (SPI0) | N/A | 2 MiB | non-XIP | Accessed via `SPI0` (`0x10000600`) |

## MMIO Peripherals

| Peripheral | Base Address | Size | Description |
|---|---|---|---|
| `uart0` | `0x10000100` | `0x100` | Primary console UART (115200 8N1) |
| `uart1` | `0x10000200` | `0x100` | Auxiliary UART1 |
| `uart2` | `0x10000300` | `0x100` | Auxiliary UART2 |
| `spi0` | `0x10000600` | `0x100` | SPI0 (External 2 MiB SPI NOR Flash) |
| `spi1` | `0x10000700` | `0x100` | SPI1 (Expansion / External Display) |
| `i2c0` | `0x10000800` | `0x100` | I2C0 |
| `i2c1` | `0x10000900` | `0x100` | I2C1 |
| `timer0` | `0x10000A00` | `0x100` | Hardware Timer block (Timer 0/1/2) |
| `gpio0` | `0x10080000` | `0x40000` | GPIO0 (Pins 0..15, address-masked data) |
| `gpio1` | `0x10180000` | `0x40000` | GPIO1 (Pins 16..31, address-masked data) |
| `pwm` | `0x10400000` | `0x1000` | 8-channel PWM Controller |
| `plic` | `0x20010000` | `0x10000` | Platform-Level Interrupt Controller |
