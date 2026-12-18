# SpoolDial

Firmware for an M5Stack Dial (K130 v1.1) filament spool station: reads and writes OpenSpool NFC tags
(the format multiACE / ACE 2 Pro reads), weighs spools on an M5 Mini Scales unit, and links spools
to Spoolman over Wi-Fi.

## Install
- **First time / USB:** flash `SpoolDial-merged.bin` from the latest release at offset 0x0
  (it holds the 8 MB partition table with two app slots for over-the-air updates).
- **After that:** the Dial updates itself from this repo's releases.

## Printed station
STL files for the station (v14), assembly notes and screw sizes: [`hardware/`](hardware/README.md).

## Versions and channels
- **1.x** (now): beta, published as GitHub **pre-releases** from 1.9.0. Later betas are tagged like
  `v2.1.0-beta.1`.
- **2.0.0** is, for now, a placeholder in `StandBy/`: an animated "Please stand by" test card that
  says SpoolDial is still in beta. Hold the dial for its settings (Auto update, Beta updates);
  turning Beta updates on installs the newest beta. It also has a few channels to flip through with
  the dial (1-20), with a few surprises. It shares the Dial's saved settings and Wi-Fi.
- The early v1.6.0-v1.8.2 went out as normal releases; they count as betas.

## Updates
- Settings > Updates > Auto update: **Daily** (default) or **Off**.
- Settings > Updates > **Beta updates** (also on the web page, Updates section):
  - **Off** (default): follows full releases only (`releases/latest`) - for now the 2.0 stand-by.
  - **On**: follows the newest pre-release (beta). Turning it on asks for confirmation, then
    installs the newest beta at once.
  - Turning it off asks for confirmation, then installs the newest full release at once.
- Check now (Dial) or "Check for update now" (web page) checks at once.
- Updates install `SpoolDial.bin` over HTTPS (certificates checked against `SpoolDial/ca_bundle.h`).

## Releasing
1. Bump `FW_VERSION` in `SpoolDial/SpoolDial_main.cpp` (betas: `1.9.2`, ...) or in
   `StandBy/StandBy_main.cpp`.
2. Commit and push to `main`.
3. The `release` workflow sees a version with no release yet, builds it, and publishes release
   `vX.Y.Z` with `SpoolDial.bin` + `SpoolDial-merged.bin` (it creates the tag itself), as a
   pre-release for betas and as the latest release otherwise.
   (`ca_bundle.h` lives in `SpoolDial/`; the workflow copies it into `StandBy/` for the build.)

## Default Wi-Fi
Copy `SpoolDial/secrets.example.h` to `SpoolDial/secrets.h` (git-ignored) for a local build with a
default network. Release builds have none; the network is saved on the Dial once set, and kept
across updates.

## Settings survive updates
Settings live in the Dial's NVS area, which over-the-air updates (and installing `SpoolDial.bin`
from the web page) never touch. Flashing `SpoolDial-merged.bin` over USB rewrites the whole flash
and erases them, so download a backup first (web page > Updates & maintenance), or flash only
`SpoolDial.bin` at offset 0x10000.

## Web page
Open the Dial's IP (Settings > Wi-Fi > Status) or http://NAME.local. Sections: live control (see and
set the selection, read/write tags, Spoolman actions), Wi-Fi, screen, sound, device name, defaults,
tags, scale (+ calibration), Spoolman, lists (materials, brands with empty-spool weights, colours,
locations), security (page password, phone-setup password), updates & maintenance (update check,
firmware upload, settings backup/restore, restart, factory reset). Backups leave passwords out.
