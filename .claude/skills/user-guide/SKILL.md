---
name: user-guide
description: Update the SpoolDial user guides (docs/SpoolDial-User-Guide.pdf and the interactive guide artifact) for a firmware change, touching only the sections and screens the change affects.
---

# Update the user guides

Read `CLAUDE.md` first (User guides, Never read). Two guides cover the same content:
- **PDF:** `docs/SpoolDial-User-Guide.pdf`, 19 pages, footer "SpoolDial user guide · © 2026 Aaron Zandman ·
  CC BY-NC-SA 4.0 · n / 19". Never Read it; get its text with `pdftotext -layout docs/SpoolDial-User-Guide.pdf -`.
  Its source isn't in this repo: rebuild changed pages from the interactive guide's content, keeping the
  same layout, footer and page order, and check the result with pdftotext before committing.
- **Interactive guide:** https://claude.ai/artifact/DauKW6jejckmndEZYV212C, the same sections plus a
  working on-screen Dial. Read and edit it with the artifact tools; change only the parts below that the
  firmware change touches.

## Sections, in order
1. Title and intro - "Firmware vX.Y.Z beta · printed station v20" line (update on every release)
2. What you need - parts, NFC tags, screws
3. Print the parts - v20 files, PETG, supports off
4. Wiring - RFID 2 on Port A, Mini Scales on Port B, USB-C
5. Controls - turn / press / hold the dial, tap the screen, tap the weight line, touch it 1.5 s
6. The home screen - Wi-Fi and Spoolman icons, BATCH, weight line (net / gross / scale empty / scale ?),
   Type, Brand, Colour, Spool rows, NEW and WRITE
7. Write a tag - steps 1-4, Write weight, Write spool #, Protect written tags
8. Read and auto-weigh - Auto-read tags, Snapmaker spools, Auto-weigh
9. Weighing - net vs gross, Teach it an empty spool, Zero and units, Calibrate
10. Spoolman - the Spool row, The NEW button, Labels to print, Reusing NFC tags, When Spoolman is away
11. Batch mode
12. Settings - the groups table
13. The web page - live view, Security, Lists, Live log, Updates & maintenance
14. Updates and beta - Beta updates, the stand-by screen, Installing by hand
15. Troubleshooting - "You see" / "What to do" table

## How to update
1. From the commit diff, list the user-visible changes: new or renamed screens, settings, messages,
   web page fields, behaviour.
2. Map each one to the sections above. Touch only those; leave other pages byte-identical.
3. **Use the firmware's exact words.** Screen titles, settings groups and items, button labels and
   messages must match the strings in the code. The settings groups and items are `GROUP_NAMES` and
   the item table right after it in `SpoolDial/ui.cpp`; messages are the strings passed to
   `setStatus(...)` and the draw functions in ui.cpp; web page labels are in `SpoolDial/web_page.h`.
   Grep for the string; don't paraphrase it.
4. New messages a user might be puzzled by go in Troubleshooting.
5. Update the firmware version line on the title page.
6. Commit as `User guide for vX.Y.Z (<topic>)`, separate from the firmware commit.
