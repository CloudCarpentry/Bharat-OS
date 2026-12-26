# Bharat-OS Brand Guide

## Tagline

**"Verified. Sovereign. Open."**

---

## Logo

The Bharat-OS logo is a stylised **"B"** composed of two C-bracket shapes:

- **Top arc** — Saffron Orange, representing courage and technological ambition.
- **Inner gap** — Empty, so the background shows through, representing transparency and openness.
- **Bottom arc** — India Green, representing growth and the land it was built for.
- **Centre chip** — Dark slate-blue microchip with PCB circuit traces and a plain 3×3 grid on the die. On dark backgrounds the chip is `#D7DEE8`.

### Available Files

The SVG files are the source of the logo. Pick the version by the size on screen:

| File                       | Use                                                        |
| -------------------------- | ---------------------------------------------------------- |
| `logos/bharat-full.svg`    | 128 px and larger: boot screen, documents                  |
| `logos/bharat-compact.svg` | 40 to 127 px: launcher, dialogs                            |
| `logos/bharat-small.svg`   | Below 40 px: status bar, icons. Drawn on a 16-pixel grid   |
| `logos/bharat-monochrome.svg` | One-colour displays and print. Drawn on a 16-pixel grid |
| `logos/bharat-wordmark.svg` | The name without the symbol                               |
| `banner.gif`               | Animated header of the README. Plays three times, then stops |
| `banner.png`               | The same header without animation: other pages, presentations |
| `social-preview.png`       | Preview when someone shares a link to the repository       |
| `logo-icon.png`            | Earlier logo, square                                       |
| `banner-dark.png`          | Earlier banner, square                                     |

After a change of the logo, the mascot or the tagline, draw the banners and the preview again with
`python3 tools/assets/make_banner.py`.

The two earlier PNG files are older than the SVG files and still show a wheel on the chip. New artwork
does not use the Ashoka Chakra: Indian law restricts its use in trade and on brands.

### Anku, the Mascot

Anku is an elephant with a screen as its face and ears in the colours of the logo.

| File                             | Use                                                     |
| -------------------------------- | ------------------------------------------------------- |
| `mascots/anku.svg`               | The normal picture                                      |
| `mascots/anku-ready.svg`         | The system is ready; welcome pages                      |
| `mascots/anku-booting.svg`       | The system starts                                       |
| `mascots/anku-working.svg`       | A task runs or has finished                             |
| `mascots/anku-recovery.svg`      | Recovery and errors, always together with a text        |
| `mascots/anku-monochrome.svg`    | One-colour displays. Drawn on a 32-pixel grid           |

Use the coloured pictures at 48 px or larger. Anku does not replace the logo.

### Icons

`delivery/assets/icons/` has 16 icons in black on a grid of 24 pixels, with lines 2 pixels wide. Draw them in the
text colour of the theme. New icons follow the same grid.

### Artwork in the Operating System

`delivery/assets/asset-manifest.json` lists every picture with its source, licence, checksum, sizes,
formats and memory limits. `tools/assets/compile_assets.py` turns them into C during the build. The
colours and text styles come from `delivery/assets/themes/`. See
[tools/assets/README.md](../../../tools/assets/README.md).

---

## Color Palette

| Token             | Hex       | Usage                                         |
| ----------------- | --------- | --------------------------------------------- |
| `--color-saffron` | `#FF9933` | Primary accent, logo top, highlights          |
| `--color-green`   | `#138808` | Secondary accent, logo bottom, success states |
| `--color-white`   | `#FFFFFF` | Background, logo gap, text on dark            |
| `--color-navy`    | `#0A0F1E` | Dark background (preferred)                   |
| `--color-slate`   | `#2D3A4A` | Chip/chip-trace color, subtle UI elements     |
| `--color-gray`    | `#8A9BB0` | Secondary text, captions                      |
| `--color-green-text` | `#46B83A` | Green text on navy. `#138808` is too dark there (contrast 4.1, text needs 4.5) |

