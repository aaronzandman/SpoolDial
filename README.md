# SpoolDial

Firmware for an M5Stack Dial (K130 v1.1) filament spool station: reads and writes OpenSpool NFC tags
(the format multiACE / ACE 2 Pro reads), weighs spools on an M5 Mini Scales unit, and links spools
to Spoolman over Wi-Fi.

## Install
- **First time / USB:** flash `SpoolDial-merged.bin` from the latest release at offset 0x0
  (it holds the 8 MB partition table with two app slots for over-the-air updates).
- **After that:** the Dial updates itself from this repo's releases.

## Versions and channels
- **1.x** (now): beta. **2.0.0** will be the first release candidate.
- After 2.0, betas of the next version are tagged like `v2.1.0-beta.1`.
- New 1.x and `-beta` versions are published as GitHub **pre-releases**; plain versions from 2.0.0 up
  are full **releases**. The early v1.6.0-v1.8.2 went out as normal releases; the Dial still treats
  them as betas.

## Updates
- Settings > Updates > Auto update: **Daily** (default) or **Off**.
- Settings > Updates > **Beta updates** (also on the web page, Updates section):
  - **Off** (default): follows full releases only (`releases/latest`).
  - **On**: follows the newest release of any kind, betas included. Turning it on asks for
    confirmation, then installs the newest beta at once.
  - Turning it off at any time installs the newest full release at once, even if that is an older
    version than the beta. Before 2.0.0 exists there is no release to go back to, so the Dial says
    so and stays on its beta.
- Check now (Dial) or "Check for update now" (web page) checks at once.
- Updates install `SpoolDial.bin` over HTTPS (certificates checked against `SpoolDial/ca_bundle.h`).

## Releasing
1. Bump `FW_VERSION` in `SpoolDial/SpoolDial_main.cpp` (`1.9.1`, ..., `2.0.0`, `2.1.0-beta.1`, ...).
2. Commit and push to `main`.
3. The `release` workflow sees a version with no release yet, builds it, and publishes release
   `vX.Y.Z` with `SpoolDial.bin` + `SpoolDial-merged.bin` (it creates the tag itself), as a
   pre-release for betas and as the latest release otherwise.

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
