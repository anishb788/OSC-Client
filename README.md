# OpenShop

A modern homebrew browser for the Wii, inspired by the Wii Shop Channel's look and feel.
It's an **Open Shop Channel client**: the app catalog comes from the
[Open Shop Channel](https://oscwii.org) repository.

Status: **Milestone 3 (installing apps)**. OpenShop loads the real catalog from the Open Shop Channel, shows real app
icons, caches both on the SD card and keeps working offline from that cache. It can now **download, install, update and
delete apps** on the SD card or a USB drive, with a download queue, an installed-apps list and a record of everything it
installs. The M3 checks that need a real console (USB on a Wii, vWii, Wii mini, the power button) are still to be done;
see the hardware list in `.claude/epics/m3-app-installation/epic.md`.

The catalog, icons and app archives come from `http://hbb1.oscwii.org` over **plain HTTP**. Every request identifies itself with the
User-Agent `OpenShop/<version> (Nintendo Wii; Open Shop Channel client)` (`Linux;` on PC). Each archive is checked against the size and
MD5 the catalog gives; the MD5 detects a damaged or truncated download, it does not protect against someone altering it on the way.

## Features so far

- Shop-style UI: white surfaces, light-blue accents, rounded pill buttons, fade-through-white
  transitions, hover sounds, Wii Remote pointer cursor. Sounds are synthesized in code. Artwork is drawn in code,
  except the button glyphs, made by the project owner, and the pointer and B button images, which are from Wii Homebrew
  Cursors by drmr and are used for both the cursor and their glyphs (see Credits). No Nintendo assets are used.
- **Live catalog** at startup, cached on the SD card (1 hour before it is fetched again). Without
  network, the cached catalog is shown with an "Offline" indicator and its date; without a cache either,
  an error screen offers Retry and Exit.
- **Refresh** button in the top bar: goes back to a loading screen, re-fetches the catalog and lands on
  Home. If it fails, the previous catalog is kept and a "Couldn't refresh" message gives the reason.
  Press B to cancel. A Refresh within 60 s of the last successful fetch only rebuilds Home.
- Real 128x48 icons, loaded as they come into view and cached on the SD card.
- Japanese and other text the built-in font lacks is drawn with `fonts/fallback.ttf`. Characters neither has, such as Korean and emoji,
  show as boxes. Without the file they all show as boxes.
- Home: featured app, category tiles, Popular and Newest.
- Paged app lists with Popular / Newest / A–Z sorting.
- App details: version, release date, downloads, supported consoles and controllers,
  warnings for apps that modify NAND, and a scrollable description.
- **Search** across name, author, slug and description, using an on-screen keyboard or a USB keyboard.
- **Custom background music**: put `bgm.mp3` (or `bgm.ogg`) in the app folder
  (`sd:/apps/OpenShop/bgm.mp3`), or more `.mp3` / `.ogg` tracks in its `music/`
  folder. The **Music**
  screen (Settings, then Music) has previous, play or stop and next, a play-mode button, a track list, and
  volume sliders for music and sound effects. The 1 button (F2 on PC) plays or stops anywhere.
  Each track is loaded into memory before it plays, so it must be 16 MB or
  smaller. A larger file still plays, but straight from the SD card, which can
  crackle while an app downloads or unpacks.
- 4:3 and 16:9 layouts, following the console's widescreen setting.
- **Download and install** (M3): the **Download** button on an app's page queues it. The archive is downloaded, its size and
  MD5 are checked, it is unpacked into a staging folder and then moved into `apps/<folder>` on the chosen device, with a record
  of every file and folder OpenShop created (`apps/OpenShop/installed/<slug>.json`). An interrupted install (power cut, reset)
  is finished or undone at the next start. Installing over an app you copied by hand is an update: the files the archive
  ships are replaced and everything else in the folder (saves, settings) is kept.
- **Update** and **Update all**: an installed app with a newer version shows **Update to v...**; My apps lists them all
  and **Update all (N)** queues them in one go.
- **Delete** on an app's page: asks what to remove. *Only what OpenShop installed* removes the files and folders it recorded
  and keeps everything you added; *Everything in the app's folder* (offered only when the folder is clearly this app's and no
  other app uses it) removes the whole folder. Files another installed app also uses are never removed.
- **Questions before anything unusual**: apps that write to the Wii's internal memory (WRITES_TO_NAND) or are marked deprecated,
  an archive that adds a top-level folder the shop did not list ("Add a new folder?"), a folder that belongs to a different app
  ("Replace the existing folder?"), and apps not made for your console ("Not made for this console" with a "Download anyway"
  button) each ask first, with Cancel as the default.
