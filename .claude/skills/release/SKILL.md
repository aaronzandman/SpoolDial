---
name: release
description: Cut a SpoolDial firmware release - bump FW_VERSION, build, write the commit in the house style, decide beta vs full release, list the user guide sections to update, then stop and ask before pushing to main.
---

# Release a firmware version

Read `CLAUDE.md` first (Releasing, Commit messages, User guides). This skill is the checklist.

1. **Which firmware.** SpoolDial changes bump `FW_VERSION` in `SpoolDial/SpoolDial_main.cpp`;
   the stand-by placeholder bumps it in `StandBy/StandBy_main.cpp`. Change only the version string
   inside `#define FW_VERSION "…"` - release.yml greps that exact line.
2. **Which number.** Find the current version and the newest release:
   `grep '#define FW_VERSION' SpoolDial/SpoolDial_main.cpp` and
   `gh api repos/aaronzandman/SpoolDial/releases?per_page=5 --jq '.[].tag_name'`.
   - SpoolDial today is a 1.x beta: bump the patch (1.9.16 -> 1.9.17), or the minor for a big feature.
   - 1.x and `x.y.z-beta.n` publish as **pre-releases** (only Dials with Beta updates on install them).
   - 2.x publishes as the **full release** that every other Dial installs. Today that's the StandBy
     placeholder; moving SpoolDial to 2.x is the owner's decision. Say which one this is.
   - Never reuse a version that already has a release: the workflow skips it silently.
3. **Build.** `tools/build.sh all`. Both sketches must compile. Report flash use ("Sketch uses …").
4. **Commit message.** `vX.Y.Z: <what changed, in the words a Dial user would use>`; join several
   changes with `;`. Look at `git log --format=%s -10` for the tone. No internal jargon.
5. **User guide.** List the guide sections and screens the change touches (see the user-guide
   skill for the section list) and whether the interactive guide's on-screen Dial needs new screens.
   The guide update is its own commit: `User guide for vX.Y.Z (<topic>)`.
6. **Stop and ask.** Show the owner: version, pre-release or full release, the commit message, the
   build sizes and the guide sections. Pushing to `main` publishes the release to Dials within a day.
   Push only after an explicit yes, then watch the run:
   `gh api 'repos/aaronzandman/SpoolDial/actions/runs?branch=main&per_page=1' --jq '.workflow_runs[0] | [.status,.conclusion]'`
   and confirm the release exists with `SpoolDial.bin` and `SpoolDial-merged.bin`.
