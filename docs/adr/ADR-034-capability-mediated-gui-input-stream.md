---
title: Capability-mediated GUI input stream
status: Accepted
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - adr
see_also:
  - README.md
date: 2026-08-13
---
# Context

The GUI showcase previously satisfied the LVGL input symbol with an application
stub that always returned zero events. Linking the device input manager into the
application would make the demonstration interactive, but would collapse the
driver, service, and application trust boundaries.

# Decision

`inputmgr` is the owner of the normalized, bounded input queue. GUI clients find
its version-one endpoint through nameservice and invoke a bounded drain operation.
The endpoint capability is the authority to read input; clients receive fixed-
width events by value and never receive device or queue pointers. A drain returns
at most 8 events (version 2, see [ADR-042](ADR-042-user-space-input-devices.md)). Reserved fields are zero, response length and count are checked,
and any lookup, version, transport, status, or payload error fails closed and
invalidates the cached endpoint so a restarted service can be rediscovered.

LVGL owns cursor and key state on its UI event-loop thread. It accepts only known
relative axes, absolute positions, the primary button, and supported navigation keys. Relative-axis
addition saturates before coordinates are clamped to the queried display.

# Consequences

The application cannot bypass `inputmgr` to read VirtIO queues or QEMU devices.
The QEMU visual gate may inject host input only through QMP, must observe guest
acceptance, and must prove a bounded before/after pixel change. ADR-042 describes how
the events reach `inputmgr`. There is intentionally no in-process fallback.

This contract is backend-neutral and does not change MMU, MMU-Lite, MPU, syscall,
or cross-core ownership behavior.
