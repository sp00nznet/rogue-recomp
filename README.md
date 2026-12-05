# Rogue — Static Recompilation

Static recompilation of **Rogue** (A.I. Design / Epyx, 1985), the IBM PC
version of the original dungeon crawler, from its shipping DOS executable to
native C. It runs in a window on Windows, Linux and macOS, and on a Nintendo
3DS. Steam sells it (app 1443430) inside DOSBox. This repository does not use
DOSBox: `ROGUE.EXE`, a 16-bit Aztec C program, is lifted function by function to
C. `src/` holds a small model of a 1985 PC for that code to run on: DOS, the
BIOS keyboard, a CGA and the PC speaker.

Built on the [pcrecomp](https://github.com/sp00nznet/pcrecomp) toolchain (main),
whose 16-bit decoder and lifter do the work, no IDA. The runtime is cut down
from the [Stunts](https://github.com/sp00nznet/stunts-recomp) and
[Space Quest I](https://github.com/sp00nznet/sq1-recomp) recomps' DOS machine.

![Title](docs/screenshots/title.png)

## Getting Started

You need **your own copy** of Rogue: the Steam release, or any folder holding
the DOS `ROGUE.EXE`, `ROGUE.PIC` and `ROGUE.SCR`. Nothing from the game is in
this repository or downloaded for you. Everything is built on your machine from
your copy, and the lifted C goes into the gitignored `work/`.

### The installer

Download the installer for your system from the
[latest release](https://github.com/sp00nznet/rogue-recomp/releases/latest) and run
it. It finds your copy (or asks for the folder), downloads this repository and
builds it with the setup script below, so the result is the same.

### The setup scripts

1. Download this repository (the green **Code** button, then **Download ZIP**) and unzip it.
2. Windows: double-click **`Setup.cmd`**. Linux and macOS: `./setup.sh`.
3. Play with **`Rogue (recomp)`** in that folder. **`Rogue - resume (recomp)`**
   restores a saved game, as the Steam release's `RESUME.BAT` does.

The script finds Rogue in your Steam libraries, or asks where it is. It asks
before installing anything missing, copies the three files into `game/`, lifts
`ROGUE.EXE` (a few seconds) and builds (a minute or two). A rerun skips the
finished steps. It builds only the targets you ask for:

```
Setup.cmd                                  # Windows: this PC (build\Release\rogue.exe)
Setup.cmd -Targets pc,3ds                  # and the 3DS (in Docker)
Setup.cmd -Game "D:\Games\Rogue"           # a copy outside Steam
./setup.sh                                 # Linux, macOS: build-linux/rogue (SDL2)
./setup.sh --targets 3ds                   # only the 3DS
```

| Target | Built with | Output |
|---|---|---|
| `pc` on Windows | Visual Studio 2022, CMake | `Rogue (recomp).cmd` |
| `pc` on Linux, macOS | a C compiler, CMake, SDL2 | `Rogue (recomp).sh` |
| `3ds` | devkitARM (`devkitpro/devkitarm` in Docker, or `DEVKITPRO`) | `3ds-sd/`: copy it to the SD card's root |

### By hand

```
git clone https://github.com/sp00nznet/pcrecomp ../pcrecomp
rem copy ROGUE.EXE, ROGUE.PIC and ROGUE.SCR into game\
py tools\lift.py
cmake -B build -A Win32
cmake --build build --config Release
build\Release\rogue.exe
```

`tools/lift.py` prints `ROGUE.EXE: DGROUP 0D6D, $csav at 01F2, 651 functions ...` and
`0 unhandled instruction forms`. On Linux and macOS, use `cmake -B build-linux` without
`-A Win32`. For the 3DS, run `bash tools/build3ds.sh`.

**Playing.** These are the game's own keys: `hjklyubn` or the keypad move, Shift
runs, `>` goes down the stairs, `S` saves and `?` shows the help. The
instruction manual comes with the Steam release. Alt+Enter toggles fullscreen,
F12 writes a screenshot to `screenshots/`, and closing the window quits. Saved
games and the high scores go to `saves/`, so the Steam folder is never written
to.

Options (the full list is at the top of [`src/main.c`](src/main.c)):
`--scale N` sets the window size, `--fullscreen` starts full screen, and
`--mute` turns the sound off. Pass the game's own arguments after `--`, for
example `-- /r` to resume.

## Status

**v0.1.0, playable.** The title, a new character, play, the stairs, saving and
resuming all work, in a window and on the 3DS.

| | |
|---|---|
| Version | Rogue as Steam ships it: `ROGUE.EXE` 71,520 bytes, SHA-256 `fc81f9b5…7968109` |
| Lift (`tools/lift.py`) | 651 functions, 21,517 instructions, 0 errors, 0 unhandled forms; pcrecomp's own decoder |
| Video | CGA: 80x25 text on page 3 for play; the 320x200 title picture (`ROGUE.PIC`) |
| Sound | The PC speaker: the beep at the edge of a text field |
| Input | The BIOS keyboard (INT 9 and 16h) with Shift, Ctrl, Num Lock and the keypad |
| Saving | `S` writes `rogue.sav`, and `-- /r` restores it (and deletes it, as the original does) |
| Conformance (`tools/conformance.py`) | 12 of 12: title, name, a fight, gold, the stairs, save, resume |
| Windows | Runs; built with clang-cl on the build farm. The `Setup.cmd` route (MSVC) is written but not yet run end to end |
| Linux | The code compiles with gcc 14; not yet run in an SDL2 window |
| Nintendo 3DS | Runs in Azahar: title, name, play ([docs/3ds.md](docs/3ds.md)); not yet tried on hardware |

[docs/lifting.md](docs/lifting.md) covers what the binary is and each wall the
lift hit, with its fix. [ROADMAP.md](ROADMAP.md) has what comes next.

### Checking it

```
py tools\conformance.py --exe build\Release\rogue.exe
```

The game runs headless and deterministic. It plays a scripted game through the
keyboard controller and the BIOS, the same path a player's keys take, and checks
the text the game puts on screen at each step. Without your game files it prints
SKIP.

## Screenshots

All from the recompiled game's own video memory.

| | |
|---|---|
| ![Rogue's name?](docs/screenshots/name.png) | ![The first room](docs/screenshots/start.png) |
| ![A fight](docs/screenshots/fight.png) | ![Gold](docs/screenshots/gold.png) |
| ![Level 2](docs/screenshots/level2.png) | ![Saving](docs/screenshots/save.png) |
| ![Resumed](docs/screenshots/resume.png) | |

On a 3DS (Azahar). The top screen shows the whole text screen in five-pixel
columns. The bottom screen shows the area around the rogue at full size, with
the command keys below it:

| | |
|---|---|
| ![3DS title](docs/screenshots/3ds-title.png) | ![3DS name](docs/screenshots/3ds-name.png) |
| ![3DS dungeon](docs/screenshots/3ds-dungeon.png) | ![3DS fight](docs/screenshots/3ds-fight.png) |

## Documentation

- [docs/lifting.md](docs/lifting.md): the survey (compiler, video, sound, input, saves) and the lift, wall by wall
- [docs/3ds.md](docs/3ds.md): the 3DS port: screens, controls, files, building and testing in Azahar
- [ROADMAP.md](ROADMAP.md), [CHANGELOG.md](CHANGELOG.md)

## License

MIT for the code in this repository ([LICENSE](LICENSE)). Rogue is © 1985
Epyx, Inc. / A.I. Design, and its files belong to their owners. None of them,
and nothing generated from them, is in this repository.
