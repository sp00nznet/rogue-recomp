# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow
[Semantic Versioning](https://semver.org/).

## [Unreleased]

## [0.1.0] - 2026-11-29

### Added
- `tools/lift.py`: lifts the Steam release's `ROGUE.EXE` (Aztec C86, small model) to C with
  pcrecomp's lift16: 651 functions, 0 errors. It handles Aztec's `$csav` prologue and `$swt`
  switches, `cmp/jae` jump-table bounds, and interrupt handlers found through their vectors.
- The PC under it (`src/`): DOS files in a separate save folder, the BIOS keyboard with shift
  states and the keypad, a CGA (text pages, the 6845 cursor, 320x200 and 640x200 graphics) and
  the PC speaker.
- A window on Windows (Win32) and on Linux and macOS (SDL2); `--headless`, deterministic, with
  `--keys`, `--type`, `--shot-at` (BMP frames or `.txt` text pages) and `--wav`.
- `tools/conformance.py`: a scripted game through the keyboard path, with 12 checks (title, name,
  fight, gold, stairs, save, resume). 12 of 12 pass.
- The Nintendo 3DS build (`src/port3ds.c`, `tools/build3ds.sh`): the whole text screen on top, the
  rogue's surroundings 1:1 and a command key bar on the bottom, pad controls and the system
  keyboard. It runs in Azahar.
- `Setup.cmd` / `tools/setup.ps1` and `setup.sh`: find Rogue in the Steam library, copy the three
  files, lift, and build for `pc` and/or `3ds`. Also `launcher/launcher.json` and the installer
  workflow (run by hand while the repo is private).
