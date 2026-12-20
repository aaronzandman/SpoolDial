# SpoolDial - notes for Claude

SpoolDial is firmware for an M5Stack Dial v1.1 (ESP32-S3) filament spool station. It reads and writes
OpenSpool NFC tags (the format multiACE / ACE 2 Pro reads) with the Dial's built-in reader or an
M5 RFID 2 unit, weighs spools on an M5 Mini Scales unit (U177), and keeps Spoolman spools in step over
Wi-Fi. It updates itself over the air from this repo's GitHub releases. Built with arduino-cli.

## File map
Open the file for the area you're changing; `SpoolDial/spooldial.h` lists what each file shares.

| Path | What lives there |
|---|---|
| `SpoolDial/SpoolDial_main.cpp` | `FW_VERSION`, `UPDATE_REPO`, data tables (swatches, materials, brands, `Cfg cfg`), hardware objects, `setup()` / `loop()` |
| `SpoolDial/spooldial.h` | Shared includes, structs/enums (`Swatch`, `Material`, `BrandDef`, `Cfg`, `TagInfo`, `SmJob`, `UiMode`, ...), extern globals and prototypes, grouped by file |
| `SpoolDial/helpers.cpp` | Colour maths, beeps, status line, the in-memory log (`logLine`) |
| `SpoolDial/scale.cpp` | I2C ports, Mini Scales detection, reading, zero/tare, empty-spool weights |
| `SpoolDial/nfc.cpp` | NFC pages, OpenSpool encode/decode, Snapmaker tags, reader polling, writes |
| `SpoolDial/persistence.cpp` | Settings to/from JSON in NVS (`saveCfg` / `loadCfg`), the saved selection |
| `SpoolDial/net.cpp` | Wi-Fi, Spoolman jobs (background task), offline queue, update check and OTA install |
| `SpoolDial/web.cpp` | Web server handlers (settings, backup/restore, updates), phone setup access point |
| `SpoolDial/web_page.h` | `PAGE`: the web page HTML (one raw string) |
| `SpoolDial/ui.cpp` | Every screen: home, lists, colour ring, settings, text entry, confirm, zero, auto-weigh |
| `SpoolDial/SpoolDial.ino` | Empty sketch stub (comment only) |
| `SpoolDial/Rc522.cpp`, `Rc522.h` | Vendored RFID driver. Don't read or change |
| `SpoolDial/brand_catalog.h` | Generated: empty-spool weights from SpoolmanDB |
| `SpoolDial/ca_bundle.h` | Generated: root CA bundle for GitHub HTTPS. Never read |
| `StandBy/StandBy_main.cpp` | 2.x "Please stand by" placeholder firmware (full releases) |
| `StandBy/StandBy.ino` | Its sketch stub |
| `tools/build.sh` | Compile like CI: `tools/build.sh SpoolDial \| StandBy \| all` |
| `tools/gen_brand_catalog.py` | Regenerates `brand_catalog.h` from a SpoolmanDB checkout |
| `tools/gen_ca_bundle.py` | Regenerates `ca_bundle.h` from certifi |
| `.github/workflows/release.yml` | On push to main: builds and publishes any version without a release |
| `.github/workflows/build.yml` | Compile check on branches and PRs; publishes nothing |
| `.claude/settings.json` | Read-deny rules below; allows `tools/build.sh` |
| `.claude/skills/release/`, `.claude/skills/user-guide/` | How to cut a release; how to update the guides |
| `docs/SpoolDial-User-Guide.pdf` | The user guide (binary). Don't read; use `pdftotext` if you must |
| `hardware/` | Printed station: STLs, zip, images, BOM README |

## Never read (and why)
- `SpoolDial/ca_bundle.h`: about 280 KB of generated hex. Edit `tools/gen_ca_bundle.py` instead.
- `hardware/**`, `**/*.stl`, `**/*.zip`: binary meshes and archives.
- `docs/**/*.pdf`: binary. For text, run `pdftotext docs/SpoolDial-User-Guide.pdf -`.
- `LICENSES/**`: long legal text that never changes.
- `SpoolDial/Rc522.*`: vendored library; treat as fixed.
`.claude/settings.json` denies Read on all of these. When searching, exclude them:
`grep -rn --exclude=ca_bundle.h --exclude='Rc522.*' --exclude-dir=hardware PATTERN SpoolDial StandBy`.

