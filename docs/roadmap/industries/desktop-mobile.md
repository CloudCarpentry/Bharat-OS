---
title: Desktop, Mobile & AI Workstation Roadmap
status: Proposed
owner: GUI & Experience Working Group
last_updated: 2026-12-28
tags:
  - roadmap
  - desktop
  - mobile
  - gui
  - ai-desktop
see_also:
  - ../MASTER-PLATFORM-ROADMAP.md
  - ../CORE-SERVICES-ROADMAP.md
  - android.md
---

# Native Desktop GUI, Mobile GUI & AI Desktop Roadmap

Bharat-OS already has a functioning native GUI baseline in QEMU (desktop shell, terminal, monitor, notes, uptime, and pictures apps). Do not build separate GUI engines per form factor — develop **one shared graphics & compositor infrastructure** with tailored desktop, mobile, and embedded HMI shells on top.

---

## 1. Development Work Packages

| Work Package | Scope |
|---|---|
| `BH-GUI-001` | Window lifecycle, resizing, minimization, focus, and z-order |
| `BH-GUI-002` | Double buffering, damage tracking, and composition |
| `BH-GUI-003` | Fonts, Unicode, Indian-language rendering, and accessibility |
| `BH-GUI-004` | Clipboard, drag and drop, and input methods |
| `BH-GUI-005` | Persistent filesystem-backed file manager |
| `BH-GUI-006` | Application launcher and permission management |
| `BH-GUI-007` | Audio playback, notification, and multimedia services |
| `BH-GUI-008` | Hardware-accelerated rendering using optional GPU backends |
| `BH-GUI-009` | External monitors, resolution settings, and display scaling |
| `BH-GUI-010` | Mobile touch gestures, keyboard, lock screen, and app switching |
| `BH-GUI-011` | Embedded touchscreen and appliance HMI toolkit |
| `BH-GUI-012` | Native AI desktop assistant and semantic application search |

---

## 2. AI-Era Desktop Differentiator

The native AI assistant (`BH-GUI-012`) must run as an **isolated userland service/application** — never as privileged kernel code — interacting with authorized system services via capability grants:
- Semantic local document search and natural-language app launching.
- System diagnostics explanation and recovery suggestions.
- Live CPU, memory, power, and network observability.
- Approved workflow automation and local LLM execution when hardware allows.
- Explicit user capability prompts before accessing files, camera, microphone, or network.

---

## 3. Proposed Capability Packs
`desktop/native`, `desktop/ai_workstation`, `mobile/native`, `display/kiosk`, `display/industrial_hmi`, `display/digital_signage`.
