# Ultimate REST API (firmware 3.15a)

The REST API of the Ultimate firmware (1541 Ultimate-II / II+ / II+L cartridges, Ultimate
64 / C64 Ultimate), as flipSID uses it for the Ultimate output target (DESIGN §7.1).

- **Target**: firmware **3.15a** (tag `v3.15a`, commit `dddd29b2`, 2026-09-12), the
  latest official release on 2026-10-07. Older firmware is allowed, with a warning.
- **Deploy target**: a real C64 with a 1541 Ultimate-II+ cartridge. The development
  machine is an Ultimate 64 Elite with FPGASIDs, so every U64-only call is marked.
- **Sources**: the firmware source at the tags (`software/api/route_*.cc`, cited as
  `file:line` at `v3.15a`), the official reference
  (<https://1541u-documentation.readthedocs.io/en/latest/api/api_calls.html>), and live
  calls to the Ultimate 64 Elite (3.15a, 2026-10-07). "Verified" means it was run on the
  U64; nothing has been run on a cartridge yet.

## Firmware version

`GET /v1/info` returns the firmware version as `firmware_version` (verified: `"3.15a"`).
`GET /v1/version` doesn't help: it returns the REST interface version, `"0.1"`, in every
tag from 3.11 to 3.15a (`routes.cc:163`).

| Answer to `GET /v1/info` | Meaning | flipSID does |
|---|---|---|
| 200 JSON | 3.12 or later | parse `firmware_version`; below 3.15a, warn and carry on |
| 403 `{"errors":["Forbidden."]}` | a Network Password is set, and the header is missing or wrong | ask for the password |
| 404 with an empty body (not JSON) | 3.11, the first firmware with REST, which has no `/v1/info` | warn: old firmware, no password support, no `info` |
| no connection | not an Ultimate, REST off, or a wrong address | error |

- `firmware_version` is free text like `3.15a` or `3.14d`. Compare the number first, then
  the letter suffix (no letter sorts before `a`).
- Fields in 3.15a: `product`, `firmware_version`, `git_commit_hash`, `fpga_version`,
  `core_version` (**U64 only**, `"1.50"`), `hostname`, `unique_id` (when enabled),
  `ethernet_mac` and `wifi_mac` (when present). 3.12–3.14e lack `git_commit_hash` and the
  MACs (`routes.cc:196-253`).
- `product` names the hardware (next section).

## Which device

`GET /v1/info` → `product` is one of seven fixed strings in 3.15a
(`software/system/product.cc:11-19`, ids in `product.h:4-10`). The cartridge builds name
themselves at compile time; the U64 build reads the board to tell the Elite from the
plain one (`getProductId()`, `product.cc:84-98`).

| `product` | Device | Kind |
|---|---|---|
| `Ultimate II` | 1541 Ultimate-II | cartridge |
| `Ultimate II+` | 1541 Ultimate-II+ | cartridge |
| `Ultimate II+L` | 1541 Ultimate-II+L | cartridge |
| `Ultimate 64` | Ultimate 64 | machine |
| `Ultimate 64 Elite` | Ultimate 64 Elite (verified on ours) | machine |
| `Ultimate 64-II` | Ultimate 64 Elite II | machine |
| `Ultimate` | unknown product | treat as a cartridge |

- **The Commodore C64 Ultimate**: the web page the device serves (`html/index.html:44-52`
  at `v3.15a`) says a build with `COMMODORE` set renames the last two entries to
  `C64 Ultimate (MK1)` and `C64 Ultimate`. The public `product.cc` has no such switch,
  so that build isn't in the public source. Unverified; accept both namings.
- **Cartridge or machine, as a cross-check**: only the U64 builds send `core_version`
  (`routes.cc:200-212`; ours: `"1.50"`). A `product` that isn't in the table should be
  decided by this, not by the name.
- `hostname` defaults to the product (`Ultimate-64-Elite-1C9187`), but users can rename
  it, so don't use it.
- `/v1/info` exists from 3.12. On 3.11 the device can't be identified over REST.

## Conventions

- **URL**: `/v1/<route>/<path>:<command>?<arguments>`. Spaces in config names are `%20`,
  and config names take wildcards (`/v1/configs/C64%20and%20Cart*`).
- **Password** (3.12+): header `X-Password: <password>` on every call. A wrong or
  missing one gives **403** `{"errors":["Forbidden."]}` (verified). Sending it when no
  password is set is fine. In 3.12–3.14e a *missing* header with a password set reaches
  a `strcmp(NULL, …)` (`v3.12/routes.h:312`), so always send the header. The web page
  itself (`/`) isn't protected.
- **Answers**: JSON with an `errors` array (empty on success), except `readmem` and
  `menu_screen` (raw bytes) and `help` (HTML).
- **Unknown routes**, and routes not compiled into the product, give a **bare 404 with an
  empty body**, not JSON (verified with `/v1/nonexistent`). Treat a non-JSON 404 as "not
  available on this firmware or product".
- **Unknown query parameters give 400** (`routes.h:384-386`), so don't send extras.
- **Uploads** (the POST forms): the raw file as `application/octet-stream`, or
  `multipart/form-data` (needed for a second part, such as the `.ssl` song lengths). An
  empty body gives 412. Query parameters are checked only after the upload.
- No call reports what the C64 is doing. The menu's state is known only through
  `menu_screen`'s 404.

## Endpoints in 3.15a

Availability: **all** = every product (U2, U2+, U2+L, U64, U64 II builds compile it);
**U64** = U64 class only; **depends** = compiled everywhere but needs an FPGA capability
or a hardware feature. "Since" is the first tag with the call (3.11 is the first with REST).
Nothing below has been run on a cartridge; "all" is from the source.

### About

| Call | Params | Since | Availability | Notes |
|---|---|---|---|---|
| `GET /v1/version` | – | 3.11 | all | always `"0.1"` |
| `GET /v1/info` | – | 3.12 | all | firmware version; `core_version` U64 only; `git_commit_hash`, MACs since 3.15 |
| `GET /v1/help` | `command` | 3.11 | all | a stub: the same placeholder HTML for any command; useless |

### Runners

| Call | Params | Since | Availability | Notes |
|---|---|---|---|---|
| `PUT /v1/runners:sidplay` | `file`, `songnr`? | 3.11 | all | plays a SID on the device's file system (see below) |
| `POST /v1/runners:sidplay` | `songnr`? | 3.11 | all | plays an uploaded SID; a 2nd multipart part is the `.ssl` song lengths |
| `PUT/POST /v1/runners:load_prg` | `file` (PUT) | 3.11 | all | reset, DMA load, don't run |
| `PUT/POST /v1/runners:run_prg` | `file` (PUT) | 3.11 | all | reset, DMA load, run |
| `PUT/POST /v1/runners:run_crt` | `file` (PUT) | 3.11 | depends | some cart types need FPGA features; an unsupported type gives 501 (the docs say 415) |
| `PUT/POST /v1/runners:modplay` | `file` (PUT) | 3.11 | depends | needs the sampler (`CAPAB_SAMPLER`), else 501; answers 200 even if the start fails |

### Machine

| Call | Params | Since | Availability | Notes |
|---|---|---|---|---|
| `PUT /v1/machine:reset` | – | 3.11 | all | reset; boots the configured cartridge |
| `PUT /v1/machine:reboot` | – | 3.11 | all | reset and re-initialise the cartridge |
| `PUT /v1/machine:pause` | – | 3.11 | all | holds DMA, CPU stops; CIA timers keep running; stays paused until `resume` |
| `PUT /v1/machine:resume` | – | 3.11 | all | harmless when not paused |
| `PUT /v1/machine:menu_button` | – | 3.12 | all | toggles the Ultimate menu (cartridge button / U64 multi button) |
| `GET /v1/machine:menu_screen` | – | 3.15 | all (source) | the menu's 40×25 screen codes + colours, 2000 bytes; 404 when no menu. **Unverified**: gave 404 on the U64 right after `menu_button` opened the menu |
| `PUT /v1/machine:writemem` | `address`, `data` | 3.11 | all | hex, up to 128 bytes; DMA write; can't write `$00/$01` |
| `POST /v1/machine:writemem` | `address` | 3.11 | all | the body is the data, up to 64 KB, not past `$FFFF` |
| `GET /v1/machine:readmem` | `address`, `length`? | 3.11 | all | DMA read, 1–65536 bytes (default 256), raw bytes; stops the CPU while reading (see below) |
| `GET /v1/machine:heap` | – | 3.15 | all | the firmware's free heap; diagnostics |
| `GET /v1/machine:measure` | – | 3.12 | depends | cartridge bus timing as VCD; needs `CAPAB_BUS_MEASURE`, usually absent, else 501 |
| `PUT /v1/machine:poweroff` | – | 3.11 | **U64** | 501 on cartridges |
| `GET/PUT /v1/machine:debugreg` | `value` (PUT) | 3.11 | **U64** | `$D7FF`; not compiled on cartridges (bare 404) |
| `GET/POST /v1/machine:input` | JSON body (POST) | 3.15 | **U64** | inject keys and joysticks; 501 on cartridges |

### Configuration

| Call | Params | Since | Availability | Notes |
|---|---|---|---|---|
| `GET /v1/configs[/<cat>[/<item>]]` | – | 3.11 | all | category list / values / item detail (range, choices, default). The categories differ per product |
| `PUT /v1/configs/<cat>/<item>` | `value` | 3.11 | all | in memory only; since 3.15 the value can also be a 3rd path element |
| `POST /v1/configs` | JSON body | 3.11 | all | many settings at once; `Content-Type: application/json` |
| `PUT /v1/configs:load_from_flash` | – | 3.11 | all | back to the saved settings |
| `PUT /v1/configs:save_to_flash` | – | 3.11 | all | **persists**; flipSID should never call it without asking |
| `PUT /v1/configs:reset_to_default` | – | 3.11 | all | factory defaults in memory |

### Drives, files, streams

| Call | Params | Since | Availability | Notes |
|---|---|---|---|---|
| `GET /v1/drives` | – | 3.11 | all | drives, images, SoftIEC partitions |
| `PUT/POST /v1/drives/<d>:mount` | `image` (PUT), `type`?, `mode`? | 3.11 | depends | drives a/b need the drive hardware; 1571/1581 need multi-mode, else 405. Give `type` for a raw upload |
| `PUT /v1/drives/<d>:reset/remove/on/off/unlink` | – | 3.11 | depends | as mount. On `softiec` they answer 200 and do nothing |
| `PUT/POST /v1/drives/<d>:load_rom` | `file` (PUT) | 3.11 | depends | temporary drive ROM, 16 or 32 KB |
| `PUT /v1/drives/<d>:set_mode` | `mode` | 3.11 | depends | 1541/1571/1581 |
| `GET /v1/files/<path>:info` | – | 3.11 | all | size and extension; works on folders. Paths are per device (here `/USB1/`, `/Temp/`; `/Usb0` gave 404) |
| `PUT /v1/files/<path>:create_d64/d71/d81/dnp` | `tracks`?, `diskname`? | 3.11 | all | new empty images (`dnp` needs `tracks`) |
| `PUT /v1/streams/<s>:start` | `ip` | 3.11 | **U64** | `video`/`audio`/`debug` to `ip[:port]` (ports 11000–11002). Not compiled on cartridges (bare 404) |
| `PUT /v1/streams/<s>:stop` | – | 3.11 | **U64** | as start |

Changes by version: 3.11 has 46 calls, 3.12–3.14e 49 (`info`, `menu_button`, `measure`),
3.15/3.15a 53 (`menu_screen`, `heap`, `input` GET/POST). Nothing was removed. 3.15a
changed no routes, only stricter hex parsing in `readmem`/`writemem`/`debugreg`.

### What a cartridge can't do (U64 only)

| Call | On a cartridge |
|---|---|
| `machine:input` (keys, joysticks) | 501 |
| `machine:poweroff` | 501 |
| `machine:debugreg` | bare 404 (not compiled) |
| `streams/*` (video, audio, debug) | bare 404 (not compiled) |
| `info`'s `core_version` | absent |

Also different on a cartridge: multi-SID tunes aren't routed to SIDs automatically (on
the U64 the audio configurator does that; on a cartridge the empty stub is used, per the
comment at `filetype_sid.cc:93-97`), and the config categories differ.

