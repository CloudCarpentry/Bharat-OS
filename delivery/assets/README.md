# Artwork and Themes

| Path | Content |
|---|---|
| `branding/brand-guide.md` | How to use the logo, Anku and the colours |
| `branding/logos/` | The logo in four versions, and the name as a wordmark |
| `branding/mascots/` | Anku in five poses and in one colour |
| `icons/system`, `hardware`, `connectivity`, `security`, `accessibility`, `programs` | 19 icons on a grid of 24 pixels, with lines 2 pixels wide |
| `themes/tokens.json` | Name, tagline and text styles, shared by all themes |
| `themes/dark.json`, `light.json`, `high-contrast.json`, `monochrome.json` | The colours of each theme. Dark is the default |
| `asset-manifest.json` | Every picture that the build uses |
| `LICENSES.md` | Who owns what |

`tools/assets/` turns these files into C during the build. See [its README](../../tools/assets/README.md).

## Planned

These folders are created with their first file:

| Path | Comes with |
|---|---|
| `sprites/boot`, `diagnostics`, `cursors`, `animations` | The boot screen and the pointer |
| `domains/automotive`, `industrial`, `drone`, `medical` | The first screen for that kind of device |
| `fonts/` | Text in Indian languages |
| `core/stacks/ui/assets/` and `tools/assets/pack_sprites.py` | The first sprites, because nothing needs them before |
