# BH-DESKTOP-001A — Native Bharat Desktop V1 qualification

**Base:** `developer` at `c4ce0eefd5efc2f85fb97add2389fe842227aac8`; **Status:** QEMU-interactive desktop demonstrated on all three requested architectures; not production-ready.

## Outcome

The existing LVGL shell, display broker, input service, and native applications booted and passed the
full QEMU GUI input scenario on x86_64, ARM64, and RISC-V 64. The shell already provides Anku
branding, theme selection, a taskbar/program menu, real system information, and an uptime display.
The only functional shell change here removes the Home-screen `Files` tile: it looked enabled but
had no native application behind it.

The guest-reported `Up HH:MM:SS` is based on the supported monotonic clock. `BH_CLOCK_REALTIME` is
currently rejected by the kernel time syscall, so the desktop does not claim to show local wall time.
No host-rendered simulator image is counted as guest evidence.

## Architecture evidence

| Target | Four CPUs | Userspace and display | Keyboard/pointer | Native app scenario | Result |
|---|---|---|---|---|---|
| x86_64 | `SMP_ONLINE_MASK=0xF` | display-ready, first frame, Home visible | keyboard and pointer ready; key and click changed scanout | launcher, Notes text, real Monitor values, Terminal commands, window lifecycle | PASS |
| ARM64 | `SMP_ONLINE_MASK=0xF` | display-ready, first frame, Home visible | keyboard and pointer ready; key and click changed scanout | launcher, Notes text, real Monitor values, Terminal commands, window lifecycle | PASS |
| RISC-V 64 | `SMP_ONLINE_MASK=0xF` | display-ready, first frame, Home visible | keyboard and pointer ready; key and click changed scanout | launcher, Notes text, real Monitor values, Terminal commands, window lifecycle | PASS |

Each run used `tools/test/qemu_gui_smoke.py --input` against the canonical full-GUI target. The
scenario also exercises light theme, movement, focus/z-order, minimize/restore, close, Pictures
gestures, and terminal diagnostic commands. It deliberately faults the Uptime test application to
verify that the broker removes its window and that the app can be started again; this is an expected
user-process fault, not a kernel exception. The smoke command exits successfully on all targets.

Full QMP `screendump` PPM captures, interaction-state screenshots, and QEMU logs are retained
locally under:

```text
build/artifacts/BH-DESKTOP-001A/baseline/{x86_64,arm64,riscv64}/
build/artifacts/BH-DESKTOP-001A/final/{x86_64,arm64,riscv64}/
```

The compact, tracked evidence below includes the baseline/final Home scanout and matching serial
log for each architecture. PNGs are lossless conversions of the actual QMP PPM scanouts; each
target is 1024x768. The full interaction captures remain in the local artifact directory above.

| Architecture | Baseline screenshot | Baseline serial log | Final screenshot | Final serial log |
|---|---|---|---|---|
| x86_64 | [home.png](artifacts/BH-DESKTOP-001A/baseline/x86_64/home.png) | [serial.log](artifacts/BH-DESKTOP-001A/baseline/x86_64/serial.log) | [home.png](artifacts/BH-DESKTOP-001A/final/x86_64/home.png) | [serial.log](artifacts/BH-DESKTOP-001A/final/x86_64/serial.log) |
| ARM64 | [home.png](artifacts/BH-DESKTOP-001A/baseline/arm64/home.png) | [serial.log](artifacts/BH-DESKTOP-001A/baseline/arm64/serial.log) | [home.png](artifacts/BH-DESKTOP-001A/final/arm64/home.png) | [serial.log](artifacts/BH-DESKTOP-001A/final/arm64/serial.log) |
| RISC-V 64 | [home.png](artifacts/BH-DESKTOP-001A/baseline/riscv64/home.png) | [serial.log](artifacts/BH-DESKTOP-001A/baseline/riscv64/serial.log) | [home.png](artifacts/BH-DESKTOP-001A/final/riscv64/home.png) | [serial.log](artifacts/BH-DESKTOP-001A/final/riscv64/serial.log) |

## Performance observations

The display adapter reports `first-frame-presented ms` from creation of that LVGL display context
until its first successful flush. It is **not** cold-boot-to-desktop time. The Monitor values below
come from the real `bh_system_info_view()` path during the interactive run; they are a single sample,
not a controlled idle benchmark.