## Playing a SID

`POST /v1/runners:sidplay?songnr=N` with the `.sid` as the body (verified, raw
octet-stream and multipart).

- **Subtunes**: `songnr` counts from 1; leaving it out or 0 plays the start song. No
  header editing: the firmware writes `songnr - 1` into the header it hands to the player
  (`filetype_sid.cc:691-693`). Verified: Commando `songnr=2` showed `SONG : 2 / 19`. A
  number past the song count gives 400.
- **Song lengths**: without them the player shows 5:00. PUT looks for
  `SONGLENGTHS/<name>.ssl` next to the file; POST takes the `.ssl` as a 2nd multipart
  part. flipSID keeps the timing on the host anyway (DESIGN §7.1).
- **MUS files** (`.mus`/`.str`) play as one song; `songnr` is ignored.
- **It answers 200 even when nothing plays.** The firmware starts its player cartridge
  and waits 30 × 25 ms for it to answer at `$0002`. On a timeout it restores the
  configured cartridge and still returns OK (`filetype_sid.cc:748-760`). Seen on
  2026-10-07 with a C64GS Kernal selected: 200, then the Retro Replay screen.
- **Checking the start is an option, off by default, and a failed check is only a
  warning.** These are heuristics, and many tunes that play fine fail them:
  1. the tune's first bytes are at its load address (`readmem`). A tune that unpacks or
     changes its own data in init fails this;
  2. the IRQ vector `$0314` no longer points to the KERNAL's `$EA31` (the player used
     `$9F89`). A tune with its own interrupt setup (`$FFFE` with the KERNAL banked out,
     or NMIs) can leave it either way;
  3. the player's screen (below). A tune that draws its own screen, blanks it, or writes
     over the player's fails this. Spedecore, for one, turns the screen off and draws
     horizontal lines by changing colours.

  The firmware's failure leaves the configured cartridge's own screen and the KERNAL
  IRQ, so the strongest single sign is a quick check of (1) and (2) right after the 200.