- **Downloads screen** (the Downloads button in the top bar, with a progress strip, a count badge and a failure badge): NOW,
  UP NEXT and FINISHED. Cancel a running download, Remove one that is waiting, Retry a failed one, Clear finished. Open a
  failed row for the full reason.
- **My apps** (Home tile, with an "N updates" badge): the *Updates* and *All installed* toggles, UP TO DATE rows, and a
  *Not in the Open Shop Channel catalog* section for folders OpenShop does not know (they can be deleted too).
- **Toasts**: a small pill above the bottom bar says when an install, update or delete finished or failed. It never takes
  input and waits behind dialogs.
- **Leaving during downloads**: choosing Exit (in the HOME Menu or on Home) or closing the window asks "Downloads are in
  progress. Stop them and exit?"; a commit that is already moving files is allowed to finish first. The console's Reset and
  Power buttons do the same without a question.

## Controls

| Wii Remote / Classic | PC build | Action |
|---|---|---|
| Point + A | Mouse + left click | Select |
| D-pad | Arrow keys | Move focus |
| B | Esc / right click | Back |
| + / − | PageDown / PageUp | Next / previous page, scroll the description |
| HOME | F1 | Open or close the HOME Menu (its Exit button asks first) |
| 1 | F2 | Play or stop music |

### Where apps are installed ("Show apps on")

**Show apps on** is *SD card* or *USB drive*. Installing, updating, deleting and the My apps list all work on that one device;
there is no per-download choice. **The default is the SD card, or the USB drive when there is no SD card**, whichever device
OpenShop was started from. The **Show apps on** row in Settings, directly under Music, overrides that: it flips at
once, saves, re-scans the new device, and is greyed out while a download is queued or running. The choice is kept as the line
`appsDevice=sd` or `appsDevice=usb` in `settings.ini` next to the app (so if both devices hold a copy of OpenShop, each
remembers its own). The dev option `--appsdevice` forces a device for one run. An `appsdevice.ini` left by an earlier version is
moved into `settings.ini` on the next start and removed.

Two switches under **Catalog** in Settings, both on by default, leave apps out of browsing (Home's featured card and counts, lists
and Search): **Show deprecated apps** (`showDeprecated`) and **Show apps for other consoles** (`showUnsupported`). A change
takes effect when you leave Settings, without reloading the catalog. My apps and Downloads always list installed apps.

The rules at start-up:

| Saved | SD card | USB drive | Used this session |
|---|---|---|---|
| SD or nothing | present | any | SD card |
| USB | any | present | USB drive |
| USB | present | missing | **SD card** (the saved choice stays USB; a toast says "No USB drive found, showing apps on the SD card") |
| any | missing | present | **USB drive** (a Wii mini has no SD slot) |
| any | missing | missing | none: installs say "No SD card or USB drive found" |

The start-up choice is made once, from the drives mounted at that moment (a drive plugged in later is noticed at the next start).
You can switch in Settings at any time except while a download is queued or running ("Finish or cancel downloads first"). Each device keeps its own records in `<device>:/apps/OpenShop/installed/`, so a record never claims files on the other one.

## Development

```
./dev watch              # Wii build in Dolphin, rebuilt and relaunched on every save
./dev watch-pc           # native Linux build, the fastest way to iterate on UI
./dev run --screen detail   # start on a screen: home, search, list, detail, detail:<slug>, downloads, myapps, settings, music, musicpicker, dialog
./dev pc --mock --offline --refresh   # dev options (see the header of ./dev)
./dev run --install TinyLoad --perf   # queue a real install of one app, with frame-time and heap logging
./dev package            # dist/OpenShop-<version>.zip for the Homebrew Channel (refuses a work tree with uncommitted changes)
./dev package --dev      # the same for a dirty tree: dist/OpenShop-<version>-dev.zip, marked "DEV PACKAGE - NOT A RELEASE" in SOURCE.txt
./dev source [--dev]     # print the SOURCE.txt that package would write
./dev build              # Wii build only (add WERROR=1 to fail on warnings, DEBUGTOOLS=1 for the hardware test build)
./dev wiiload            # send the .dol to a real Wii running HBC (WIILOAD=tcp:<wii-ip>)
./dev clean | headers | shell
```

### Dev options

`run`, `watch`, `pc` and `watch-pc` take these before any other argument (the header of `./dev` is the
reference):

