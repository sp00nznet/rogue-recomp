# Roadmap

## Next

- **Run the Setup routes end to end from a clean folder.** That means `Setup.cmd` with MSVC on
  Windows, and `./setup.sh` with SDL2 on Linux and macOS. The Windows build has only been made
  with clang-cl on the build farm, and the Linux build has only been compiled, not run in a window.
- **Sound on the 3DS:** the speaker's beep through ndsp.
- **A 3DS hardware run.**
- **A longer conformance script:** deeper levels, items (eat, quaff, read, wield, wear), a death and
  the top-ten screen, and the options screen (`o`, `rogue.opt`).
- **Live window input:** check the real window with keys posted to it on a private desktop, as
  Stunts' `livetest.py` does.

## Later

- **The 40-column mode:** Rogue's colour/monochrome and 40/80-column options are not yet tried.
- **A presenter:** sharp scaling options, and a CRT look, through pcrecomp's shared presenter
  (`runtime/present`).

## Out of scope

- DOSBox, or any emulation of the CPU: the game's code is lifted, not interpreted.
- Changes to the game's rules or balance.
- Distributing the game, its files, or the C lifted from them.
