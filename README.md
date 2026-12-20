# SpoolDial

![SpoolDial in a 3D print shop](docs/images/spooldial-print-shop.jpg)
<sub>Demo image (AI-generated from the v20 model).</sub>

A filament spool station for your 3D printers. Set a spool on the cradle: SpoolDial reads its NFC tag,
weighs what is left (net of the empty spool), writes the weight back to the tag and sends it to
Spoolman, all from one round dial. Tags use the OpenSpool format that multiACE and the ACE 2 Pro read.

## Join the beta

SpoolDial is in open beta and we'd love more testers. The firmware is ready and updates itself over
Wi-Fi, and the printable station (v20) is ready to download. You buy your own parts, about $47 of electronics from Mouser
plus a few M3 screws and NTAG215 stickers:

| Part | Mouser | Price |
|---|---|---|
| M5Stack Dial v1.1 (K130-V11) | [170-K130-V11](https://www.mouser.com/en/ProductDetail/M5Stack/K130-V11?qs=jcD%2FCkGBYeO0Rf%252BE5csZdg%3D%3D) | $34.90 |
| M5Stack Unit Mini Scales (U177) | [170-U177](https://www.mouser.com/en/ProductDetail/M5Stack/U177?qs=dbcCsuKDzFWAbC7bjglIyw%3D%3D) | $6.95 |
| M5Stack Unit RFID 2 (U031-B) | [170-U031-B](https://www.mouser.com/en/ProductDetail/M5Stack/U031-B?qs=TCDPyi3sCW2JMjVBGkA7DA%3D%3D) | $4.95 |

Full bill of materials, screws and filament: [`hardware/`](hardware/README.md). Print the station in PETG with **supports off**, since the
supports are built into the models, flash the firmware, and tell us how it goes:

- **Questions, ideas, photos of your build:** [Discussions](https://github.com/aaronzandman/SpoolDial/discussions)
- **Something broken:** [Issues](https://github.com/aaronzandman/SpoolDial/issues). Include your firmware version (Settings > Updates > Version).

## User guide
[SpoolDial User Guide (PDF)](docs/SpoolDial-User-Guide.pdf): building the station, wiring, first start and every
screen. There is also an [interactive version with a working on-screen Dial](https://claude.ai/artifact/DauKW6jejckmndEZYV212C).

## Install
- **First time / USB:** flash `SpoolDial-merged.bin` from the latest release at offset 0x0
  (it holds the 8 MB partition table with two app slots for over-the-air updates).
- **After that:** the Dial updates itself from this repo's releases.

## Printed station
Station v20 (tear-away supports built in - print with supports off), full materials list, screws and
assembly notes: [`hardware/`](hardware/README.md).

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

## License
SpoolDial is free to build and use for yourself, but not to sell.
- **Firmware and code:** [PolyForm Noncommercial 1.0.0](LICENSES/PolyForm-Noncommercial-1.0.0.md)
- **3D models, images and docs:** [CC BY-NC-SA 4.0](LICENSES/CC-BY-NC-SA-4.0.txt)

Selling the firmware, printed parts, kits or assembled stations needs written permission. See
[`LICENSE`](LICENSE) for the details and third-party notices. The built-in empty-spool weights come from
[SpoolmanDB](https://github.com/Donkie/SpoolmanDB) (MIT License).

Copyright (c) 2026 Aaron Zandman