| Option | Effect |
|---|---|
| `--screen <home\|search\|list\|detail\|downloads\|myapps\|settings\|music\|musicpicker\|dialog>` | open that screen after the startup load (a Refresh always ends on Home) |
| `--mock` | use the compiled-in mock catalog: no network, no SD cache, placeholder icons |
| `--offline` | use the SD cache only, no network |
| `--refresh` | ignore the cache TTL and fetch now |
| `--fail[=startup\|refresh\|both\|none]` | make the startup load fail (error screen, Retry works) and/or every Refresh fail ("Couldn't refresh"); plain `--fail` = startup |
| `--topbar all` | preview every top-bar button (Downloads, Refresh, Settings, with a fake progress strip and badge) |
| `--mockdelay <ms>` | how long the mock load takes (default 300) |
| `--ratelimit <s>` | Refresh rate limit (default 60, 0 = off) |
| `--cachettl <s>` | catalog cache TTL instead of 1 h (0 = always stale) |
| `--api <url>` | catalog API base instead of `http://hbb1.oscwii.org/api/v4` |
| `--icons <url>` | fetch icons from `<url>/<slug>/icon.png` (a local test server) |
| `--autorefresh <ms>` | press Refresh by itself that long after Home appears |
| `--perf` | log draw / present / frame times and the texture count every 120 frames; and, for every stretch with a download or other job in line, one summary line: worst frame (unclamped), frames over 50 and 100 ms, heap in use at start / peak / end, highest Text and icon texture counts (`perf: job window closed ...`) |
| `--install <slug>` | queue a real Install (or Update, if the app is already there) for that app once the catalog is in; small test apps: `TinyLoad`, `Eject_DVD`, `SensorMii` |
| `--appsdevice sd\|usb`, `--appsdeviceswap` | force "Show apps on" for this session (never saved), or switch to the other device once after the first scan |
| `--devjobs <n>`, `--devjobms <ms>`, `--devjobfail`, `--devjobslug <slug>` | queue n fake jobs that only wait (no network or disk), to see the queue, the Downloads screen and the toasts |
| `--tilt <deg>` | DEBUGTOOLS: the Remote's roll reads as this angle (positive = clockwise), to see the tilted hand without a Remote |
| `--devtoast <list>` | show toasts with no job behind them (`installed,updated,deleted,failed,notice,...`) |
| `--lang <code>` | use the texts from `apps/OpenShop/lang/<code>.ini` on the card (English for every key the file lacks; put the file there yourself). PC: the same as `OPENSHOP_LANG=<code>`. Wii: DEBUGTOOLS build only; a release build follows the console's language setting, so testers can also just put `lang/<code>.ini` in the app folder |
| `--console wii\|vwii\|wii_mini` | pretend to be that console (DEBUGTOOLS build): the "Not made for this console" warnings |
| `--delete <slug>[:installed\|everything\|whole]`, `--updateall`, `--deletestepms`, `--deleteabort` | DEBUGTOOLS: queue what the Delete dialogs or "Update all" would, without clicking; pause after each removal step, or exit at once after step n like a power cut |
| `--quitafter`, `--closeafter`, `--resetafter`, `--poweroffafter`, `--triggerat` | DEBUGTOOLS: press HOME / close / Reset / Power by itself, optionally when a job reaches a stage |
| `--exitcancel <at>,<hold>` | DEBUGTOOLS: open the exit question by itself and Cancel it, on a throwaway card with the mock catalog |
| `--stepms <ms>`, `--audiobuf <frames>` | how long the install worker extracts per slice (default 12) and SDL_mixer's buffer (default 1024): knobs for frame time and music while a big app is extracted |
| `--heapprobe`, `--stackprobe`, `--commitprobe cap\|flush`, `--claimprobe` | one-off Wii measurements (heap layout, worker stack, a worst-case update commit, staging claims) |
| `--nettest <script>`, `--nettestbg <url>`, `--nettestquit` | dev-only network self-test (syntax in `src/net/NetSelfTest.h`) |

On PC they reach the app as `OPENSHOP_*` environment variables (`OPENSHOP_MOCK`, `OPENSHOP_API`, ...). On
the Wii build, which can't see environment variables, `./dev` writes them as `key=value` lines to
`sd:/apps/OpenShop/devstart` (`screen=detail`, `mock=1`, ...) before launching Dolphin. A real Wii reads
the same file, so **delete `devstart`** from the SD card when you're done testing, or the app keeps using those options.

### Testing

