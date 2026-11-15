# Built-in themes

A folder each, with its `theme.json` and the files it names (DESIGN §5.8). They ship as
files beside the app (macOS: `Contents/Resources/themes/`; elsewhere `themes/` next to the
executable), so a distributor can leave any of them out. Re-run CMake after adding a file.
The default theme, "flipSID", is compiled in and has no folder here.

| Folder | Theme | Fonts |
|---|---|---|
| `violet`, `sid-chip` | Dark | built-in |
| `dott` | DOTT: night blue, magenta and phosphor green | built-in |
| `alumni` | Alumni (green phosphor), with its logo `alumni-logo.png` (964×242, 130 KB) | Silkscreen, JetBrains Mono (built-in) |
| `zoo-2026` | ZOO 2026 (Hard Day's Ware); **not shipped**: `themesLeftOut` in `apps/flipsid/CMakeLists.txt` | IBM Plex Sans and Mono, Sixtyfour |

## Artwork

`alumni/alumni-logo.png`, the Alumni logo: Copyright Tero "Terwiz" Tervala, used with
permission.

## Fonts

`tools/fonts/update_theme_fonts.sh` fetches them; don't edit them by hand.

| File | Font | Version | License |
|---|---|---|---|
| `alumni/Silkscreen-Regular.ttf` | [Silkscreen](https://github.com/googlefonts/silkscreen) | google/fonts `2eb0b48` | SIL OFL 1.1 (`Silkscreen-OFL.txt`) |
| `zoo-2026/Sixtyfour-Regular.ttf` | [Sixtyfour](https://github.com/jenskutilek/homecomputer-fonts) | google/fonts `2eb0b48` | SIL OFL 1.1 (`Sixtyfour-OFL.txt`) |
| `zoo-2026/IBMPlexSans-Regular.ttf`, `IBMPlexSans-SemiBold.ttf` | [IBM Plex Sans](https://github.com/IBM/plex) | 1.1.0 | SIL OFL 1.1 (`IBMPlex-OFL.txt`) |
| `zoo-2026/IBMPlexMono-Regular.ttf` | [IBM Plex Mono](https://github.com/IBM/plex) | 2.5.0 | SIL OFL 1.1 (`IBMPlex-OFL.txt`) |

Silkscreen and Sixtyfour are Latin subsets, like the UI fonts (Sixtyfour's variable font
made static at its default instance first). Both are pixel fonts, marked `"pixel": true`
in their theme.json: drawn without anti-aliasing or hinting, with whole-pixel advances,
so their pixels stay square. IBM Plex has the Reserved Font Name "Plex", so
a subset couldn't keep its name: IBM's files ship unmodified.
