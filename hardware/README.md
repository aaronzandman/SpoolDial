# SpoolDial station - printed parts (v14)

![assembly](v14/images/v14_assembly.png)

Two sets with the same parts:
- `v14/normal/`: parts as designed.
- `v14/tearaway/` (`v14ta_`): parts that need support carry built-in tear-away fins instead.

All parts are exported in their print orientation.

## Parts

| File | What | Notes |
|---|---|---|
| `v14_body` | Base tray + Dial housing | Cable chases with retaining lips, USB exit at the rear right, ledges for the tray lid, notches for the mat clips |
| `v14_housing_cover` | 4 mm plate under the Dial housing | 4 x M3 button head |
| `v14_platform_cradle` | Spool cradle + reader tower | Rests on the load cell only |
| `v14_reader_cap` | Snap-in cap over the RFID 2 unit | |
| `v14_tray_lid` | Hides the cables in the tray | Sits 1.5 mm below the wall tops, with a cut-out around the load cell |
| `v14_tpu_mat` | Non-slip mat the base clips into | Print in TPU |
| `v14_scale_spacer_2mm` / `_4mm` | Optional, under the load cell | |
| `v14_cradle_spacer_3mm` / `_5mm` | Optional, between the load cell and the cradle | |
| `v14_dial_ring_flanged` | Ring, 44.7 ID: 46 OD x 1 mm + 50 OD flange x 1 mm (2 mm total) | Stops the Dial's wheel squeaking on the rubber washer |
| `v14_cradle_solid_zone_modifier` | Slicer modifier | 100% infill around the load cell in the cradle |

## Hardware
- **Load cell (M5Stack Mini Scales U177):** M3 socket heads.
  - 4 from below into the included M3 nuts: M3x8 (M3x10 / M3x12 with the 2 / 4 mm scale spacer).
  - 1 from the top through the cradle: M3x8 (M3x10 / M3x12 with the 3 / 5 mm cradle spacer).
- **Housing cover:** 4 x M3x8 or M3x10 button head, into the star-spline holes in the bosses.
- **No-skid bumpers (optional):** 4 stick-on bumpers, 15 mm across, in the recesses: 2 at the back of the base, 2 on the housing cover. The base's recesses print with built-in break-away supports: pick them out after printing. Use the bumpers or the TPU mat, not both.
- **NFC tags:** NTAG215/216 stickers. Use anti-metal tags only on metal spools.

## Clearances (no spacers)
- Cradle underside to the tray wall tops: 5.0 mm. To the tray lid: 6.5 mm.
- Cradle to the Dial housing: 8.0 mm.
- Tray lid to the load cell: 3 mm all round.

![side profile](v14/images/v14_side_profile.png)
