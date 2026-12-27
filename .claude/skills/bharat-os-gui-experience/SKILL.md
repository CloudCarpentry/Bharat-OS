---
name: bharat-os-gui-experience
description: Apply when working on display drivers, framebuffers, GUI stacks, compositors, input streams, touch/pointer devices, or visual smoke testing.
---

# Bharat-OS GUI & Display Experience Skill

## Architectural Foundations

Bharat-OS strictly enforces userspace visual presentation under **ADR-035 (Tiered Display Architecture & Zero-Bloat Policy)** and **ADR-034 (Capability-Mediated GUI Input Stream)**:

1. **Kernel Zero-Bloat Boundary**:
   - The microkernel is strictly limited to:
     - Boot video metadata collection (`boot_video.c`).
     - Physical framebuffer MMIO page mapping (`boot_video_map.c`).
     - Capability minting and delegation (`CAP_TYPE_MEMORY` / `CAP_DISPLAY_FB`).
   - **In-kernel software pixel rendering, font bitmaps, splash widgets, and window management are strictly prohibited in `core/kernel/`.**
   - All rendering, composition, fonts, and widget layouts belong exclusively in userland services and stacks (`core/services/` and `core/stacks/ui/`).

2. **The 4 Display Tiers**:
   - **Tier 0 (Headless / Zero-Display)**:
     - Targeted at Automotive ECUs, IoT sensors, headless cloud VMs, and server profiles.
     - `BHARAT_BOOT_GUI=OFF`, `BHARAT_ENABLE_UI=OFF`. Display code is completely compiled out (0 bytes overhead). Diagnostic output routes via serial UART and telemetry ring buffers.
   - **Tier 1 (Tiny UI / Constrained Display)**:
     - Targeted at MPU / MMU-Lite embedded appliances and basic instrument clusters.
     - Uses `core/stacks/ui/lcd/tiny_ui.c`. Bounded footprint (< 16 KB RAM) with **zero dynamic heap allocations** (`malloc`-free).
   - **Tier 2 (Embedded Rich UI)**:
     - Targeted at MMU-Lite / MMU automotive infotainment and smart mobile displays.
     - Uses the LVGL v9 adapter (`core/stacks/ui/adapters/lvgl/`). Supports single/double buffering and touch/pointer input via `inputmgr`.
   - **Tier 3 (Advanced Composited Desktop)**:
     - Targeted at full MMU workstations and Android/Linux personalities.
     - Employs compositor service (`compositord`), display manager (`displayd`), and VirtIO-GPU / DRM drivers. Surfaces are capability-governed across isolated client processes.

3. **Capability-Mediated Input Stream (ADR-034)**:
   - `inputmgr` owns the normalized, bounded input queue, and `display_broker` is its only reader.
   - Applications get the events of their own window from the broker (`NextWindowEvents`, at most 8 per call). Never give a program the input of another one.
   - Clients receive fixed-width by-value events (`uint32_t`, `int16_t`). **Never pass raw driver pointers, device registers, or shared queue memory.**

4. **Artwork and Colours**:
   - Never write logo pixels or theme colours into C files. Change the SVG or the files in `delivery/assets/themes/`, and update `delivery/assets/asset-manifest.json` (source, licence, sha256, tier, size limit).
   - The build converts them with `tools/assets/compile_assets.py` into `bharat/ui/images.h` and `bharat/ui/theme_tokens.h` below `build/`. Never commit that output.
   - Link `bharat_ui_images` or `bharat_ui_tokens`. `bharat_ui_images` does not exist in Tier 0 builds.
   - SVG files may use only the subset described in `tools/assets/README.md`.

5. **One Shell**:
   - `experience/shell/` is the only shell. The guest and the simulator (`tools/ui_simulator/`) compile the same files. Do not add a second one.
   - Build screens from `core/stacks/ui/components/`, take colours from the active theme, and choose layouts by display size in `shell_layout.c`, never by product name.
   - The shell shows only what its provider (`bh_shell_set_provider`) reports. Missing data is "Not available". Invented data belongs in `tools/ui_simulator/simulated_data.c` alone.
   - Call `lv_strcmp`, not `strcmp`: the C library's `strcmp` pulls a second `memcpy` into guest programs and the link fails.
   - A guest program may be at most 1 MiB. Check the size of `gui_showcase` after adding fonts or pictures.

6. **Windows (ADR-043)**:
   - `display_broker` owns the screen, the windows, the focus and the pointer. `windows.c` has no system calls, so test it on the host (`host_test_display_windows`).
   - A program with a window uses `bharat_lvgl_window_open()`, see `experience/apps/uptime/main.c`. Never map the screen into a program.
   - What the user does with a frame must work while the program hangs.

7. **Touch, Wheel and Shortcuts (ADR-044)**:
   - A touch event names its finger and part itself (`BH_INPUT_EVENT_TOUCH`). Never add an event that depends on an earlier one.
   - Programs use the events of `bharat_lvgl_events` (`wheel`, `button`, `gesture`) and set `used` when they have taken one, see `experience/apps/pictures/main.c`.
   - Shortcuts and the keyboard on the screen belong to `display_broker`. Programs do not see the shortcuts.
   - In target files `virtio-multitouch-pci` stands after the tablet, or QEMU sends the mouse buttons to the wrong device.
   - LVGL cannot turn or scale a picture with a palette (`lvgl_i8`). Unpack it first.