### Firmware bug: tunes that reach the last page of memory

**Firmware 3.15a crashes or refuses SID tunes whose last byte is in `$FF00–$FFFF`.**
It's fixed upstream by **PR #960**, "SID player: play tunes that reach the last page of
memory" (Christian Gleissner, issue #959), merged into `master` on 2026-10-05 as
`19cf8e1`. It has two commits:

- `cbcb903` "Play SID tunes that reach the last page of memory": the end-address wrap
  in `filetype_sid.cc` and `memalloc.asm` (defects 1 and 2 below);
- `ebd6522` "Bank out BASIC for init of a PSID ending at $FFFF; refuse a SID file
  shorter than its header says": defect 3 below, in `sidcrt/sidcommon.asm`.

It's in no release yet; 3.15a doesn't have it (checked in the source).

**What goes wrong in 3.15a:**

1. `FileTypeSID::prepare()` stores the tune's end as a 16-bit address *after* the last
   byte. For a tune whose last byte is `$FFFF` that is `$10000`, which wraps to `$0000`,
   so the tune is refused: **415 "SID File Memory Rollover"** (`filetype_sid.cc:656-667`).
2. The player cartridge rounds that end up to a whole page to find free memory for its
   info screen and code (`software/6502/sidcrt/memalloc.asm`). For a tune ending
   anywhere in `$FF00–$FFFE`, the rounding wraps to page `$00`. The player then thinks
   the tune ends low in memory and puts its screen and code **inside the tune**.
