#!/usr/bin/env python3
"""
conformance.py - play Rogue through its scripted path and check what the
screen says at each step: the title, a new character, a fight, gold, the
stairs, saving, and resuming the save.

    py tools/conformance.py [--exe build/Release/rogue.exe] [--data game]

Headless runs are deterministic (src/machine.c, "time"), so the same keys
reach the same dungeon every time. Keys go in through the keyboard controller
and the BIOS, as a player's do. The checks read the text page the game wrote
(--shot-at with a .txt file); nothing from the game is stored here.

Prints one line per check and "conformance: N/M"; exits 1 if any failed.
Without the game's files (ROGUE.PIC) it prints SKIP and exits 0.
"""
import argparse
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KEYS = ('y SPACE SPACE y SPACE SPACE j h h S-h SPACE S-h S-k S-j S-l S-u f h SPACE SPACE SPACE '
        'h h h h b SPACE y h h h h h h h S-. SPACE l l S-s ENTER SPACE SPACE').split()
T0, STEP = 13000, 700


def after(i):
    """The moment just before key i+1: what key i did is on screen."""
    return T0 + STEP * i + STEP - 50


def run(exe, data, save, out, keys, shots, extra=()):
    cmd = [exe, '--headless', '--mute', '--data', data, '--save', save, '--seconds', '60',
           '--keys', keys, '--shot-at', ','.join(f'{t}:{os.path.join(out, n)}' for t, n in shots)]
    cmd += ['--type', '9000:Rodney|'] if not extra else []
    cmd += list(extra)
    p = subprocess.run(cmd, capture_output=True, text=True, timeout=300)
    return p.returncode


def text(out, name):
    try:
        return open(os.path.join(out, name)).read()
    except OSError:
        return ''


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exe', default=os.path.join(ROOT, 'build', 'Release', 'rogue.exe'))
    ap.add_argument('--data', default=os.path.join(ROOT, 'game'))
    a = ap.parse_args()
    if not os.path.exists(os.path.join(a.data, 'ROGUE.PIC')):
        print(f'SKIP: no ROGUE.PIC in {a.data} (the checks need your copy of the game)')
        return 0
    work = tempfile.mkdtemp(prefix='rogue-conf-')
    save, out = os.path.join(work, 'saves'), os.path.join(work, 'out')
    os.makedirs(save); os.makedirs(out)

    keys = ['4000:SPACE'] + [f'{T0 + STEP * i}:{k}' for i, k in enumerate(KEYS)]
    shots = [(2000, 'title.txt'), (8000, 'name.txt'), (12000, 'start.txt'), (after(0), 'hit.txt'),
             (after(1), 'kill.txt'), (after(25), 'gold.txt'), (after(35), 'stairs.txt'), (after(39), 'save.txt')]
    rc1 = run(a.exe, a.data, save, out, ','.join(keys), shots)
    saved = os.path.exists(os.path.join(save, 'rogue.sav'))
    rc2 = run(a.exe, a.data, save, out, '4000:SPACE,6500:SPACE', [(9000, 'resume.txt')], ('--', '/r'))

    checks = [
        ('title picture (CGA 320x200)', '[graphics mode 4]' in text(out, 'title.txt')),
        ('asks for a name', "Rogue's Name?" in text(out, 'name.txt')),
        ('a new game starts', 'Welcome to the Dungeons of Doom' in text(out, 'start.txt')),
        ('a hit', 'excellent hit on the bat' in text(out, 'hit.txt')),
        ('a kill', 'defeated the bat' in text(out, 'kill.txt')),
        ('gold picked up', 'You found 56 gold pieces' in text(out, 'gold.txt')),
        ('down the stairs', 'Level:2' in text(out, 'stairs.txt')),
        ('the save prompt', 'Save file' in text(out, 'save.txt')),
        ('rogue.sav written, clean exit', saved and rc1 == 0),
        ('resumed', 'Welcome back to the Dungeons of Doom' in text(out, 'resume.txt')),
        ('the saved state is back', 'Level:2' in text(out, 'resume.txt') and 'Gold:56' in text(out, 'resume.txt')),
        ('the save is used up, as Rogue does', not os.path.exists(os.path.join(save, 'rogue.sav')) and rc2 == 0),
    ]
    for name, ok in checks:
        print(f'  {"PASS" if ok else "FAIL"}  {name}')
    n = sum(ok for _, ok in checks)
    print(f'conformance: {n}/{len(checks)}  (screens in {out})')
    return 0 if n == len(checks) else 1


if __name__ == '__main__':
    sys.exit(main())