8. **Taskbar, Programs and GUI Levels (ADR-045)**:
   - Ask first which GUI level a device needs: `none`, `single` or `windows` (`GUI_LEVELS` in `tools/build/service_graph.py`). Never put programs of a higher level into its image, and never make a headless target need the GUI.
   - Only the owner of the desktop window may list, hide or close other windows. Check it in the broker for each new operation.
   - The shell asks `init` to start a program by its number. It gets no right to start programs itself.
   - A program with a window builds its screen again when the theme changes, and keeps what the user has written.
   - Adding a program: a number in `service_launch.h`, `init_manifest.{h,c}` and `filter_service` of `init`, `services_catalog.yaml`, `WINDOW_PROGRAMS`, the CMake list in `experience/user/apps`, the menu in `shell_taskbar.c`, and `MENU` in `tools/test/gui_windows.py`.

9. **Values of the System (ADR-046)**:
   - Read them from `bh_system_info_view()` and start `bharat_lvgl_system_info_start()`. A GUI program gets no kernel right for this and waits for an answer one tick at most.

10. **Sleep While Nothing Moves (ADR-049)**:
   - No timer that runs all the time and no question that is repeated: `bharat_lvgl_wait_ms()` ends when the broker has events for the window. A timer that is not needed is paused.
   - In the broker, whatever must happen without a message needs a case in `ticks_to_sleep()`.
   - After a change measure the idle load of `x86_64_desktop_full_gui`. It is about 2 percent of a host CPU, see `docs/architecture/kernel/scheduler/idle-cpus.md`.
   - `INPUT: DEVICE_WITHOUT_INTERRUPT` in the log means that the input service polls that device. No QEMU target needs it.
   - A capability with only the send right arrives as `reply_send_cap` of the envelope, not as `authority_cap`.

## Canonical GUI Targets by Device Profile

| Profile | Target YAML | Display Hardware | Primary Resolution |
|---|---|---|---|
| **Desktop x86_64** | `delivery/targets/qemu/x86_64_desktop_gui.yaml` | Standard VGA | 1024x768x32 |
| **Desktop ARM64** | `delivery/targets/qemu/arm64_desktop_gui.yaml` | bochs-display | 1024x768x32 |
| **Desktop RISC-V 64** | `delivery/targets/qemu/riscv64_desktop_gui.yaml` | bochs-display | 1024x768x32 |
| **Desktop ARM64, 4 CPUs** | `delivery/targets/qemu/arm64_desktop_smp_gui.yaml` | bochs-display | 1024x768x32 |
| **Mobile ARM64** | `delivery/targets/qemu/arm64_mobile_gui.yaml` | bochs-display, virtio tablet | 480x800x32 |
| **Mobile RISC-V 64** | `delivery/targets/qemu/riscv64_mobile_gui.yaml` | bochs-display, virtio tablet | 480x800x32 |
| **Panel ARM32** | `delivery/targets/qemu/arm32_edge_gui.yaml` | bochs-display | 800x480x32 |
| **Panel RISC-V 32** | `delivery/targets/qemu/riscv32_edge_gui.yaml` | bochs-display | 800x480x32 |
| **Car ARM64** | `delivery/targets/qemu/arm64_infotainment_gui.yaml` | bochs-display | 1280x480x32 |

On ARM and RISC-V the kernel takes the size from the EDID of the monitor (ADR-047). Change `xres` and `yres` in the target
file, or try another one with `qemu_gui_smoke.py --display WIDTH HEIGHT`. Never write a size into the kernel.

A virtio GPU is not memory that is a screen (ADR-048). The kernel gives it to `display_broker`, whose driver is
`core/drivers/display/virtio_gpu/virtio_gpu_queue.c`. Try it on each target with `qemu_gui_smoke.py --virtio-gpu`. Code that
draws calls `redraw()` in `windows.c`, which remembers what must be sent. Never write to the screen anywhere else.

## Verification & Smoke Testing Procedure

1. **Check Zero-Bloat Policy**:
   Verify that all target configurations adhere to ADR-035 display tiers:
   ```bash
   python3 tools/lint/check_display_tiers.py
   ```

2. **Check the Artwork, Asset List and Theme**:
   ```bash
   python3 tools/assets/compile_assets.py check
   python3 -m unittest discover -s quality/tests/assets
   ```

3. **Run the Shell on the Host**:
   ```bash
   ./nirmaan gui test
   ```
   When you change the look on purpose, look at the pictures in `build/ui_simulator/screens/` before you approve them, see `tools/ui_simulator/README.md`. A host picture is never evidence of a QEMU boot or scanout.

4. **Execute Automated GUI Smoke Matrix**:
   Run graphical smoke testing across canonical desktop and mobile profiles:
   ```bash
   python3 tools/agents/verify.py --gui-smoke
   # Pixels of one target, from the real QEMU display
   python3 tools/test/qemu_gui_smoke.py --input --target delivery/targets/qemu/x86_64_desktop_gui.yaml
   ```

5. **Expected Visual Runtime Markers**:
   Under QEMU, visual boot must emit:
   - `INIT: SCREEN_GIVEN_TO_BROKER` (the kernel gave the screen away, and `display_broker` has it, ADR-041)
   - `[gui] display-ready` and `[gui] first-frame-presented` (the broker copied the first picture to the screen)
   - `[gui] front panel=` (GUI level `windows` only: the taskbar is there, ADR-045)
   - `UI_NATIVE: HOME_VISIBLE` (the shell shows Home)
   - `INPUT: POINTER_READY`, `INPUT: KEYBOARD_READY` and `INIT: INPUT_GIVEN_TO_SERVICE` (`input_service` runs the devices, ADR-042)

   The list is `desktop_shown` in `quality/contracts/boot/headless_boot_contract.yaml`.

   These markers prove that the devices answer, not that the shell reacts. Only `--input` of the smoke test proves that. With a virtio GPU alone `INIT: GPU_GIVEN_TO_BROKER` stands there instead of `INIT: SCREEN_GIVEN_TO_BROKER`.