## Build
- `tools/build.sh all` (or `SpoolDial` / `StandBy`). Same board, flash size, partitions and size limit
  as release.yml. Output goes to `build/` (git-ignored).
- Needs arduino-cli 1.1.1, `esp32:esp32@3.1.1`, and M5Dial 1.0.3, M5Unified 0.3.1, M5GFX 0.3.1,
  ArduinoJson 7.4.2. The install commands are in `.github/workflows/build.yml`.
- CI runs `tools/build.sh all` on every branch push except main and on every PR.
- Size after the file split: SpoolDial about 1.67 MB of the 3.34 MB app slot; StandBy about 1.42 MB.

## Releasing
1. Bump `FW_VERSION` in `SpoolDial/SpoolDial_main.cpp` (or `StandBy/StandBy_main.cpp`).
   release.yml reads it with `grep '#define FW_VERSION "'` in that exact file, so keep the #define there.
2. Commit and push to `main`. Any push to main that changes `SpoolDial/**`, `StandBy/**` or release.yml
   runs the workflow; a version with no release yet gets built and published (the workflow makes the tag).
3. 1.x and `x.y.z-beta.n` are pre-releases (Dials with Beta updates on install them). 2.x is a full
   release (currently the StandBy placeholder, which every other Dial follows).
Never bump FW_VERSION or push to main without the owner's go-ahead: it ships to every Dial.

## Commit messages
- Firmware: `vX.Y.Z: <plain-language, user-facing change>` (several changes joined with `;`).
- Docs follow in their own commit: `User guide for vX.Y.Z (<topic>)`.
- Other areas start with the area: `hardware: ...`, `README: ...`, `CI: ...`, `Tooling: ...`.

## Generated files
- `SpoolDial/brand_catalog.h` comes from `tools/gen_brand_catalog.py`; `SpoolDial/ca_bundle.h` from
  `tools/gen_ca_bundle.py`. Edit the scripts and regenerate; never edit the headers.
- `brand_catalog.h` is included only by `scale.cpp` (one copy in flash); other files use
  `brandCatalogCount()` / `brandCatalogName(i)` from spooldial.h.
- `ca_bundle.h` is included only by `net.cpp` (one copy in flash); other files use it through the
  `CA_BUNDLE` / `CA_BUNDLE_LEN` macros in spooldial.h. Don't include it anywhere else.

## Settings
- All settings are the `Cfg cfg` struct, saved as one JSON string under the NVS key `cfg`
  (`cfgToJson` / `cfgFromJson` in persistence.cpp). OTA updates never erase NVS.
- A new setting needs a default in `Cfg` / `cfgDefaults()`, and `cfgFromJson` must only read it when
  present (`getIf`), so settings saved by an older version still load. Never rename or reuse JSON keys.
- Settings menu rows are in `ui.cpp`; the web page fields are in `web_page.h` and `web.cpp`.

## Code conventions
- Plain `.cpp` files (no auto-prototypes). Anything used from another file is declared in spooldial.h;
  everything else stays `static`.
- `#define smOn` / `smUrl` (shorthand for `cfg.smOn` / `cfg.smUrl`) are defined at the top of net.cpp,
  web.cpp, ui.cpp and the main section, not in spooldial.h, because earlier code uses `cfg.smOn` directly.
- Outside SpoolDial_main.cpp, `FW_VERSION` / `UPDATE_REPO` are `const char[]` constants, not string
  literals: write `String("v") + FW_VERSION`, not `"v" FW_VERSION`.

## User guides
Every user-visible firmware change also needs `docs/SpoolDial-User-Guide.pdf` and the interactive guide
(https://claude.ai/artifact/DauKW6jejckmndEZYV212C) updated. See `.claude/skills/user-guide/`.

## Licensing
Code: PolyForm Noncommercial 1.0.0. 3D models, images and docs: CC BY-NC-SA 4.0 (see `LICENSE` and
`LICENSES/`). Keep the SpoolmanDB MIT notice in `brand_catalog.h`, its generator and `LICENSE`.
