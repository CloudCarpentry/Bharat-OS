# UI Simulator

Runs the Bharat-OS shell on your computer, without QEMU and without a guest build. It compiles the
same `experience/shell`, UI components, themes, pictures and LVGL sources as the real system.

**A picture from the simulator proves the drawing code, and nothing about the OS.** It does not prove
that a kernel booted, that a driver works or that QEMU showed a frame. All system data in it is
invented, and the shell shows the badge "Simulated data".

## Run It

```bash
./nirmaan gui                                  # desktop in a window
./nirmaan gui --profile wearable --theme light
./nirmaan gui --profile industrial --scenario failed
./nirmaan gui --profile mobile --screen settings --capture /tmp/settings.png
./nirmaan gui --profile desktop --menu          # taskbar with two pretended windows, menu open
./nirmaan gui --help                           # all devices and options
```

You need Python 3, CMake, Ninja, and GCC or Clang. The window also needs SDL2: `libsdl2-dev` on Ubuntu.
Without SDL2 the simulator still takes screenshots.

On Windows, use WSL 2 with Ubuntu, whose windows appear on the Windows desktop. MSYS2 should work too, with the
packages `mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,python,SDL2}`, but nobody has tested it. Visual Studio's
compiler is not supported.

| Input in the window | Effect |
|---|---|
| Mouse, or touch | Tap and scroll |
| Tab or arrow keys, Enter, Esc | Move, open, back |
| Mouse wheel | The rotary knob of cars and machines |
| F2, F3 | Next theme, next device |
| F12 | Screenshot |

## Tests

```bash
./nirmaan gui test
```

- `shell_interaction` uses the shell with taps, keys and the knob on every device. It also checks that repeated
  screen changes leave no memory behind, and that a screen without changes is not drawn again.
- `screens` compares 73 screenshots with the checksums in `quality/tests/ui/screens.json`. The simulator has its
  own clock, so the same code gives the same pixels.

When you change the look on purpose, look at the new pictures and then approve them:

```bash
python3 tools/ui_simulator/check_screens.py --simulator build/ui_simulator/bharat_ui_simulator \
    --output build/ui_simulator/screens --update
```

Commit `screens.json` with the change. Never commit the pictures.

## Files

| File | Content |
|---|---|
| `profiles.c` | The devices: size, pixel format, round or not |
| `simulated_data.c` | The invented system data for each scenario |
| `simulated_windows.c` | Invented windows for the taskbar of desktop devices |
| `simulator.c` | The display, input and clock for LVGL |
| `window.c` | The SDL2 window |
| `png.c` | Writes screenshots |
| `check_screens.py` | Compares screenshots |
