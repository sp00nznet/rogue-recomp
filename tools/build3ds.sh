#!/bin/bash
# The 3DS build (after tools/lift.py): rogue.3dsx and its files, laid out for the SD card
# in 3ds-sd/ (copy what is in it to the card's root: 3ds/rogue.3dsx, 3ds/rogue/).
# devkitARM: $DEVKITPRO if it is set, else the devkitpro/devkitarm Docker image.
#   bash tools/build3ds.sh [PCRECOMP]
set -e
cd "$(dirname "$0")/.."
REPO=$PWD
PCR=$(cd "${1:-${PCRECOMP_HOME:-../pcrecomp}}" && pwd)
if [ -z "$DEVKITPRO" ] && [ -z "$ROGUE_IN_DOCKER" ]; then
  command -v docker >/dev/null || { echo "Setup stopped: the 3DS build needs Docker (running) or devkitPro (DEVKITPRO set)." >&2; exit 1; }
  # the repo and pcrecomp, each mounted where the other expects it
  exec docker run --rm -e ROGUE_IN_DOCKER=1 -v "$REPO:/w/repo" -v "$PCR:/w/pcrecomp" -w /w/repo \
    devkitpro/devkitarm bash tools/build3ds.sh /w/pcrecomp
fi
cmake -S . -B build-3ds -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/3DS.cmake" -DCMAKE_BUILD_TYPE=Release \
  -DPCRECOMP_HOME="$PCR" >/dev/null
cmake --build build-3ds -j "$(nproc)"
D=3ds-sd/3ds/rogue
mkdir -p "$D/saves"
cp build-3ds/rogue.3dsx 3ds-sd/3ds/
for f in ROGUE.PIC ROGUE.SCR; do cp "game/$f" "$D/"; done
echo "3DS: copy what is in 3ds-sd/ to your SD card's root, then start rogue from the Homebrew Launcher."