3. Once a PSID ending at `$FFFF` is accepted (after defect 1 is fixed), its end page
   still reads as `$00`, so init runs with BASIC ROM switched in (`$01 = $37`) and sees
   the ROM at `$A000–$BFFF` instead of its own data (from PR #960's description).

**Example: Aomeba, *This is Spedecore*** (`MUSICIANS/A/Aomeba/This_is_Spedecore.sid`,
RSID, `$0801–$FFBF`). The player puts its info screen at `$DC00`. That overwrites the
tune's setup code at `$DD00` and its table at `$DE00`, which live in the RAM under the
I/O area and run once at start, so the tune crashes during setup. The file isn't too big
for the player; it ends in the wrong place.

**How many tunes:** in the local HVSC copy (scanned 2026-10-07):
- **152 tunes** (116 PSID, 36 RSID) end in `$FF00–$FFFE`. The player and its screen land
  inside them. How badly each one breaks depends on what that memory holds; only
  Spedecore has been heard crashing.
- **7 tunes** end exactly at `$FFFF` and are refused with 415. All are RSID: Sanyo's
  *Tropical Storm* tunes 3 and 6, Sorex, Street Tuff, Warlock and Yattaman (2).

**Telling it from the header**: last byte = load address + data length − 1 (with the
load address taken from the first two data bytes when the header's is 0). At or above
`$FF00` means the tune is affected on firmware without `cbcb903`.

**Workarounds:**
- **Firmware with the fix**: a build of `master` from the merge `19cf8e1` on (both
  commits; `cbcb903` alone leaves defect 3). It isn't a release,
  so it's unofficial. An unofficial build may still report `firmware_version` `"3.15a"`.
  Tell it apart by `git_commit_hash` (3.15+), which is the build's own commit, not
  `dddd29b2`.
- **A trimmed copy of the tune**: e.g. `custom/good/Aomeba-This_is_Spedecore_u64.sid`
  (`$0801–$FEBF`, made by hand) plays without crashing. This works only when the last
  page holds nothing the tune needs, so it's a manual fix per tune, not something flipSID
  should do automatically.
- **flipSID [PROPOSED]**: with the Ultimate output, warn before sending a tune that
  reaches `$FF00` when the firmware lacks the fix (3.15a or older with the release
  commit). No task yet.

**Related**: PR #949, "Improve the SID and MUS players" (Enver Haase, a draft with 24
commits on 2026-10-07). It reworks the player's info screen (a SYSTEM/SID line per SID,
FOUND/NEEDS, RSID shown, `.mus` over REST) and adds end-to-end checks of it. It doesn't
change the last-page bug, but it does change the info screen that the screen check
reads, so the check has to follow the firmware.

