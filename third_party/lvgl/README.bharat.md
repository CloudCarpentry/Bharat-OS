# LVGL for Bharat-OS

This directory contains a vendored snapshot of LVGL (Light and Versatile Graphics Library) with documented local modifications and exclusions.

*   **Upstream:** https://github.com/lvgl/lvgl
*   **Version:** 9.5.0
*   **License:** MIT
*   **Local modifications and exclusions:** See `SOURCE.json` and `PATCHES.md`.

## Rules for this directory
1. Do not modify files in `upstream/`.
2. Any unavoidable patch must be documented in `PATCHES.md`.
3. Bharat-specific configurations (`lv_conf.h`), ports, and adapters live in `core/stacks/ui/adapters/lvgl/`, not here.