---

## Typography

| Role            | Font                                                 | Weight        |
| --------------- | ---------------------------------------------------- | ------------- |
| Headings        | [Inter](https://fonts.google.com/specimen/Inter)     | 700 (Bold)    |
| Body            | Inter                                                | 400 (Regular) |
| Code / Terminal | [JetBrains Mono](https://www.jetbrains.com/lp/mono/) | 400           |

---

## Shell Prompt Style

```
[bharat-os kernel]$ _
```

Colors: `[bharat-os` in saffron `#FF9933`, `kernel]$` in green `#138808`, cursor in white.

---

## Architecture Visual Language

Architecture diagrams should use the following semantic palette to ensure consistency and clarity across all engineering and platform visual materials:

### Semantic Color Usage

| Meaning / Target | Color / Token | Hex |
|---|---|---|
| Primary Accent / Core Mechanism | Saffron Orange | `#FF9933` |
| Completed / Trusted / Success State | India Green | `#138808` |
| Primary Dark Background | Navy Blue | `#0A0F1E` |
| Neutral / Internal Structures / Cards | Dark Slate | `#2D3A4A` |
| Supporting Text / Metadata | Secondary Gray | `#8A9BB0` |
| General Software / Interface Blue | Blue | `#3B82F6` |
| Transitional State | Amber / Orange | `#FF6F00` |
| Target State / Production-Grade | Teal / Emerald Green | `#00BFA5` |

### Diagram Consistency Rules

1. **Dark Backgrounds by Default:** Prefer dark-background (`#0A0F1E`) diagrams for all GitHub README and documentation assets to match the cohesive developer aesthetic.
2. **Minimal Styling Complexity:** Favor flat or minimal gradients, minimal/subtle shadows, and rounded but restrained container cards. Avoid ornamental circuitry or excessive decorative elements that reduce technical scannability.
3. **SVG as the Canonical Source:** Always check in and reference SVG files in documentation. SVGs are easily version-controlled and scale perfectly.
4. **Readable at GitHub README Width:** Keep text sizes, labels, and line/stroke weights large enough to remain fully readable when scaled to a standard GitHub README view (approx. 1100–1400px wide). Avoid embedding tiny explanatory paragraph text inside the SVGs.
5. **No Color-Only Maturity Representation:** Do not encode critical architectural or component maturity status using color alone. Always provide explicit semantic labels (e.g., `[BASELINE]`, `[PARTIAL]`, `[TRANSITIONAL]`, `[SCAFFOLD]`, or `[TARGET]`) so that the diagrams are accessible and clear without color.
6. **No Clutter or National Motifs:** Respect the brand identity. The Bharat identity should come through cleanly via consistent typography and saffron/green accent colors—do **not** include repeated flag motifs or decorate every engineering diagram with the Ashoka Chakra.

### Accessibility

- **Contrast:** Ensure all text-on-background combinations in diagrams meet accessible contrast standards (e.g., high-contrast white or saffron text on dark navy cards).
- **Titles and Descriptions:** Include semantic `<title>` and `<desc>` tags inside SVG files to enable screen-reader parsing where practical.
- **Alt Text:** When embedding SVGs or images in Markdown, always provide descriptive `alt` text explaining what the diagram represents.

---

## Usage Rules

1. Do **not** stretch or distort the logo.
2. Maintain a clear-space margin of at least **1× the chip icon width** around the logo.
3. On light backgrounds, use the SVG files as they are.
4. On dark backgrounds, use a banner, or an SVG with the chip in `#D7DEE8`. The normal chip colour is too dark there.
5. All brand assets are released under **CC BY 4.0** — attribution required: _"Bharat-OS by Divyang Panchasara"_.

---

## Asset License

Brand assets are licensed under [Creative Commons Attribution 4.0 International (CC BY 4.0)](https://creativecommons.org/licenses/by/4.0/).  
The source code itself remains under the MIT License (see root `LICENSE`).