### Stopping and controlling the player

| Goal | U64 | Cartridge |
|---|---|---|
| Stop | `machine:reset` (verified) | same (source) |
| Next/previous subtune | send the tune again with `songnr`, or keys `1`–`0`, `+`, `-` via `machine:input` | send the tune again with `songnr` (restarts the tune) |
| Pause | Space via `machine:input` | `machine:pause`, then `writemem D418=00` (volume 0), later `machine:resume` |
| Back to the Ultimate menu | `machine:menu_button`; RUN/STOP via `input` (needs Command Interface on) | `machine:menu_button` |

- The player's keys (`software/6502/sidcrt/player/advanced/keyboard.asm`): `1`–`0`
  subtunes 1–10, `+`/`-` next/previous, `←` fast forward, Space pause (sets `$D418`),
  `S` screen on/off, RUN/STOP back to the Ultimate menu. RUN/STOP uses the Command
  Interface (UCI "freeze"); with it off, it only changes the border colour.
- A cartridge can't press keys (`machine:input` is U64 only), so none of the player's
  keys can be sent remotely.
- Pause by DMA alone leaves the SID sounding its last notes until the volume is set to
  0. Whether a DMA write reaches a real SID on a cartridge is unverified.
- Hand test (2026-10-07, on the U64): every call answered OK; what was heard at each step
  wasn't reported.


## Reading the C64 screen back

The C64's screen can be read over REST, on the U64 and (by the source) on a real C64
with a 1541 Ultimate-II/II+/II+L. This tells flipSID whether the real machine is
playing the tune it was sent: the firmware's SID player shows the title, the chip and
address, PAL/NTSC, `SONG n / total` and the elapsed time.

### How

