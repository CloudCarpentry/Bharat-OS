# C-DAC ARIES v3.0 (THEJAS32 / VEGA ET1031)

## Hardware Overview

- **Board**: C-DAC ARIES v3.0
- **SoC**: THEJAS32 (130 nm ASIC)
- **CPU**: VEGA ET1031 (Single-core, 3-stage in-order, RV32IM, 100 MHz, Machine-mode only)
- **Physical SRAM**: 256 KiB (`0x00200000` – `0x00240000`)
- **Usable Application SRAM**: 250 KiB (`0x00200000` – `0x0023E800`)
- **BootROM Reserved SRAM**: 6 KiB (`0x0023E800` – `0x00240000`)
- **External Storage**: 2 MiB SPI NOR Flash on `SPI0` (non-memory-mapped, non-XIP)
- **Peripherals**: 3x UART, 32x GPIO, 8x PWM, 3x Timers, 2x SPI, 2x I2C, PLIC

## Architectural Constraints in Bharat-OS

1. **RV32IM ISA (`-march=rv32im_zicsr -mabi=ilp32 -mcmodel=medany`)**: No `A` (atomics), `C` (compressed), or `F`/`D` (floating-point) extensions.
2. **Machine-Mode Trusted RT (`protection.model: NONE`)**: No U-mode, Sv32 MMU, or hardware PMP isolation is assumed.
3. **SRAM-Resident Boot**: BootROM copies up to 250 KiB from external SPI flash (or via UART XMODEM when `BOOT SEL` is open) into SRAM starting at `0x00200000`.

## Validation

```bash
./nirmaan board validate aries_v3
python3 tools/board/linker_generator.py --board aries_v3 -o build/aries_v3/linker.ld
```
