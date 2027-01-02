# Renode Simulation for C-DAC ARIES v3.0 / THEJAS32

## Model Scope & Limitations

- **Modeled**: RV32IM single CPU (`cpuType: "rv32im"`), 250 KiB usable SRAM (`0x00200000..0x0023E800`), 6 KiB BootROM reservation (`0x0023E800..0x00240000`), `uart0`/`uart1`/`uart2` (16550-compatible, 32-bit wide registers), `plic` (`0x20010000`, 64 sources), `gpio1` LEDs.
- **Unimplemented / BLOCKED in Renode**: `spi0`/`spi1`, `i2c0`/`i2c1`, `pwm`, and external 2 MiB SPI NOR flash are not modeled in upstream Renode for THEJAS32; applications exercising those peripherals in Renode must rely on host unit tests or fault-injection paths until custom C#/.py Renode peripheral models are added.

## Fault Injection Scenarios

The host test suite (`quality/tests/aries_v3/`) and application workloads cover:
1. Missing I2C sensor (`I2C_SENSOR_UNAVAILABLE` NACK/timeout reporting in `APP-002`).
2. Bounded queue / UART exhaustion (`BH_RT_ERR_FULL` + `dropped` counter in `bh_rt_mqueue_send`).
3. Invalid / corrupt peripheral data (CRC & magic mismatch recovery in `APP-007` and `APP-008`).
4. Memory allocation failure (`BH_RT_ERR_NOMEM` on task/timer pool exhaustion).
5. Timer and task watchdog monitoring failures (`missed_deadlines` increment on heartbeat timeout).
