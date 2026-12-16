# SpoolDial

Firmware for an M5Stack Dial (K130 v1.1) filament spool station: reads and writes OpenSpool NFC tags
(the format multiACE / ACE 2 Pro reads), weighs spools on an M5 Mini Scales unit, and links spools
to Spoolman over Wi-Fi.

## Install
- **First time / USB:** flash `SpoolDial-merged.bin` from the latest release at offset 0x0
  (it holds the 8 MB partition table with two app slots for over-the-air updates).
- **After that:** the Dial updates itself from this repo's releases.

## Updates
- Settings > Auto update: **Daily** (default) or **Off**.
- Settings > Check for update, or the "Check for update now" button on the web page, checks at once.
- The Dial reads `releases/latest`, compares the tag with its own version, and installs the
  `SpoolDial.bin` asset over HTTPS (certificates checked against `SpoolDial/ca_bundle.h`).

## Releasing
1. Bump `FW_VERSION` in `SpoolDial/SpoolDial_main.cpp`.
2. Commit and push to `main`.
3. The `release` workflow sees a version with no release yet, builds it, and publishes release
   `vX.Y.Z` with `SpoolDial.bin` + `SpoolDial-merged.bin` (it creates the tag itself).

## Default Wi-Fi
Copy `SpoolDial/secrets.example.h` to `SpoolDial/secrets.h` (git-ignored) for a local build with a
default network. Release builds have none; the network is saved on the Dial once set, and kept
across updates.

## Web page
Open the Dial's IP (Settings > Wi-Fi status) or http://spooldial.local: Wi-Fi (scan, switch with
automatic fallback), Spoolman, batch mode, auto update.
