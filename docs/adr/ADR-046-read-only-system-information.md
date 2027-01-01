---
title: Read-Only System Information for the GUI
status: Accepted
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - adr
see_also:
  - ADR-036-bootstrap-service-readiness.md
  - ADR-045-taskbar-programs-and-gui-levels.md
date: 2026-12-26
---
# Context

The shell wrote "Not available" for processor, memory, devices and the steps of the boot, because no service reported
them. A system monitor and a terminal need the same values. The kernel knows them, but a program that draws a GUI must
not get a right in the kernel only to show a number.

# Decision

1. **The kernel answers three questions on the bootstrap capability**, which `init` and the process manager have:
   `BH_BOOTSTRAP_OP_QUERY_SYSTEM` (memory, processors, and of one of them the busy ticks and which
   priorities it runs),
   `BH_BOOTSTRAP_OP_QUERY_DEVICE` (one device of the PCI list, only in builds with a GUI) and
   `BH_BOOTSTRAP_OP_QUERY_BOOT_EVENT` (one step of the boot). They read counters that exist, take a number, and copy a
   fixed-width struct. No system call was added.
2. **The process manager gives the values to other programs**, as the service `system_info` with an endpoint of its own.
   It adds its list of programs with the memory of each. This endpoint cannot start or end a program. The service is a
   part of builds with GUI level `single` or `windows` only.
3. **Nobody waits.** A client sends the right to an endpoint of its own along with a question, and the answer comes there.
   The process manager sends it with timeout 0, so a client that does not read cannot stop it. It looks at this endpoint
   once in each round of its loop, and for one second after a question the rounds are 2 ticks long.
4. **A library asks for the programs.** `core/lib/system_info` asks one thing after the other, about once a second for
   everything that changes, and keeps the last complete answer. `bharat_lvgl_system_info_start()` runs it as an LVGL timer.
5. **The load is a difference.** The kernel counts the ticks at which a processor did not idle. The library divides
   what was added since the last answer by the time and the processors.
6. **The system monitor and the terminal are programs like Notes.** They have no right to change anything. The terminal
   uses the parser, the rights check and the commands of `core/services/system/shell` with its own source of values.
   A command that needs a service that does not exist yet says so.

# Security

- The service only reads. Requests have a fixed size and a version, and a wrong one gets no answer or an error.
- Every program that may ask the name service can see the names of the programs and their memory. On a device
  with a GUI these are not secret today. If a pack needs to hide them, the name service is the place for that check.
- The terminal runs without special rights: `reboot` and `diag` are refused, and three refused commands lock it.

# Consequences

- The shell shows real values for processor, memory, devices, features, profile, version and the steps of the boot.
- Headless images do not change, but for two counters and the three questions in the kernel.
- The gate `qemu_gui_smoke.py --input` opens the monitor, checks its values, and types three commands in the terminal.

# Limits

- The load comes from ticks. Work that is shorter than a tick can be missed, and there is no load for each program.
- The list has no `init` and no name service, because `init` started them and not the process manager.
- Devices are what the kernel found on PCI. The state is "Found": nobody reports yet if a driver uses a device.
- The boot steps are those of the kernel. `init` and the services do not record theirs there.
- A client keeps up to 32 programs, 16 devices and 16 boot steps.
- The terminal is not a console: it has no files and cannot start programs.

# Alternatives

- **A new system call.** Rejected: every program could then ask the kernel, and the ABI would grow.
- **`telemetrymgr` or `devmgr` answers.** Later: they do not run on these targets yet. The service has a name of its
  own, so it can move there without a change in the clients.
- **The process manager answers on its endpoint.** Rejected: the shell would then hold a right to start programs.