- **Host tests:** `make -f Makefile.pc test` builds and runs every test (HTTP parsing and transfer, the
  worker, OSC API parsing, the catalog cache, icons, layouts, search). Add `WERROR=1` to fail on warnings and
  `SAN=1` for AddressSanitizer and UBSan. The network tests talk to a loopback server inside the test
  binaries, so no internet access is needed.
- **Test server:** `tools/http_test_server.py` (stdlib Python) serves the endpoints the network layer is
  checked against: fixed and chunked bodies, redirects, a stalled response, junk JSON,
  a slow download, and `/headers`, which echoes the request head so the User-Agent can be checked. Point the app at it
  with `./dev pc --api http://127.0.0.1:<port>/api/v4` (catalog requests then reach its `/headers`-style logging); it logs every request head to stderr.
- **Debug build for real hardware:** `./dev build DEBUGTOOLS=1` (switching between debug and normal rebuilds by itself; `./dev package` always makes a clean release build) builds an
  on-screen network test bench. Every log line goes to the screen and to
  `sd:/apps/OpenShop/debuglog.txt`, and per-test logs next to it. Don't ship this build.
- **Dolphin networking:** Dolphin emulates the Wii's network stack, so the app's libogc `net_*` code runs
  as it does on a console, using the host's connection. To test the offline paths, use `--offline` or
  `--fail`, or disconnect the host from the network; to test the error screen with no cache, move
  `sdcard/apps/OpenShop/cache/` away first. Dolphin only writes the virtual SD back on a clean shutdown (see
  below), so the cache written during a session is there after `./dev` stops it. Real-Wii results
  (load time, Wi-Fi behaviour) can't be reproduced in Dolphin.

- **USB testing:** Dolphin has **no USB mass storage**, so the USB path of "Show apps on" can only be tried on the PC build
  (a `./usbdrive` folder next to `./sdcard` is the USB drive: `./dev pc --appsdevice usb`, `--appsdeviceswap`) and on a real
  console. Everything about it that does not touch the hardware (device choice and fallback, per-device records, recovery of a
  journal on the other device) is covered by the host tests with two temp roots. Real-console checks still open: USB on a Wii
  (HBC listing, mount, free space on a large drive), vWii, Wii mini, the Power button.
- **Dolphin SD size:** Dolphin's virtual SD card is a raw FAT image (`.dolphin/dolphin-sd.raw`). A big app needs room for the
  archive and its extracted files side by side while it installs (about 300 MB for `mame4wii`, whose archive is ~79 MB and which
  declares ~205 MB), so `./dev run --install mame4wii` warns when the image is under 400 MB. Delete the file so Dolphin makes
  a new one, or enlarge the card in Dolphin's Wii settings.
- **Measuring a large install:** `./dev run --install mame4wii --perf` logs, when the job ends, one `perf: job window closed ...`
  line (worst frame, frames over 50 / 100 ms, heap in use at start / peak / end, Text and icon texture counts) and the usual
  120-frame `perf:` lines. `--stepms` and `--audiobuf` change the extraction slice and the music buffer to try against stutter.
- **Source checks:** `tools/licence_check.py` (every library in the Wii link map is named in a section title or summary row of the notices and nothing outside the image was
  linked), `tools/spdx_check.sh` (every file added since M2 has its SPDX header), `tools/wording_check.py` (no "secure" /
  "verified" / "safe" wording in the string literals of `src/install`, `src/ui`, `src/screens`, `App.cpp` and `net/Sinks.cpp`, headers included;
  a short allowlist in the script names the few non-UI strings; also run by `make -f Makefile.pc test`), `tools/source_check.sh` (the
  SOURCE.txt rules), `tools/refresh_survival_check.sh` (a catalog Refresh never harms running jobs; ASan).
- **Toolchain:** the official `devkitpro/devkitppc` container via podman. A native devkitPro
  install is used instead when `$DEVKITPPC` is set.
- **PC build:** needs `sudo apt install libsdl2-dev libsdl2-ttf-dev libsdl2-mixer-dev libsdl2-image-dev libjansson-dev libzip-dev zlib1g-dev`
  (plus `python3` for the test server). The Wii build needs nothing beyond the `devkitpro/devkitppc` image: SDL2,
  SDL2_ttf, SDL2_mixer, SDL2_image, jansson, libpng, zlib, bzip2 and libzip (`ppc-libzip`, linked as
  `-lzip -lbz2 -lz`, no lzma or zstd) are already in it. The PC build links libzip dynamically.
