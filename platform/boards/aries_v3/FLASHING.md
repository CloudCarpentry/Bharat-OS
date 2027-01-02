# Flashing & Physical-Board Execution Guide: C-DAC ARIES v3.0 (THEJAS32)

> **Physical Hardware Status**: `NOT_RUN` — All current evidence is from Renode virtual-time simulation and host unit tests.

## 1. Boot & Memory Constraints
- **Processor**: C-DAC VEGA THEJAS32 (`ET1031`, RV32IM + Zicsr, 100 MHz, Machine-mode).
- **Physical SRAM**: `0x00200000 .. 0x00240000` (256 KiB total; top 6 KiB `0x0023E800..0x00240000` reserved by BootROM; usable SRAM = 250 KiB).
- **SPI Flash**: 2 MiB external SPI NOR on `SPI0` (non-XIP; BootROM copies binary into SRAM).

## 2. Build Firmware Binary
```bash
python3 tools/build.py build --target-yaml delivery/targets/boards/riscv32_aries_v3_micro.yaml
# Or for APP_009 benchmark:
python3 tools/build.py build --target-yaml delivery/targets/boards/riscv32_aries_v3_rt_bench.yaml
```
Convert ELF to raw binary if not already packaged:
```bash
llvm-objcopy -O binary build/riscv32-qemu-mmu-lite-headless/kernel/kernel.elf kernel.bin
```

## 3. UART & Flashing Procedure
1. Connect ARIES v3.0 via USB-UART (`115200 baud, 8N1, no flow control`).
2. Open serial console on `/dev/ttyUSB0`:
   ```bash
   picocom -b 115200 /dev/ttyUSB0
   ```
3. Flash `kernel.bin` using `vegadude` (or C-DAC VEGA XMODEM BootROM loader):
   ```bash
   vegadude --port /dev/ttyUSB0 --baud 115200 --write kernel.bin
   ```
4. Press the board **RESET** button.

## 4. Expected Logs & Validation
- **Boot & Timer Validation (`APP_001`)**:
  - `BOOT: kernel_main reached (Bharat-OS Native RT / ARIES v3.0)`
  - `[APP-001] hw_ms=250 timer250=1 timer100=2` ... `hw_timer_irqs>=1000`
  - `SCENARIO_COMPLETE: PASS`
- **Benchmark Validation (`APP_009`)**:
  - `[APP-009] EXECUTION_DOMAIN=PHYSICAL_HARDWARE` (when built with silicon flag) or verify `timer_irqs=500`, `deadline_misses=0`, and percentile latencies.
