# Built-in themes

A folder each, with its `theme.json` and the files it names (DESIGN §5.8). They ship as
files beside the app (macOS: `Contents/Resources/themes/`; elsewhere `themes/` next to the
executable), so a distributor can leave any of them out. Re-run CMake after adding a file.
The default theme, "flipSID", is compiled in and has no folder here.

| Folder | Theme | Fonts |
|---|---|---|
| `basic-blue`, `sid-chip` | Dark | built-in |
| `paper` | Light | built-in |
| `alumni` | Alumni (green phosphor), after terwiz50.tervala.net | Silkscreen, JetBrains Mono (built-in) |
| `zoo-2026` | ZOO 2026 (Hard Day's Ware), after partyman.zooparty.org | IBM Plex Sans and Mono, Sixtyfour |

## Fonts

`tools/fonts/update_theme_fonts.sh` fetches them; don't edit them by hand.

| File | Font | Version | License |
|---|---|---|---|
| `alumni/Silkscreen-Regular.ttf` | [Silkscreen](https://github.com/googlefonts/silkscreen) | google/fonts `2eb0b48` | SIL OFL 1.1 (`Silkscreen-OFL.txt`) |
| `zoo-2026/Sixtyfour-Regular.ttf` | [Sixtyfour](https://github.com/jenskutilek/homecomputer-fonts) | google/fonts `2eb0b48` | SIL OFL 1.1 (`Sixtyfour-OFL.txt`) |
| `zoo-2026/IBMPlexSans-Regular.ttf`, `IBMPlexSans-SemiBold.ttf` | [IBM Plex Sans](https://github.com/IBM/plex) | 1.1.0 | SIL OFL 1.1 (`IBMPlex-OFL.txt`) |
| `zoo-2026/IBMPlexMono-Regular.ttf` | [IBM Plex Mono](https://github.com/IBM/plex) | 2.5.0 | SIL OFL 1.1 (`IBMPlex-OFL.txt`) |

Silkscreen and Sixtyfour are Latin subsets, like the UI fonts (Sixtyfour's variable font
made static at its default instance first). IBM Plex has the Reserved Font Name "Plex", so
a subset couldn't keep its name: IBM's files ship unmodified.