- **Test container:** the host-side tests are run in a local `openshop-uitest` image (Debian trixie plus the PC build
  packages above, including `libzip-dev`), defined in `tools/uitest.Containerfile`
  (`podman build -t openshop-uitest -f tools/uitest.Containerfile tools`). A new PC dependency goes there as well as
  in the apt line above.
- **Archives and MD5:** archives come over plain http, so the MD5 from the catalog only detects corruption (truncation,
  bad bytes), not tampering. The MD5 code is the public-domain `src/third_party/md5/`.
- **Dolphin SD card:** Dolphin's virtual SD card is synced with `./sdcard`, which is
  git-ignored. The app reads `sdcard/apps/OpenShop/` both in Dolphin and in the PC build.
  Dolphin only writes the virtual SD back to `./sdcard` when emulation shuts down cleanly,
  so `./dev` stops it with one SIGINT and waits (up to `DOLPHIN_STOP_TIMEOUT`, default 10 s)
  instead of killing it; a forced kill prints a warning that the session's SD writes are lost.
  The real folder is `.dolphin/sdcard` and `./sdcard` is a symlink to it (`./dev` sets this up
  and moves an old real `./sdcard` over). The Flatpak gets write access to `.dolphin/` only,
  because the sync renames the sync folder, which needs a writable parent.
- **Checks:** `./dev build WERROR=1` / `make -f Makefile.pc WERROR=1` turn warnings into errors.
  `make -f Makefile.pc SAN=1 test` builds the tests (and plain `SAN=1` the app, in `build-pc-san/`)
  with AddressSanitizer and UBSan.
- **Logging:** `LOG(...)` from `src/core/Log.h` prints to the terminal running `./dev`.
- **Editor setup:** run `./dev headers` once for VS Code IntelliSense.

### SD card layout

Everything lives in `sd:/apps/OpenShop/` (`sdcard/apps/OpenShop/` in Dolphin and on PC; `OPENSHOP_DATA` overrides it on PC):

```
boot.dol, meta.xml             the Homebrew Channel package (./dev package); an icon.png is optional and not yet provided
LICENCES/                      OpenShop-GPL-3.0-or-later.txt, OFL-1.1.txt (the font), THIRD_PARTY_NOTICES.txt (the linked libraries and the cursors)
fonts/fallback.ttf             M PLUS Rounded 1c Medium (SIL OFL 1.1): Japanese and other characters the built-in font lacks
SOURCE.txt                     where the source of this boot.dol is
settings.ini                   the saved choices: version, musicOn (play or stop; 1 / F2 does the same), musicVolume and sfxVolume (0 to 10, default 10), musicTrack (the chosen track), playMode (one, inorder or shuffle), checkDownloads, showDeprecated, showUnsupported and appsDevice ("Show apps on": sd or usb, present once chosen); appsDevice is saved as soon as the row flips, the rest when you leave; never written on a launch that changes nothing
bgm.mp3 or bgm.ogg             optional background music (you provide it; 16 MB or smaller is loaded into memory, a larger file plays from the SD card and can crackle during downloads)
music/                         more .mp3 / .ogg tracks, played after bgm (at most 200 listed); README.txt explains the folder
cache/
  cache.json                   manifest: format, base URL, fetch time (the commit point of a cache write)
  contents.<n>.json, information.<n>.json, featured.<n>.json   the catalog as the API sent it
  icons/<slug>.png             downloaded app icons
devstart                       dev options for the Wii build (dev only, delete after testing)
debuglog.txt, nettest.txt      only written by the DEBUGTOOLS / --nettest builds
```

Installing adds, on the device apps go to (`<device>:/apps/OpenShop/` on the SD card or the USB drive; the app itself may run from the other one):

```
installed/<slug>.json          what OpenShop installed for that app (files, folders it created) and how to take it out again
installed/.journal             only while an install or update is moving files: the plan that start-up recovery finishes or undoes
staging/<job>/                 a download and its unpacked files while a job runs; leftovers are removed at the next start
```

The apps themselves go to `<device>:/apps/<folder>` (and, for the few apps whose archive says so, other top-level folders).
A normal launch without installs writes only inside `cache/`. A corrupt or truncated cache is detected, ignored and replaced.
Deleting `cache/` is always safe. **Don't delete `installed/` by hand**: without it OpenShop no longer knows which files it put on the card.

### Layout

