# Changelog

What changed in each flipSID release. The release packages carry this file as
`CHANGELOG.txt`.

## Unreleased

- **A fourth emulation engine, reSIDfp-grue, with real 6581 chips measured one by
  one.** It's the reSIDfp of Grue's VICE fork, with that fork's chip profiles: the
  average of 16 chips and 17 profiles of single 6581, 6581R3 and 6581R4AR chips measured
  by Grue, Trurl and Rixa, each a ready-made profile ("reSIDfp-grue · 6581R4AR 3488
  (Grue)"). Its 8580 has the fork's five measured 8580R5 chips and their average as
  profiles too ("reSIDfp-grue · 8580R5 5092 (Grue)"), which differ in filter, resonance,
  the click of a voice switched into the filter, and how loud volume-register samples
  are. Pick it in the Engine panel; reSIDfp stays the default. Its 8580 is work in
  progress and will change. An older flipSID doesn't know this engine: opening the
  profiles there turns these profiles into plain reSIDfp ones and drops their chip
  values, so don't go back to one. About the library and the chips:
  https://github.com/grue74/residfp-grue
- **Dual SID: hear a tune on two chips at once.** Output > Dual SID plays one-SID tunes
  on two chips together, like a SIDFX that sends the same writes to both: the tune's own
  profile on the left, and the Right chip's on the right. The second chip can be any
  profile, so two different 6581s can play side by side, even on different engines;
  Automatic picks the other model's default profile. The panel names the profile on
  each side, and while Dual SID is on, the Engine panel's Defaults show the same Left
  chip and Right chip rows. The Separation slider moves them
  from hard left and right (100%) to both in the middle (0%), and is heard at once.
  Tunes with two or three SIDs play as before. It takes about twice the CPU.
  `flipsid-render --dual-sid --separation PCT` renders a 6581 and an 8580.
- **Profile lists show one engine at a time.** Each profile list in the Engine and Output
  panels has reSIDfp, reSID, Lankila, grue and All buttons at its top, and opens on the
  engine of the profile chosen there.
- **Export the playing tune as WAV.** File > Export Tune as WAV… writes the subtune
  that plays to a 16-bit, 48 kHz WAV file as it's heard: its profile, dual SID with its
  separation, and stereo, to its song length with the fade-out. It renders in the
  background, faster than real time, with its progress in the status bar; File > Cancel
  Tune Export stops it, and a cancelled or failed export leaves no file. The volume
  isn't applied.
- **On Windows, "Open with" and Default apps call it flipSID, not "flipsid.exe".** The
  program now carries its name and version, which also shows in Task Manager and the
  file's Properties.
- **Fixed: on Windows, making flipSID the default for SID files said it worked when
  another program still opened them.** With another program picked in Windows (Open with
  > Always), both the button in Settings > System and Yes to the question at start said
  "flipSID now opens .sid files." while double-clicks still went to the other program.
  Now flipSID asks Windows who opens them, and when it isn't flipSID, Windows' Default
  apps opens at flipSID's own page, listing .sid, .psid and .rsid, for you to choose it.
- **Plainer wording for SID files.** The question at start is "Make flipSID the default
  for SID files?", and Settings > System's button is "Make flipSID the Default", each
  saying what a double-click does then. Settings says when flipSID is the default already
  instead of offering the button.
- **On Windows, flipSID is put back in "Open with" when it's missing there.** It
  registered for SID files only at the first start from a folder, so with settings copied
  to another computer, or the registration removed, it never did again. Now a start
  checks and registers again when it's gone.
- **Fixed: on Windows, a switch to an audio device with another sample rate kept the old
  rate.** Windows converted quietly, and flipSID took the converted rate for the
  device's, so it never moved to the device's own rate (as it does on the next stop,
  tune or subtune on the other platforms). Now it does on Windows too.
- **Fixed: on Linux Wayland, opening a SID file while flipSID ran didn't bring its
  window to the front.** The running flipSID played it behind other windows. Now the
  launch passes on the permission the file manager gave it, so the window comes forward.
- **Fixed: a playlist didn't go on past a tune that couldn't play.** A broken or
  missing file, or a BASIC tune without the C64 ROMs, gave its notice, but then the tune
  before it played again from its start (when it had ended) or played on (after Next),
  and the playlist went on only after that. Now the entry is passed after its notice, and
  a tune that was stopped or paused stays so.
- **Fixed: flipSID kept a processor core busy while only a HardSID played.** With "Play
  through this computer" off, the main loop kept waking for a look for audio devices that
  was skipped then, and used 80–99 % of a core for as long as the tune played (since
  0.2.2, on every platform). Now it's about a fifth of a core, nearly all of it the
  emulation running alongside.
- **No wait for a fade that nobody hears.** With "Play through this computer" off and no
  mixer fading, a HardSID (or another SID device) can't fade, so Next, Previous, another
  tune and Stop waited out the change fade with the chip at full level, and then cut it.
  Now the change comes at once, and the Output panel's Fade out says there's nothing to
  fade with.
- **The filter curves explain themselves.** The Lankila graphs' curves are named for
  what they are, "Plays (quiet signals)", "Fitted to the chip" and "Measured chip", each
  with a tooltip on its legend entry, and a "?" beside them opens a short explanation of
  why what plays runs below the fitted curve and what Attenuation really does (it moves
  the cutoff by its square root, but the resonance too, so 1 isn't "as measured"). A
  tester asked.
- **reSIDfp plays in tune.** Its resampler kept the C64-cycles-per-sample ratio as a
  truncated 1/1024 fraction, so the emulation ran 0.02 % (48 kHz) to 0.05 % (96 kHz)
  flat and slow: 0.2 to 0.4 s late over a 15-minute tune, and a steady pitch offset of
  0.4 to 0.8 cents against the other engines and real hardware. Inaudible on its own,
  but it showed in every A/B comparison. Fixed in our build of libresidfp (a 30-bit
  fraction); reSID and Lankila were exact already.
- **Volume as a bar, 0–100 %.** The top bar's and the Output tab's volume is a bar like
  the seek bar: click where you want it, drag, or roll the wheel in 5 % steps; no knob to
  catch and no decibels anywhere (the tooltip says the percent). A tester
  asked. Mute empties the bar; setting it while muted unmutes at that level, and Unmute
  brings back the level it had. The status bar shows the percent when it's under 100.
- **Padded header strings are trimmed.** A title or author padded with spaces to the
  end of its field shows without them; a leading space stays, it may be the author's
  (the library's index is rebuilt once for it).
- **flipSID is an opener of .sid files.** It registers itself with the system the first
  time it runs (and the first time from a new place), so it's in a file's Open With
  menu; the default program stays your choice. It asks once whether it should open
  them, unless it does already. Settings ▸ System ▸ "Open SID Files
  with flipSID" makes it the default when you want that (on Windows the button beside it
  opens Default apps, where Windows has you pick). Linux needs the package's
  com.dahliazone.flipsid.desktop, flipsid.xml and flipsid.png installed first
  (README.txt).
- **One flipSID at a time.** Launching flipSID again (from a shell, or on macOS by
  opening a .sid with it) hands the file to the running one, which plays it and comes
  to the front, instead of starting a second player with its own audio device and SID
  hardware. A launch without a file just brings the window to the front. To run
  several anyway: `flipsid --new-instance`, or Settings ▸ System ▸ "Allow multiple
  flipSID instances"; `--settings-dir DIR` gives an instance settings, playlists, layout
  and log of its own (the instances otherwise share one folder, which the page warns
  about).
- **Fixed: the Settings window's shadow lay over its tooltips** where they reached past
  the window's edge.
- **Fixed: Stop and Next after switching audio devices mid-tune.** When the new device
  ran at another sample rate, the next Stop, Next or subtune change skipped its fade-out,
  and Stop left the player confused about the position.
- **The first tune after a pause starts sooner.** The audio device, stopped while
  nothing plays, took up to 0.7 s to come back on a Mac's built-in speakers, and the
  tune waited behind it with the window frozen. Now the device starts in the background
  while the tune loads, and on mains power the device stays up for 60 s of silence
  instead of 5 (still 5 s on battery), so a short pause costs nothing.
- **A broken .sid file can't crash the player.** A PSID or RSID whose header points its
  data past the end of the file is refused with a notice before libsidplayfp reads it
  (which read past its buffer); a playlist moves on to the next entry.
- **About names the licences and the source**: `COPYING.txt` and the `licenses/` folder,
  as links while the app is still in the download beside them, and the repository.
- **Crisper text on 100 % displays.** Fonts are rasterized by FreeType now, with light
  hinting, so letters sit on the pixel grid instead of smearing across it: a tester's
  1080p screen at 100 % scaling was the case. Retina and 200 % displays look as before.
  Settings ▸ Display ▸ Text offers *Sharp* (the default) or *Smooth* (unhinted, the
  shapes as drawn). A theme's pixel font (`"pixel": true` on a font in theme.json, or the
  theme editor's Pixel checkbox) is drawn without anti-aliasing, so its pixels stay
  square; Alumni's Silkscreen and ZOO 2026's Sixtyfour are marked.
- **The Playlists panel can be hidden and moved** like the other panels, as a tester
  asked (he plays from the Browser alone, where the playlists are too). Its tab bar now
  starts with a ⋮⋮ grip that drags the window, onto another panel as a tab, to a side,
  or out to float, and ends with an X that hides it; View ▸ Playlists brings it back.
  Dropped on another panel, or another panel dropped on it, the two share a tab row and
  the playlist tabs sit under it. The two side buttons that were at the tab bar's ends
  are gone: hiding a column is in the View menu now, which lists the layout's tab groups
  ("Browser, Search", "Tune Info, Engine, Output", …), each with All and its tabs, so any
  column, also a rearranged one, hides and shows as a whole. The theme token names for
  those buttons (sidebar.*) now colour the grip and the X.
- **Getting HVSC, three ways.** The first-start question and the HVSC window (titled
  "High Voltage SID Collection (HVSC)" now, as its File menu item) open with one
  sentence that recommends the latest HVSC, and then ask: *Download HVSC
  (recommended)*, or *I have SID files already*, which opens into *An HVSC folder* or
  *Other SID files: fetch only HVSC's song lengths and tune info*. The last one is new: about
  9 MB (Songlengths.md5, STIL.txt, BUGlist.txt) into flipSID's settings folder, with an
  optional folder of your own SID files, so tunes you have get their HVSC lengths and
  tune info without the 85 MB collection; it updates like the collection does. Only the
  chosen way shows its fields, so the dialog stays short. The release check comes last
  for a newcomer, and the update's explanation is one sentence. When a download
  finishes, the window closes and the status bar says so.
- **Old HVSC releases**: a collection before #68 (whose Songlengths.md5 flipSID needs)
  is refused with the update offered; #68–#84 get a note that flipSID is tested with #85.
- **settings.json says which flipSID wrote it** (`"app": "0.4.0"`); a file without it
  is 0.3.0's.
- **Tooltips wrap** at about 35 characters' worth of width instead of running in one line
  across the window (a tester's 1080p screenshot of the Just songs button's).
- **No row tooltip over an open menu**: a playlist or Liked Songs row's "title #N"
  tooltip came up over the row's context menu, under its submenu.
- **A playlist entry whose file isn't known is passed over** when the playlist moves on,
  by itself after a song or with Next/Previous, instead of stopping the playlist there
  (it only wrote a warning in the log). Double-clicking such an entry still says why it
  doesn't play.
- **The playlist follows playback**: when the playlist goes on to another song (on its
  own, or with Next or Previous), it scrolls so the song is in the middle of the list,
  also when its tab isn't in front (that tab scrolls when you come back to it). Not
  if you've just been using the list (the next song scrolls), except after Next or
  Previous, which always show the song. A song you double-click is left where it is.
  The selection stays where you put it, unless it was on the song that played: then it
  moves along with the music. Settings ▸ Playback ▸ Playlists turns it off.
- **Cmd/Ctrl+Left and Right** do what the top bar's Previous and Next do: the previous
  or next song of the playlist while it plays, else the subtune.
- Ctrl+arrows in a list no longer move a second cursor of their own.
- Next or Previous pressed again while a tune fades out before the change goes one
  subtune further each time, as in a playlist; it went to the same one.
- The Browser marks the song playing from a playlist or Liked Songs with a plain ▶ on
  its row (a subtune's under its tune), without the playing colour, which stays for what
  plays from the Browser itself. Before, an opened tune gave no hint which subtune played.
- **HardSID on a busy Mac, and when a display is plugged in**: playback on a HardSID no
  longer skips while other programs keep the processor busy, or when a display or a
  USB-C adapter is connected or disconnected. The wait between the player's writes to the
  unit could end over a quarter of a second late under load; now it ends on time. A load
  of many real-time threads, which ordinary programs don't make, can still win. The
  player's threads run with a real-time scheduling policy on macOS, which needs no
  administrator rights, and so does the clock that the HardSID follows when the computer
  plays no sound itself.
- **DOTT theme**: a fourth built-in theme, night blue with magenta controls and phosphor
  green digits, after a classic adventure game's title screen.
- **Themes colour the custom controls**: new tokens for the seek bar (its track, the
  played part and the knob, whose size and shape are metrics: round or square, or none),
  the unfilled heart, the volume sliders and Mute, the transport and play mode buttons as
  two groups, the side toggles, the Browser's gear, the playing row's background, and
  each text of the display on its own. A theme that doesn't set them looks as before.
- **Floating windows stand out**: Settings, the theme editor, the HVSC window and a panel
  dragged out of the dock get a border in the theme's accent, the front one brighter and
  with a drop shadow, so they no longer blend into the panels under them. Themes can
  colour the border and the shadow, or turn them off.
- **HardSID on a busy Windows machine**: playback on a HardSID no longer slows down or
  stutters while other programs keep the processor busy. The USB library's own thread,
  which every transfer to the unit waits for, ran at normal priority; it now runs at the
  highest. On Windows the player's threads also register as "Pro Audio" with the
  system's multimedia scheduler while a tune plays.
- **Playback on a busy Linux machine**: where the user's limits allow it (a `realtime` or
  `audio` group, as audio setups have), the player's threads and the audio device's run
  at real-time priority, or else at a raised one. A load of programs at a higher priority
  than flipSID's no longer makes the HardSID or the emulated sound skip.
- **Help > Playback Priority Help...** (Linux): whether your system lets flipSID's audio
  threads run at real-time priority, and the one-time setup that allows it, command by
  command for Arch, Debian and Ubuntu, Fedora, openSUSE and others. The log warns at
  startup when the priority is low.
- **Help > Report a Bug or Idea...**, the About window and the READMEs link to the
  project's work items page on GitLab (`/-/work_items`); the old `/-/issues` address
  answers 404 to visitors who are not signed in.

## 0.3.0 (2026-11-03)

The first public build: flipSID by Alumni, with builds at https://flipsid.thealumni.fi/.

- **Stock playlists**: a new settings folder starts with nine playlists of HVSC tunes:
  Epic C64 SID Collection, Sound Test SIDs, 10 Years HVSC and ZOO 2026's 2SID, bangers,
  chill, covers, games and grue. **Settings > Playback > Restore Stock Playlists** makes
  any you deleted again and adds back the songs they're missing, without duplicates.
- **Themes**: the Alumni theme has the Alumni logo as its banner, edge to edge (a theme
  can now say so in its `theme.json`, and the theme editor's Banner page has the
  checkbox). Basic Blue is now **Violet**; Paper and ZOO 2026 are gone, and settings that
  named them get the flipSID theme.
- **Banners in the settings folder**: flipSID's and Alumni's logos are copied to
  `banners/` there, to use with any theme. The banner picker opens there.
- **Edge-to-edge banners** no longer hide their top row under the menu bar's line in
  themes with framed controls, such as Alumni.
- **Mixer row** (Behringer X Air): a dB scale and the channel's level along the fader, a
  Fade out / Fade in button, and Fade out in the Output panel now switches the mixers'
  fades too.
- **Tune Info**: a PLAYING tag after the title replaces the Playing section, and the
  Header section is last.
- **About and Help**: About says flipSID is by Alumni and links to the website, to the
  GitLab issues for bugs and ideas, and to Finer Things Software, who kindly supported
  flipSID's development. **Help > Report a Bug or Idea…** opens the issues.
- Release packages no longer open with the private preview notice.

## 0.2.4 (2026-10-28)

Fade-outs, and a mixer that fades with them.

- **Fade out** (Output panel, on by default): tunes fade out over their last 3 s (at most a
  quarter of a short one), and over 0.5 s before another tune, subtune, Next, Previous or
  Stop you ask for while one plays; the change comes once the fade is heard. The volume
  stays as set. Settings > Playback has the times. A fade of 1 s or more says "fading out"
  on the display and in the status bar.
- **A Behringer X Air mixer** (Output devices > Add device > Mixer): its input channel's
  fader fades with the tunes and comes back up for the next one, so a HardSID's or an
  Ultimate's real SIDs fade too. The row shows the fader as the mixer has it, a Mute that
  only you change (the status bar warns while it's muted), and Manual control to set the
  fader yourself. Not yet tried on a real mixer.
- The display and the status bar no longer flicker "loading" or "Stopped" at every song
  change.

## 0.2.3 (2026-10-28)

A fix for sound cards with more than two outputs, and deleting your own tunes.

- **Sound cards with more than two outputs** (e.g. a MOTU M4) got the tune on a third
  output too, the left and right mixed together. Now only the first two get it, and the
  rest are silent. The log and the Output panel's tooltip say how many outputs the device
  has.
- **Subtune authors**: a subtune that STIL says is by someone else than the file's author
  shows that author, in the playlist, Liked Songs, the Browser's and Search's subtune rows
  and the display. E.g. Last_Ninja_Remix.sid's #1 is Anthony Lees's.
- **Move to Trash**: your own tunes (outside HVSC's MUSICIANS, GAMES and DEMOS) can be
  deleted from the disk from the Browser's, Search's and the playlist's menus, into the
  Trash or the Recycle Bin. It asks first, unless Shift is held. In the playlist it works
  on the whole selection and is worded apart from Remove, which only takes entries out.
- **Help > Open HVSC Folder** opens the collection's folder.

## 0.2.2 (2026-10-27)

HardSID on Windows, and long sets on any system.

- **The HardSID no longer stops after about 16 minutes** of a tune without a pause, seek
  or tune change (on every system). A unit that takes nothing for a second while a tune
  plays is now started again by itself, as a pause and play would, and the log says why.
- **Windows: a HardSID without the WinUSB driver** says so on its row ("the unit has no
  WinUSB driver") instead of "not connected", with **Fix...** to the Zadig steps, and
  opens by itself once Zadig is done. The Zadig link opens in the browser.
- **Windows: USB bandwidth.** A HardSID that Windows couldn't start because another USB
  device on its controller has the bandwidth (Code 10) says so, and to switch it off and
  on once that's free. A USB sound card refused because of a running HardSID is named in
  the Output panel. Both lead to the help's Dropouts page, which now names any device that
  streams (a second HardSID, a sound card, headset, microphone or webcam) and says to give
  two HardSIDs a USB controller or hub each.
- **Windows: a 1 ms timer while a HardSID plays**, kept with the window minimized.
- A refused open's reason shows after its **Fix...** button on every system, and an
  unticked entry's refused test says "Failed".
- **A playlist's total length** in its status row ("452 entries · 1 d 2 h 13 min 5 s"),
  by each entry's song length; entries without one are counted apart.

## 0.2.1 (2026-10-27)

Fixes for real SID chips, mostly on Linux.

- **Listening to a HardSID only uses no sound card**: with **Play through this computer**
  off in the Output panel and a HardSID ticked, flipSID keeps time without the sound card,
  so a USB sound card that drops out can't slow the HardSID down. The Output panel says
  so, and the dropout help gives it as a third fix.
- While the dropout warning is on, the log notes the sound card's dropouts once a minute
  instead of each time.
- **SID Chips defaults**: deleting a SID sets the defaults that chose it back to Auto, and
  settings that still name a deleted SID are mended when read. A chosen spare that isn't
  fitted shows as Auto, with a tooltip, instead of "Not fitted".
- The HardSID editor no longer has a leftover line about defaults.
- Package names carry the version only, such as `flipSID-0.2.1-linux-x86_64.zip`.

## 0.2.0 (2026-10-26)

A private preview, like 0.1.0.

**Real SID chips**

- **HardSID on Linux**: when the system refuses to open the unit, its row in the Output
  panel says "Failed" with a **Fix...** button. It opens **Help > HardSID USB Help...**,
  where each command needed is on its own line with a Copy button: one udev rule, given for
  distributions with and without systemd. Tested on Garuda (Arch Linux). The Linux package
  includes the rule as `70-hardsid.rules`.
- **Dropout warning**: when the computer's audio keeps dropping out, or a HardSID keeps
  running dry, the status bar says so. A click shows the likely cause and the fix: a USB
  sound card on the same USB controller as the HardSID 4U may not get enough bandwidth, so
  plug one of them in elsewhere, or the sound card into a USB 2.0 hub.
- **HardSID UPlay and Uno**: supported, untested. They are built from the reference code
  alone; reports are welcome.
- **Named SIDs**: give each chip a name and notes, choose the SIDs a tune, a subtune or a
  playlist entry plays on, and keep spare chips in the **SID Chips** window. Defaults per
  kind of tune (6581, 8580, 2SID, 3SID) are the collection's.
- **Several HardSID units**: each tune plays on the unit its SIDs are in.

**Playlists and Liked Songs**

- Colour markers on playlist entries and in the library.
- flipSID remembers where listening stopped in each playlist, and Play continues from
  there.
- No duplicate songs in playlists (a setting, on by default), with feedback.
- Playlist files are named after their playlists, and any file name in the playlists folder
  loads. **File > Reload Playlists from Disk**, and a playlist file changed outside flipSID
  is read again or asked about.
- Import and export flipSID's own `.json` playlists; an export leaves out the local files
  of HVSC tunes.
- Several likes at once keep their order, and drops land where they're shown. **Like N
  Subtunes** skips the short ones.
- Removing the playing entry lets the playlist go on after it.
- A playlist selects and scrolls to what was just added to it.
- When the collection's folder moves (settings copied to another computer, or HVSC put
  somewhere else), the playlists' and Liked Songs' file links follow it.

**Browsing and searching**

- Subtunes open under their tune in the Browser and in Search, with their STIL names,
  covers and artists.
- Search shows one row per tune, with a **Show duplicates** checkbox.
- Year and Size columns in the Browser, Search and playlists; the Browser sorts.
- The Browser can follow Search or playback (the gear menu), and **Cmd/Ctrl+B** shows the
  selected tune in the Browser and goes back again.
- Tune Info: click a value to search for it or copy it.
- Drag the playing song from the display to a playlist.

**Display and interface**

- The display's title spans the whole top row, and the subtune number sits by the author
  and release. Next on the last subtune and Previous on the first say so.
- Settings are on tabs in a resizable window.
- A banner image that can't be read shows a warning in the status bar; a click opens
  Settings at the banner.
- The Engine panel's Advanced values say they're experimental.

**Packages and building**

- The Linux package is built on Ubuntu 20.04 (`scripts/release-linux.sh`, in a Podman or
  Docker container) and runs on distributions with glibc 2.30 or newer: Ubuntu 20.04,
  Debian 11 and later.
- No C64 ROMs in the packages any more: set a folder with your own in **Settings > C64
  ROMs** (most tunes play without them).
- The libraries are fetched over HTTPS by default.
- No compiler or CMake warnings with GCC 16 and CMake 4.4.

**Fixes**

- Search no longer crashes when browsing results after the query changed.
- A HardSID whose open the system refused only said "failed" unless Test was pressed.

## 0.1.0 (2026-10-15)

The first private test release, for macOS, Windows and Linux.

**Playback**

- Three emulation engines, switchable per tune: reSIDfp (the default), classic reSID 1.0,
  and Antti Lankila's original resid-fp with the community's measured filter curve presets.
- Real SID chips: Ultimate devices (1541 Ultimate-II+, Ultimate 64) over the network, and
  the HardSID 4U over USB, with a socket per SID for 2SID tunes and mixed chip models.
- Song ends from the song lengths, with silence detection and a play forever mode; seeking,
  subtunes, and a subtune from the file name (`Commando.3.sid`).
- Graphs of the filter curves, to compare chips and presets.

**Library**

- Browses and searches the High Voltage SID Collection: title, author, released, path,
  STIL and the BUGlist, with filters and sortable columns.
- Downloads HVSC on the first start, and updates it to a new release in place, keeping your
  own folders beside it. An optional weekly check says when a new release is out.
- Song lengths from `Songlengths.md5`, with your own lengths on top.
- Works without HVSC too, or with only `Songlengths.md5` and `STIL.txt`: open or drop any
  `.sid` file.

**Profiles and playlists**

- SID profiles: one complete sound each (engine, chip model, filter and more). A tune gets
  its profile from its chip, and the chip or the profile can be overridden per tune or per
  playlist entry.
- Several playlists in tabs, with drag and drop, play modes (repeat, shuffle), a filter,
  Liked Songs, and M3U import and export.
- Tunes are identified by their HVSC MD5, so playlists survive a moved or updated
  collection.

**Interface**

- A dense, dockable workspace: Browser, Search, Playlist, Tune Info, Engine and Output.
- Themes with an editor, and your own banner image.
- GPU rendering with OpenGL 3.3, drawing only when something changes.
