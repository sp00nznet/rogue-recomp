#!/bin/bash
# Linux and macOS setup (Windows: Setup.cmd). From your own copy of Rogue (the Steam release, or
# any folder with the DOS ROGUE.EXE) to the recompiled game, built only for the targets asked for:
#   pc   this computer: an SDL2 window (build-linux/rogue)
#   3ds  a Nintendo 3DS (.3dsx + its files for the SD card), built in Docker or with devkitPro
#
#   ./setup.sh                              # finds Rogue in your Steam libraries
#   ./setup.sh DIR                          # the folder holding ROGUE.EXE (or Steam's Rogue folder)
#   ./setup.sh --targets pc,3ds DIR
#   ./setup.sh --yes --game-dir DIR --targets 3ds   # as the recomp launcher runs it
#   ./setup.sh --force ...                  # copy and lift again
set -e
cd "$(dirname "$0")"
ROOT=$PWD
GAME=; TARGETS=pc; FORCE=; YES=
while [ $# -gt 0 ]; do
  case $1 in
    --yes) YES=1 ;;
    --force) FORCE=1 ;;
    --game-dir) GAME=$2; shift ;;
    --targets) TARGETS=${2:-pc}; shift ;;
    *) GAME=$1 ;;
  esac
  shift
done
case ",$TARGETS," in *,linux,*|*,macos,*) TARGETS="$TARGETS,pc" ;; esac
want() { case ",$TARGETS," in *,$1,*) return 0 ;; esac; return 1; }
say()  { printf '%s\n' "$*"; }
step() { printf '\n\033[36m[%s/%s] %s\033[0m\n' "$1" "$N" "$2"; }
fail() { printf '\n\033[31mSetup stopped: %s\033[0m\n' "$*" >&2; exit 1; }
N=3; want pc && N=$((N + 1)); want 3ds && N=$((N + 1))
want pc || want 3ds || fail "no target: --targets pc, 3ds or pc,3ds"
PCR=${PCRECOMP_HOME:-$ROOT/../pcrecomp}
FILES="ROGUE.EXE ROGUE.PIC ROGUE.SCR"

# ---- 1. tools -------------------------------------------------------------------
step 1 "Checking the tools"
need=()
[ -f "$PCR/tools/lift/lift16.py" ] || command -v git >/dev/null || need+=(git)
command -v python3 >/dev/null || need+=(python3)
if want pc; then
  for t in cc cmake pkg-config; do command -v $t >/dev/null || need+=("$t"); done
  pkg-config --exists sdl2 2>/dev/null || need+=("SDL2 (development files)")
fi
if want 3ds && [ -z "$DEVKITPRO" ]; then
  docker info >/dev/null 2>&1 || need+=("Docker, running (for the 3DS build; or set DEVKITPRO)")
fi
if [ ${#need[@]} -gt 0 ]; then
  say "  Missing: ${need[*]}. For example:"
  say "    Debian, Ubuntu: sudo apt install python3 git gcc cmake ninja-build pkg-config libsdl2-dev"
  say "    Fedora:         sudo dnf install python3 git gcc cmake ninja-build pkgconf SDL2-devel"
  say "    Arch:           sudo pacman -S python git gcc cmake ninja pkgconf sdl2"
  say "    macOS:          brew install python git cmake ninja pkg-config sdl2"
  fail "install them, then run ./setup.sh again."
fi
if [ ! -f "$PCR/tools/lift/lift16.py" ]; then
  say "  Fetching pcrecomp into $PCR"
  git clone -q --depth 1 https://github.com/sp00nznet/pcrecomp "$PCR" || fail "could not clone pcrecomp."
fi
say "  ok"

# ---- 2. the game ----------------------------------------------------------------
step 2 "Copying your copy of Rogue into game/"
is_install() { [ -n "$1" ] && for f in $FILES; do [ -f "$1/$f" ] || return 1; done; }
if is_install game && [ -z "$FORCE" ]; then say "  already there (--force to copy again)"
else
  [ -n "$GAME" ] && ! is_install "$GAME" && is_install "$GAME/c/ROGUE" && GAME="$GAME/c/ROGUE"
  if ! is_install "$GAME"; then
    [ -n "$GAME" ] && fail "no ROGUE.EXE, ROGUE.PIC and ROGUE.SCR in $GAME."
    SUB="steamapps/common/Rogue/c/ROGUE"
    for s in "$HOME/.local/share/Steam" "$HOME/.steam/steam" "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam" \
             "$HOME/Library/Application Support/Steam"; do
      [ -d "$s" ] || continue
      cands=("$s/$SUB")
      # every library Steam knows, from libraryfolders.vdf's "path" lines
      vdf="$s/steamapps/libraryfolders.vdf"
      [ -f "$vdf" ] && while IFS= read -r lib; do cands+=("$lib/$SUB"); done \
        < <(sed -n 's/^[[:space:]]*"path"[[:space:]]*"\(.*\)"$/\1/p' "$vdf")
      for d in "${cands[@]}"; do is_install "$d" && { GAME=$d; break 2; }; done
    done
    is_install "$GAME" && say "  Found it in your Steam library: $GAME"
  fi
  while ! is_install "$GAME"; do
    [ "$YES" = 1 ] && fail "Rogue was not found in Steam. Give the folder holding ROGUE.EXE with --game-dir."
    read -r -p "  The folder holding ROGUE.EXE, ROGUE.PIC and ROGUE.SCR: " GAME
    is_install "$GAME/c/ROGUE" && GAME="$GAME/c/ROGUE"
  done
  mkdir -p game
  for f in $FILES; do cp "$GAME/$f" game/; done
  say "  copied $FILES from $GAME"
fi

# ---- 3. the lift ------------------------------------------------------------------
step 3 "Lifting ROGUE.EXE to C (a few seconds)"
PCRECOMP_HOME="$PCR" python3 tools/lift.py || fail "the lift failed (see above)."
n=4
if want pc; then
  step $n "Building build-linux/rogue (a minute or two)"; n=$((n + 1))
  G=; command -v ninja >/dev/null && G="-G Ninja"
  cmake -S . -B build-linux $G -DCMAKE_BUILD_TYPE=Release -DPCRECOMP_HOME="$PCR" >/dev/null || fail "CMake could not configure the build."
  cmake --build build-linux -j "$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)" || fail "the build failed."
fi
if want 3ds; then
  step $n "Building the 3DS version (devkitARM; a few minutes)"; n=$((n + 1))
  bash tools/build3ds.sh "$PCR" || fail "the 3DS build failed."
fi

# ---- launchers --------------------------------------------------------------------
step $n "Done"
if want pc; then
  printf '#!/bin/sh\ncd "$(dirname "$0")" && exec build-linux/rogue "$@"\n' > "Rogue (recomp).sh"
  printf '#!/bin/sh\ncd "$(dirname "$0")" && exec build-linux/rogue -- /r\n' > "Rogue - resume (recomp).sh"
  chmod +x "Rogue (recomp).sh" "Rogue - resume (recomp).sh"
  say "  ./Rogue (recomp).sh"
  say "  ./Rogue - resume (recomp).sh (restores saves/rogue.sav, as RESUME.BAT did)"
fi
want 3ds && say "  3DS: copy what is in 3ds-sd/ to your SD card's root (3ds/rogue.3dsx, 3ds/rogue/)."
exit 0
