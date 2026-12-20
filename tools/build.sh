#!/usr/bin/env bash
# Compile the firmware exactly as .github/workflows/release.yml does (same board, flash size,
# partitions and size limit). Used locally and by .github/workflows/build.yml.
#
#   tools/build.sh SpoolDial | StandBy | all
#
# Needs arduino-cli 1.1.1 with esp32:esp32@3.1.1 and the libraries M5Dial@1.0.3, M5Unified@0.3.1,
# M5GFX@0.3.1 and ArduinoJson@7.4.2 (see build.yml for the install commands).
# Output: build/<sketch>/<sketch>.ino.bin and .merged.bin. Nothing is published.
set -euo pipefail

FQBN="esp32:esp32:m5stack_stamp_s3:FlashSize=8M"
PROPS=(--build-property build.partitions=default_8MB --build-property upload.maximum_size=3342336)

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

build_one() {
  local sketch="$1" copied=""
  [ -d "$sketch" ] || { echo "No sketch folder: $sketch" >&2; return 1; }
  # StandBy has no ca_bundle.h of its own: release.yml copies SpoolDial's in before building.
  if [ ! -f "$sketch/ca_bundle.h" ]; then
    cp SpoolDial/ca_bundle.h "$sketch/"
    copied="$sketch/ca_bundle.h"
  fi
  echo "== $sketch"
  local rc=0
  arduino-cli compile --fqbn "$FQBN" "${PROPS[@]}" --output-dir "build/$sketch" "$sketch" || rc=$?
  [ -n "$copied" ] && rm -f "$copied"
  return $rc
}

case "${1:-all}" in
  SpoolDial|StandBy) build_one "$1" ;;
  all) build_one SpoolDial && build_one StandBy ;;
  *) echo "usage: tools/build.sh SpoolDial | StandBy | all" >&2; exit 2 ;;
esac
