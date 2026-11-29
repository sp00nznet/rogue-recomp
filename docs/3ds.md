# Rogue on the Nintendo 3DS

The 3DS build is the same lifted game and the same PC model (`src/`) as the Windows and
Linux builds. Only the host side differs: `src/port3ds.c` provides the screens, the pad
and the files. Rogue suits the 3DS: it is text, turn-based, and needs about 1 MB of
memory.

## The screens

- **Top (400x240):** the whole 80x25 text screen. Each column is 5 pixels wide
  (80 x 5 = 400), in a font made from the PC's 8x8 one by keeping columns {0,1}, {2},
  {3,4} and {5,6}. The messages and the status line are always in view. The title
  picture (CGA 320x200) is shown 1:1.
- **Bottom (320x240):** 40 columns by 18 rows around the rogue (the smiley) at the PC's
  own 8x8, and under them a bar of 24 command keys for the stylus.

| Key bar | | | | | | | |
|---|---|---|---|---|---|---|---|
| `>` down | `<` up | `s` search | `.` rest | `i` pack | `e` eat | `q` quaff | `r` read |
| `w` wield | `W` wear | `T` take off | `P` ring on | `R` ring off | `d` drop | `t` throw | `z` zap |
| `f` fight | `S` save | `?` help | `/` what is | `^` trap | Esc | Enter | ABC: the keyboard |

## Controls

| Control | Does |
|---|---|
| D-pad, circle pad | Move (`hjkl`; the circle pad's diagonals are `yubn`), repeating while held |
| L + a direction | Run (`HJKL...`) |
| A | Space: `--More--`, and "press any key" |
| B | Esc |
| X, or the ABC key | The system keyboard: what you type goes in as keys (the rogue's name, a file name) |
| Y | Search (`s`) |
| R | Rest (`.`) |
| START | Enter |
| SELECT | Inventory (`i`) |
| SELECT + START | Quit |

Every control goes into the same keyboard controller and BIOS as a PC keyboard.

## Files

Everything lives in `sdmc:/3ds/rogue/`:
- `ROGUE.PIC` and `ROGUE.SCR`, copied from your game by the build;
- `saves/`, with `rogue.sav`, `rogue.opt` and the top ten;
- `log.txt`;
- optionally `args.txt`: a command line for `src/main.c`. In it, `KEY=VALUE` words set
  the environment, and `~` stands for a space in a value. For example,
  `-- /r` resumes a saved game. `ROGUE_SCREENS=3,11` writes both screens, as shown, to
  `screens-3.bmp` and `screens-11.bmp` at those seconds.

## Building

```
bash tools/build3ds.sh            # after tools/lift.py; devkitARM in Docker, or DEVKITPRO
```

The output is `3ds-sd/`. Copy what is in it to the SD card's root
(`3ds/rogue.3dsx`, `3ds/rogue/`), then start Rogue from the Homebrew Launcher.
`Setup.cmd -Targets 3ds` and `./setup.sh --targets 3ds` do the same.

## Testing in Azahar

The proof runs use a portable copy of Azahar with its own `user/` folder (the
software renderer, New 3DS). It runs on a test machine's desktop, never on the
desktop of someone at the computer. The steps:
1. `args.txt` scripts the input, for example
   `ROGUE_SCREENS=3,6,11,25 --keys 4000:SPACE,14000:h,15000:h,16000:S-l --type 7000:Rodney|`.
2. Azahar starts `rogue.3dsx`.
3. The `screens-*.bmp` files come back from its `sdmc`.

The screenshots in the README come from such a run: the title, the name prompt, the
first room, and a fight with a kestrel.

## Not yet

- **Sound.** The speaker's beeps are silent here (no ndsp yet).
- **Hardware.** It has not been tried on a real 3DS.
