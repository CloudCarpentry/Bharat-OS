# Flashing Bharat-OS onto C-DAC ARIES v3.0 (THEJAS32)

## Prerequisites

- Build `kernel.elf` and package `kernel.bin` using `tools/board/package_aries.py` (max 250 KiB).
- Connect the ARIES v3.0 USB-C port (`UART0`, 115200 8N1) to your host.

## Option A — Persistent SPI Flash Boot (`BOOT SEL` Shorted)

1. Short the `BOOT SEL` jumper on the ARIES v3.0 board.
2. Flash `kernel.bin` using the official C-DAC VEGA SDK flasher:
   ```bash
   vega_flasher /dev/ttyUSB0 kernel.bin
   ```
3. Reset the board. The THEJAS32 BootROM copies `kernel.bin` from `SPI0` external 2 MiB flash into SRAM at `0x00200000` and jumps to `_start`.

## Option B — RAM Boot via UART0 XMODEM (`BOOT SEL` Open)

1. Leave the `BOOT SEL` jumper open.
2. Open a serial terminal at `115200 8N1` on `/dev/ttyUSB0` and reset the board.
3. When the BootROM prompts for XMODEM transfer, send `kernel.bin`:
   ```bash
   sx -kb kernel.bin < /dev/ttyUSB0 > /dev/ttyUSB0
   ```
   (or use `vega_xmodem` from the VEGA SDK).
4. Observe `BOOT: kernel_main reached (Bharat-OS Native RT / ARIES v3.0)` on `UART0`.