1. Find the screen. Read `$DD00` (CIA 2 port A, the VIC bank) and `$D018` (VIC memory
   pointers):
   `screen = (3 - ($DD00 & 3)) * $4000 + (($D018 >> 4) & $0F) * $400`.
2. Read 1000 bytes of screen codes there: `GET /v1/machine:readmem?address=8C00&length=1000`.
   They are screen codes, not PETSCII: 1–26 are `A`–`Z`, 32–63 are the same as ASCII,
   and bit 7 is reverse video.
3. Optionally read the colour RAM, 1000 bytes at `$D800` (only the low nibble counts).
   Not tried yet.

Verified on the U64 (2026-10-07): Commando sent with `songnr=2`, `$DD00 = $95`,
`$D018 = $35`, so the screen is at `$8C00`:

```
  *** THE ULTIMATE C-64 SID PLAYER ***
TITLE : COMMANDO
AUTHOR: ROB HUBBARD
REL.BY: ELITE
YEAR  : 1985
SYSTEM: $D400 : 6581 / PAL
SID   : $D400 : 6581 / PAL
SONG  : 2 / 19
00:01                              05:00
```

The `05:00` is the player's default length because no `.ssl` song-length file was sent.

### Why it works on a cartridge (from the source, not run on one yet)

- `GET /v1/machine:readmem` (`route_machine.cc:370`) is outside every `#if U64` block in
  that file.
- It runs `C64_DMA_RAW_READ` (`software/io/c64/c64_subsys.cc:444`), which is
  `C64_Subsys::dma_load_raw_buffer()` (`c64_subsys.cc:558`), the same code on the
  cartridges and the U64. That code:
  1. releases the menu if it owns the machine (`release_host()`, so an open Ultimate
     menu is closed);
  2. stops the 6510 with `C64::stop(false)` (`c64.cc:411`), which waits for a safe
     read/write sequence, normally microseconds, or forces the stop;
  3. copies the bytes through the C64 memory window (`C64_MEMORY_BASE`, `c64_subsys.cc:576`),
     which on a cartridge is DMA over the expansion port;
  4. resumes the CPU.

### Caveats on a real machine

- **Each read halts the CPU.** On a cartridge every byte is a bus cycle, so 1000 bytes
  stop the C64 for about 1 ms plus the firmware's overhead (an estimate: 1 byte per cycle
  at 0.985 MHz, not measured). A read that lands on the play routine delays it. Poll
  about once a second, not every frame, and only while checking.
- **I/O reads can have side effects.** `$DD00` and `$D018` are safe. Never read
  `$DC0D`/`$DD0D` (it clears the CIA interrupt flags and can stop a tune) or other
  registers with read side effects.
- **Whether a read reaches I/O or the RAM under it** depends on the memory map at the time.
  On the U64 the `$DD00`/`$D018` values were the real ones (the screen they pointed to
  held the player's text). Not checked on a cartridge.
- **An open Ultimate menu is closed** by the read (step 1 above).

### Using it to check the real machine and to match emulation

- **Checking the play** (optional, as in "Playing a SID"): after `sidplay`, read the
  screen once and compare the title, `SONG n / total` and the chip line with what was
  sent. A tune that draws over the player's screen, or turns it off (Spedecore draws
  raster lines by changing colours), fails this while playing fine, so a mismatch is a
  warning, never an error. Many demo-style RSIDs do this, and so the screen's clock
  can't confirm they're playing.
- **Start time**: `sidplay` answers after the tune is in memory and started, so the
  response time marks the start to within one HTTP round trip (tens of ms on Wi-Fi;
  measure it).
- **The screen clock** has 1 s resolution: good for "it is playing, about 3 s in", not
  for lining up audio.
- **Lining up with the emulated output** needs the audio: record the C64's output and
  cross-correlate it with flipSID's render of the same tune and subtune. That is
  sample-accurate, and it also shows real-machine problems (a dead filter, the wrong
  chip, dropouts). The U64 can send its audio digitally (`streams/audio`, U64 only); a
  cartridge needs the C64's audio out on an input. **[PROPOSED]**, no task yet.