```
src/
  App.*            screen stack, transitions, dialogs, main loop
  core/            shared types, input, logging, dev options (DevOptions), SD file helpers (FileUtil)
  platform/        Wii (WPAD/IR, SD paths) vs. PC (SDL mouse/keyboard)
  gfx/             renderer helpers (AA rounded rects, SDF icons, cursor), text cache, theme
  ui/              immediate-mode UI: focus, pointer + D-pad spatial navigation, widgets, toasts
  screens/         Loading, Home, List, Detail, Search, Downloads, My apps
  install/         the installer: pre-flight, download with size and MD5 check, validated unpacking (libzip), commit with journal and
                   recovery, records, the job queue and its worker thread, delete, the installed-apps scan, user-facing texts
  third_party/     vendored sources with their licences (md5)
  catalog/         app model, search/sort, OSC API parsing, SD cache, loaders, mock data (tools/gen_mock_catalog.py)
  net/             HTTP client (Wii and POSIX sockets), the one cooperative network worker, test hooks
  audio/           SDL_mixer: synthesized UI sounds, user background music
assets/fonts/      M PLUS Rounded 1c: the Latin subsets built in, and the whole Medium in fallback/ (SIL OFL 1.1, see OFL.txt)
```

## Roadmap

1. **Foundation (done):** the UI, navigation, input and the mock catalog.
2. **Live catalog (done):** `hbb1.oscwii.org/api/v4`, real icons, offline cache, Refresh.
3. **Installing (done, real-console checks open):** download queue, size and MD5 check, extract to SD or USB, detect installed apps
   and updates, update, delete.
4. **Polish:** settings, GameCube controller support.

## Source

OpenShop is free software (GPL-3.0-or-later). Its source lives at <https://github.com/anishb788/OSC-Client> (the `origin` remote of
this checkout). Every release zip made by `./dev package` has a `SOURCE.txt` in the app folder with that URL and the exact commit (and tag) the
`boot.dol` was built from, so the code you run can be found, read and rebuilt (`./dev package` in a checkout of that commit). `./dev
package` refuses to make a release from a work tree with uncommitted changes, from a commit that is on no remote-tracking branch (push it
first), or when `origin` is not an http(s) URL; `./dev package --dev` makes a clearly marked `OpenShop-<version>-dev.zip` instead. Vendored sources keep their licence texts (`src/third_party/md5/`), and `THIRD_PARTY_NOTICES.txt` lists
every library the Wii build links and where its licence comes from.

## Credits

App catalog and metadata: the Open Shop Channel, the Open Shop Channel Team and Repository Manager. OpenShop follows the
[OSC API usage guidelines](https://oscwii.org): every request identifies itself with the User-Agent above, the app
credits the Open Shop Channel, the OSC Team and Repository Manager on its loading screen and on Home, it describes itself
as an "Open Shop Channel client", and it is free software that neither mirrors oscwii.org's library under another name
nor carries ads or a price.
Font: M PLUS Rounded 1c by the M+ FONTS Project (SIL Open Font License 1.1, `assets/fonts/OFL.txt`). The release package also has its whole
Medium weight as `fonts/fallback.ttf`.

Cursors: Wii Homebrew Cursors 1.1a by drmr, https://www.wiibrew.org/wiki/Wii_Homebrew_Cursors (public domain, see
`assets/cursors/README.txt`).

OpenShop isn't affiliated with or endorsed by the Open Shop Channel. The Wii build statically links SDL2,
SDL2_ttf, SDL2_image, SDL2_mixer, FreeType, HarfBuzz, libpng, zlib, bzip2, Brotli, libogg, Opus, opusfile,
libmodplug, jansson, libzip, a vendored public-domain MD5, and from devkitPro libogc, libfat, wiiuse, bte (lwBT), libwiikeyboard, aesnd, newlib,
libstdc++ and libgcc. `THIRD_PARTY_NOTICES.txt`, which `./dev package` copies into the `LICENCES` folder, says for each of them
where its licence text or notice comes from. libogc's LICENSE covers only libogc; for libfat, wiiuse and aesnd the
devkitPPC image ships no licence text, and the notice file says so. libstdc++ and libgcc are GPLv3 with the GCC Runtime
Library Exception.

Portions of this software are copyright (c) The FreeType Project (www.freetype.org). All rights reserved.

## Licence

OpenShop is free software. SPDX-License-Identifier: GPL-3.0-or-later

This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later
version.

This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied
warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with this program (the file `LICENSE`). If not,
see <https://www.gnu.org/licenses/>.

The libraries it links keep their own licences (`THIRD_PARTY_NOTICES.txt`); the fonts are under the SIL OFL 1.1 and the cursor
images are in the public domain.