| Architecture | Shell first present, baseline -> final (ms) | Monitor CPU load, baseline -> final | System memory used, baseline -> final (KiB) | `gui_showcase` image, baseline -> final (bytes) |
|---|---:|---:|---:|---:|
| x86_64 | 155 -> 130 | 0% -> 1% | 39,808 -> 39,804 | 1,000,392 -> 996,616 |
| ARM64 | 183 -> 198 | 0% -> 1% | 39,228 -> 39,220 | 1,014,976 -> 1,011,040 |
| RISC-V 64 | 223 -> 180 | 0% -> 2% | 40,060 -> 40,052 | 832,488 -> 828,496 |

The source edit removes an unused tile and its asset reference; it is not a performance optimization.
These one-run values vary by architecture and run, so no speedup or idle-CPU claim is made.
`BH_MEMORY_MAX_LENGTH` bounds each client drawing buffer at 256 KiB; the LVGL adapter uses one
buffer. The display broker allows up to 16 MiB of content per slot. The guest does not report the
actual resident scanout/compositor allocation separately.

Not measured as controlled quantities: cold boot to first desktop frame, time until first accepted
input, per-application launch latency, input-to-visible-update latency, idle CPU consumption, and
per-service resident memory. The system memory figures above are aggregate, not desktop-only.
No performance optimization was attempted without those measurements.

## File manager dependency

File-manager integration remains blocked for issue [#1354](https://github.com/CloudCarpentry/Bharat-OS/issues/1354).
The filesystem service wire contract in `core/services/system/filesystem/fs_service.h` currently
defines only open, read, write, close, and seek. It has no directory-list/create/rename/delete
operations. More importantly, `bh_service_handle_msg()` in `main.c` constructs a zeroed caller
capability; `fs_service_handle_req()` intentionally rejects a missing capability or rights mask.
The in-tree `core/lib/fs/fs_client.h` declarations do not provide an authorized user-application
SDK transport to `experience/apps`. The desktop therefore must not call the direct or mock adapter,
or fabricate file operations. The misleading Files tile is hidden until the authorized service and
SDK path supports the required operations.

The syscall ABI, scheduler, timer, IPC priority, filesystem architecture, and GUI-level product
composition were not changed.

## Build and run

The existing interactive commands remain documented in [`BUILD.md`](../../BUILD.md). To compile
once and run again without recompiling, use `build --build-only` followed by
`run --interactive --gui` for Windows PowerShell or Linux/WSL. The run command packages from the
existing build output before starting QEMU. The PowerShell command sequence is documented but was
not executed because PowerShell is unavailable in the Linux qualification environment.

The complete reproducible interaction/screenshot command for each architecture is:

```bash
python3 tools/test/qemu_gui_smoke.py --input --target delivery/targets/qemu/x86_64_desktop_full_gui.yaml
python3 tools/test/qemu_gui_smoke.py --input --target delivery/targets/qemu/arm64_desktop_full_gui.yaml
python3 tools/test/qemu_gui_smoke.py --input --target delivery/targets/qemu/riscv64_desktop_full_gui.yaml
```

## Verification

| Check | Result |
|---|---|
| `./nirmaan gui test` | PASS, 3/3 host UI tests |
| `python3 -m pytest -q tools/test/test_qemu_gui_smoke.py tools/test/test_gui_windows.py` | PASS, 60 tests |
| `python3 -m pytest -q tools/nirmaan/tests/test_package.py` | PASS, package shortcut mapping and packager failure propagation |
| Full `qemu_gui_smoke.py --input`, x86_64 | PASS |
| Full `qemu_gui_smoke.py --input`, ARM64 | PASS |
| Full `qemu_gui_smoke.py --input`, RISC-V 64 | PASS |
| `./nirmaan package --target desktop-x86_64-full-gui && ./nirmaan run desktop-x86_64-full-gui --smoke --headless` | PASS; actual target packaging followed by a 41-marker boot contract |
| `python3 tools/abi/syscall_abi.py --check` | PASS; no syscall ABI changes |
| `python3 tools/agents/verify.py --changed-files ...` | PASS; agent config, layer references, display tiers, assets and scheduler ownership |
| `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch` | PASS; x86_64, ARM64, and RISC-V 64 desktop plus ARM32 and RISC-V 32 headless targets |
| QEMU 11.2 build in `tools/environment/setup.sh` | BLOCKED by unavailable DNS while fetching QEMU's `dtc` subproject; required for unrelated ARM32 MPU, not these GUI targets |
