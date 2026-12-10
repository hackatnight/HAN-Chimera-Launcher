# H@N-Chimera

Launcher firmware **0.43.0-hn1** for the Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3 (480x800): an app launcher that
loads relocatable apps from the SD card, with a set of emulators built on one shared front end. It is based on
Gil Tal's [ESP32_P4_Launcher](https://github.com/giltal/ESP32_P4_Launcher) 0.43.0; the other boards that
launcher supports build from this tree too.

## Layout
- `launcher/`, `components/`, `papp-sdk/`, `docs/`, `SDcard/`: the launcher, the app SDK and the starter SD card
  (see `docs/UPSTREAM_README.md`, the original launcher README, and `docs/ARCHITECTURE.md`).
- `boards/waveshare_p4_43` (ESP32-P4 chip v1.x) and `boards/waveshare_p4_43_v3` (chip v3.x): the Waveshare 4.3" board.
- `apps/hn_*`: emulator apps on `shared/frontend`; `shared/cores`: their emulator cores, each with its licence
  and a note on where it came from.
- `apps/` (others): the launcher's own apps and demos.

## Emulators
| App | System | Core |
|---|---|---|
| hn_nes | NES / Famicom | nofrendo |
| hn_gb, hn_gbc | Game Boy / Color | gnuboy |
| hn_sms, hn_gg, hn_col | Master System, Game Gear, ColecoVision | SMS Plus |
| hn_genesis | Genesis / Mega Drive | Gwenesis |
| hn_snes | Super Nintendo | Snes9x (2005) |
| hn_pce | PC Engine / TurboGrafx-16 | HuExpress |
| hn_gba | Game Boy Advance | gpSP |
| hn_lynx | Atari Lynx | Handy |
| hn_a26 | Atari 2600 | Stella |
| hn_a78 | Atari 7800 | ProSystem |
| hn_a800 | Atari 800 / XL / XE / 5200 | atari800 |
| hn_neogeo | Neo Geo | gngeo |
| hn_zx | ZX Spectrum 48 / 128 / +3 | Fuse |
| hn_vb | Virtual Boy | Beetle VB (Mednafen) |
| hn_psx | PlayStation | PCSX-ReARMed |
| hn_nds | Nintendo DS (experimental) | melonDS |

No games, BIOS or firmware files are included: use your own dumps.

## Building
ESP-IDF v5.5.6.
- Launcher: `cd launcher` then `idf.py -B build_waveshare_p4_43_v3 -DLX_BOARD=waveshare_p4_43_v3 build`
  (`waveshare_p4_43` for a v1.x chip).
- Apps: `python apps/build_all.py` (or `python apps/<app>/build.py`), with the ESP-IDF RISC-V toolchain on PATH.
  Copy `build/apps/<app>/<app>.papp` to `/sd/apps/<app>/` on the card.

Ready-built apps are on the [Releases](../../releases) page.

## Online update and Store
No download source is built in: set `LX_UPDATE_MANIFEST_URL` / `LX_APP_CATALOGUE_URL` in
`components/lx_common/include/lx_common.h`, or put one URL in `/sd/update/ota_url.txt` /
`/sd/update/apps_url.txt` on the SD card.

## Licences and credits
- Launcher: MIT, Gil Tal (`LICENSE`); the H@N-Chimera additions to it are under the same licence.
- Emulator cores keep their own licences, in their folders under `shared/cores`: nofrendo, gnuboy, gpSP, Fuse,
  atari800, Beetle VB, melonDS, PCSX-ReARMed, Stella, Gwenesis, ProSystem and Snes9x are GPL (Snes9x also has its
  own non-commercial terms); see each folder for Handy, HuExpress, SMS Plus and gngeo. The emulator apps
  (`apps/hn_*`, `shared/frontend`, `shared/platform`) that link a GPL core are distributed under that core's GPL.
