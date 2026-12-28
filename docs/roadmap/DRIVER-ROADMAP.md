---
title: Bharat-OS Reusable Driver Roadmap
status: Proposed
owner: HAL & Drivers Working Group
last_updated: 2026-12-28
tags:
  - roadmap
  - drivers
  - hal
  - bsp
see_also:
  - MASTER-PLATFORM-ROADMAP.md
  - HARDWARE-BOARD-ROADMAP.md
  - CORE-SERVICES-ROADMAP.md
---

# Driver Development Roadmap

Drivers in `core/drivers/` expose **reusable hardware mechanisms**, never product-specific policy.

> **Single-Framework Rule**: Do not create separate SPI, I2C, CAN, or DMA implementations for drones, robots, and automobiles. Build one common driver framework with architecture-specific and board-specific backends bound via runtime discovery (Device Tree / ACPI / board manifest).

---

## 1. Driver Families & Priority Matrix

| Driver Family | Required Drivers & Interfaces | Priority |
|---|---|---|
| **Basic hardware** | UART, GPIO, RTC, timer, watchdog | P0 |
| **Embedded buses** | I2C, SPI, PWM, ADC, DAC | P0 |
| **Storage** | VirtIO Block, SD/MMC, eMMC, NVMe, SPI Flash | P0 |
| **Network** | VirtIO Net, Ethernet MAC, PHY, USB Ethernet | P0 |
| **Automotive** | CAN, CAN-FD, LIN, Automotive Ethernet | P1 |
| **Display** | Framebuffer, VirtIO GPU, HDMI, MIPI DSI | P1 |
| **Input** | USB HID, I2C touch, multitouch | P1 |
| **Audio** | VirtIO Sound (where supported), I2S, codecs, microphones | P1 |
| **Camera** | Virtual camera, USB UVC, MIPI CSI integration | P1 |
| **Robotics** | Encoders, motor interfaces, servo controllers, LiDAR adapters | P1 |
| **Sensors** | IMU, temperature, pressure, GNSS, proximity, current sensors | P1 |
| **Modem** | UART AT, USB, PCIe, QMI/MBIM integration | P1 |
| **Accelerators** | GPU, NPU, DSP, FPGA, and crypto hardware | P1 / P2 |
| **Data centre** | PCIe, MSI-X, SR-IOV, IOMMU, high-speed NIC | P2 |
| **Telecom** | PTP hardware clocks, SDR interfaces, RF controls, high-speed DMA | P2 |
| **TV** | HDMI, HDMI-CEC, tuner, hardware video decoder | P2 |

---

## 2. Qualification Progression for Every Driver
1. **Contract & Host Mock (`L2`)**: Unit-tested framing, bounds checks, and fault-injection behavior.
2. **Emulated Device (`L3`)**: Booted against QEMU VirtIO/platform models or Renode peripheral models.
3. **Physical Hardware (`L4`)**: Validated on a reference physical board with real DMA, IRQs, and error recovery.
