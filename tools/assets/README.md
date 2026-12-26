# Artwork Converter

Turns the artwork and colours in `delivery/assets/` into C files during the build (ADR-035). It needs
only the Python standard library, and gives the same bytes on every machine.

| Input | Content |
|---|---|
| `delivery/assets/branding/logos/*.svg` | The logo |
| `delivery/assets/branding/mascot/*.svg` | The elephant |
| `delivery/assets/asset-manifest.json` | Each picture: source, licence, checksum, display tier, format, size and memory limit |
| `delivery/assets/themes/tokens.json` | Name, tagline, colours and text styles of the default theme |

| Output below `build/<preset>/generated/` | CMake target |
|---|---|
| `include/bharat/ui/theme_tokens.h` | `bharat_ui_tokens` |
| `ui/images/bharat/ui/images.h` and one C file for each picture | `bharat_ui_images`, not in Tier 0 builds |

| Format | Tier | C type | Bytes |
|---|---|---|---|
| `mono1` | 1 | `bh_ui_image_t` | 1 bit per pixel, 1 is ink, highest bit on the left, rows padded to a byte |
| `rgb565` | 1 | `bh_ui_image_t` | little endian, already drawn on the `background` colour |
| `xrgb8888` | 1 | `bh_ui_image_t` | little endian, already drawn on the `background` colour |
| `lvgl` | 2 | `lv_image_dsc_t` | ARGB8888 with transparency |

A build for tier 2 also gets the pictures of tier 1. The linker keeps only the pictures that a program uses.

## Add or Change a Picture

1. Save the SVG in `delivery/assets/branding/logos/` or `mascot/`.
2. Add or update its entry in `asset-manifest.json`. `recolor` replaces colours of the drawing, for example for dark backgrounds.
3. Run the check. If the file changed, the message shows the new `sha256`.

```bash
python3 tools/assets/compile_assets.py check
python3 -m unittest discover -s tools/assets/tests
```

`test_known_output` fails when any picture changes. Look at the new picture before you update its value.

## Banners

`make_banner.py` draws `banner.gif`, `banner.png` and `social-preview.png` in `delivery/assets/branding/`.
It is not part of the build, and needs Pillow and the Inter font. Run it by hand and commit the pictures.

## SVG Subset

- Elements: `svg` with `viewBox`, `g`, `path`, `rect` (also with `rx`), `circle`, `title`, `desc`.
- Attributes: the geometry, `fill="#RRGGBB"`, and `fill-rule` on `path`.
- Path commands: `M L H V C A Z` and their lower case forms.

Everything else stops the build, for example `stroke`, `transform`, gradients, text, scripts, metadata and links to
other files. In a drawing program, convert strokes and text to paths and save as plain SVG.
