# Local Patches

The vendored LVGL 9.5.0 tree is **not** an unmodified upstream snapshot. The
previous statement that no local patches were applied was incorrect.

The local modifications below are recorded as structured records in
`SOURCE.json`. No standalone patch files exist, so no patch-file checksums
apply. These changes are local and have not been submitted upstream.

| Patch ID | Purpose | Modified or added files |
|---|---|---|
| `LVGL-LOCAL-001` | Comment out optional LVGL library includes that Bharat-OS does not build. | `upstream/lvgl.h`, `upstream/src/lv_init.c` |
| `LVGL-LOCAL-002` | Comment out OpenGL ES driver includes in the driver umbrella header. | `upstream/src/drivers/lv_drivers.h` |
| `LVGL-LOCAL-003` | Blank unsupported OpenGL ES and shader headers while retaining header paths. | `upstream/src/drivers/opengles/lv_opengles_driver.h`, `upstream/src/drivers/opengles/lv_opengles_texture.h`, `upstream/src/drivers/opengles/lv_opengles_window.h`, `upstream/src/drivers/opengles/opengl_shader/lv_opengl_shader_internal.h` |
| `LVGL-LOCAL-004` | Replace the upstream Arduino compatibility wrapper with a Bharat-OS forward include. | `upstream/src/lvgl_private.h` |
| `LVGL-LOCAL-005` | Add a Bharat-OS LVGL version header. | Added `upstream/src/lv_version.h` |
| `LVGL-LOCAL-006` | Whitespace and trailing-newline normalization; no non-whitespace token changes. | 36 files listed in `SOURCE.json` |

## Exclusions

`SOURCE.json` records the upstream files excluded from the vendored tree. They
are test, documentation, example, demo, packaging, build-support, optional
library, NXP draw, and OpenGL ES implementation files not needed by the
Bharat-OS integration. The upstream tree has 4,847 regular files; the vendored
tree has 913 files under `upstream/`, with 868 identical to LVGL 9.5.0, 44
modified, one added, and 3,935 excluded.

## Generated files

The upstream generated files `upstream/src/core/lv_obj_style_gen.c`,
`upstream/src/misc/lv_style_gen.c`, and the two Source Han Sans CJK font files
are vendored. They are included in `LVGL-LOCAL-006` because only whitespace or
final-newline bytes differ from the upstream release archive.

## Upstream reference

- Release: LVGL 9.5.0, tag `v9.5.0`
- Tag commit: `85aa60d18b3d5e5588d7b247abf90198f07c8a63`
- Release archive: `https://github.com/lvgl/lvgl/archive/refs/tags/v9.5.0.tar.gz`
- Archive SHA-256: `34a955cdf3a2d005507b704e87357af669a114523b6d3f77b5344fdc68717bc6`

The earlier `SOURCE.json` commit `a50fc40e83ef724560a6aeb011f0088df63ea24a`
was not found in the upstream GitHub repository, so it was replaced with the
tag commit reported by the upstream repository on 2026-12-29.
