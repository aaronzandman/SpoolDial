# SpoolDial station - printed parts (v20)

![assembly](v20/images/v20_assembly.png)

All STL files are in [`v20/stl/`](v20/stl/), or download them in one go:
[`SpoolDial-station-v20.zip`](SpoolDial-station-v20.zip).

## Do not turn on supports

**Print every part with supports OFF in your slicer.** Wherever a part needs support, the model already
has thin tear-away fins built in. Slicer supports would fill the cable chases and the screw seats.
Once a part is printed, snap the fins off with your fingers or pliers and clean up any nubs with a knife.
The one exception is `v20_platform_cradle_clamp_no_supports`, which is for slicer supports (see below).

All parts are already in their print orientation: import them and print as they lie.

## Bill of materials

Prices are Mouser US list prices for one unit (December 2026). They change, and import tariffs may apply.
If a link stops working, search mouser.com for the Mouser # or the Mfr part #; any M5Stack reseller sells the same part numbers.

### Electronics (buy these)
| Qty | Part | Mfr part # | Mouser # | Price | Notes |
|---|---|---|---|---|---|
| 1 | M5Stack **Dial v1.1** | K130-V11 | [170-K130-V11](https://www.mouser.com/ProductDetail/170-K130-V11) | $34.90 | The round screen and wheel |
| 1 | M5Stack **Unit Mini Scales** | U177 | [170-U177](https://www.mouser.com/ProductDetail/170-U177) | $6.95 | 5 kg load cell. Comes with 4 M3 nuts and a 20 cm Grove cable |
| 1 | M5Stack **Unit RFID 2** | U031-B | [170-U031-B](https://www.mouser.com/ProductDetail/170-U031-B) | $4.95 | Reads and writes the spool tags. Comes with a 20 cm Grove cable |
| | **Electronics total** | | | **$46.80** | |
| 1 | USB-C cable + 5 V USB power supply (1 A or more) | | | | Any you already have will do |
| 10+ | NFC tags, **NTAG215 or NTAG216**, 25-30 mm round stickers | | | | One per spool. Often cheaper in packs of 50-100. Anti-metal tags only for metal spools |

### Screws (M3)
| Qty | Screw | Where |
|---|---|---|
| 5 | M3 x 8 socket head cap screw | 4 from below: load cell to the tray, into the included nuts. 1 from the top: cradle to the load cell's centre standoff |
| 4 | M3 x 8 or M3 x 10 button head screw | Housing cover |

With the clamp-on cradle (below), the cradle screw is not used. Add instead:

| Qty | Part | Where |
|---|---|---|
| 4 | M3 x 16 socket head cap screw | Through the clamp's sides, tips into the load cell cap's side windows |
| 4 | M3 hex nut (5.5 mm) | In the clamp's nut slots, one per side screw |

With the optional spacers: scale spacer 2 / 4 mm needs M3 x 10 / M3 x 12 for the 4 load-cell screws;
cradle spacer 3 / 5 mm needs M3 x 10 / M3 x 12 for the cradle screw. A small assortment box of M3
socket and button head screws covers all of these.

### Filament
| Material | Parts | About |
|---|---|---|
| **PETG (recommended)** | Everything except the mat | 450-550 g at 15% infill (one 1 kg spool is plenty) |
| TPU 95A | `v20_tpu_mat` | about 70 g |

PETG is recommended: it stays stiff near a warm printer, doesn't creep under a spool's weight, and the
tear-away fins come off cleanly. PLA works for a station kept in a cool room. Use a different colour for
the cradle and the body if you like the two-tone look.

## Parts
| File | What | Print notes |
|---|---|---|
| `v20_body` | Base tray + Dial housing | PETG. Tear-away fins under the housing bosses and the USB exit |
| `v20_housing_cover` | 4 mm plate under the Dial housing | PETG |
| `v20_platform_cradle` | Spool cradle + reader tower | PETG. Add `v20_cradle_solid_zone_modifier` as a modifier with **100% infill** so the area over the load cell is solid |
| `v20_reader_cap` | Snap-in cap over the RFID 2 unit | PETG |
| `v20_tray_lid` | Hides the cables in the tray | PETG |
| `v20_tpu_mat` | Non-slip mat the base clips into | **TPU** |
| `v20_dial_ring_flanged` | Ring between the Dial's wheel and its rubber washer | PETG. Stops the wheel squeaking |
| `v20_scale_spacer_2mm` / `_4mm` | Optional, under the load cell | PETG |
| `v20_cradle_spacer_3mm` / `_5mm` | Optional, between the load cell and the cradle | PETG |
| `v20_cradle_solid_zone_modifier` | Slicer modifier, not printed on its own | |
| `v20_platform_cradle_clamp` | Option: cradle with a built-in side clamp for the load cell (replaces `v20_platform_cradle`) | PETG. Tear-away fins built in, supports OFF. Use `v20_cradle_clamp_solid_zone_modifier` at **100% infill** |
| `v20_platform_cradle_clamp_no_supports` | The same cradle without the fins | PETG. Supports **ON** (everywhere, not build plate only); block them from the 4 nut slots and the side screw holes. Same modifier |
| `v20_cradle_clamp_solid_zone_modifier` | Slicer modifier for either clamp cradle, not printed on its own | |

Suggested settings: 0.2 mm layers, 4 walls, 15% gyroid infill, PETG 235-245 °C / bed 75-80 °C.
No brim needed except on the cradle if your bed is not holding well.

## Wiring
- RFID 2 unit: **Port A** (red) on the Dial.
- Mini Scales unit: **Port B** (black). The scale's Grove socket is at the rear of the load cell.
- USB-C: in its chase to the exit at the rear right.

## Clearances (no spacers)
- Cradle underside to the tray wall tops: 5.0 mm. To the tray lid: 6.5 mm.
- Cradle to the Dial housing: 8.0 mm.
- Tray lid to the load cell: 3 mm all round.

![side profile](v20/images/v20_side_profile.png)

## Clamp-on cradle (option)
`v20_platform_cradle_clamp` is the v20 cradle with a clamp underneath that grips the Mini Scales cap from
the sides, in place of the single screw into the load cell's centre standoff. Four M3 x 16 screws go
through the clamp walls with their nuts held in slots, and the screw tips sit in the cap's side windows.
There's a relief over the load-cell beam at the Grove end.

- Prints in one piece with the clamp's skirt on the bed; the cradle is 9 mm off the bed (115.5 mm tall).
- The cradle sits 4.5 mm higher on the scale than the standard cradle. Don't use the cradle spacers.
- Clearances: clamp to the tray lid 2.0 mm, to the scale's base 2.4 mm, to the load-cell beam 4.0 mm.
- Fit the 4 nuts in their slots, set the cradle on the load cell, then tighten the 4 side screws evenly
  until they're snug in the windows. Don't overtighten: they only locate the cap.

![clamp-on cradle](v20/images/v20_platform_cradle_clamp.png)

## License
The 3D models and images are licensed under
[CC BY-NC-SA 4.0](../LICENSES/CC-BY-NC-SA-4.0.txt): print and remix them for yourself, share
remixes under the same license with credit to "SpoolDial by Aaron Zandman", but don't sell the
files, prints, kits or assembled stations without written permission.
