# Lifting Rogue

## The survey

**What Steam ships.** App 1443430 is DOSBox (`DOSBox.exe`, `rogue.conf`) around a C:
drive. The game itself is in `c/ROGUE/`:

| File | What it is |
|---|---|
| `ROGUE.EXE` | 71,520 bytes, an MZ executable, 16-bit real mode, not packed |
| `ROGUE.PIC` | 16,391 bytes: a BASIC `BSAVE` image (7-byte header `FD 00 B8 00 00 00 40`) of the CGA's 16 KB, so the title picture is 320x200 in four colours |
| `ROGUE.SCR` | 46 bytes: the top-ten list (it starts `Rodney`) |
| `ROGUE.BAT`, `RESUME.BAT` | `ROGUE` and `ROGUE /R` in a loop with `CHOICE "Start a new game"` |

**Compiler.** It was built with Manx Aztec C86, small model, with one code segment at
0000 and DGROUP at 0D6Dh. The evidence is in the binary:
- the startup (`mov bp, DGROUP / test bp, bp / ... int 21h AH=4Ah`) is Aztec's `begin.asm`;
- every function opens `mov ax, -locals / call $csav`;
- switches go through `$swt`;
- `*** Stack Overflow ***` is `$csav`'s stack check.

A.I. Design's source, as found later, also says it needs the Manx compiler
([virtuallyfun](https://virtuallyfun.com/2016/08/02/epyx-rogue-1-48/)). Only two
relocations exist, both DGROUP.

**Video.** CGA only:
- It asks for the mode (INT 10h AH=0Fh), then sets mode 4 for the title, reads
  `ROGUE.PIC` straight into B800:0000, and writes 3D8h for the cyan, red and white
  palette.
- It plays in mode 3, 80x25 text, on display page 3 (INT 10h AH=05h).
- It writes cells straight into B800:3000. It waits for the retrace bit at 3DAh first,
  so a real CGA shows no snow.
- It uses CP437 graphics for the walls, the rogue (the smiley, 01h) and the items.

**Sound.** The PC speaker, by hand. One routine toggles bit 1 of port 61h 300 times with
a `loop 50` delay between, and nothing else: no PIT channel 2, no music. It beeps when a
text field (the name, a file name) is full.

**Input.** The keyboard only:
- INT 16h AH=00h and 01h, through a small assembly wrapper. An extended key comes back as
  `scan | 80h`.
- The lock-key flags at 0040:0017. The status line shows NUM LOCK and CAP LOCK.
- Ctrl-Break: it hooks INT 23h.

**Timer and protection.** It hooks INT 1Ch. The handler:
- wipes the stack and halts if INT 1's vector is not zero (an anti-debugger check);
- runs a watchdog counter.

A checksum routine over the code segment sits next to it. Both pass as they are, because
the image in memory is the original's. No key-disk check has shown up in play. A.I.
Design's source has one (`oprotec.asm`), and the executable still holds a scrambled drive
A: file name.

**Saving.** `S` asks `Save file (press enter to default to "rogue.sav")`, writes
`rogue.sav` (about 29 KB) and exits. `ROGUE /R` shows the title and then
`Press space to restart game` (the original's prompt to swap floppies). It restores the
file, deletes it (a save is used once), and prints `Welcome back to the Dungeons of Doom!`.
Options go in `rogue.opt`, and the top ten in `rogue.scr`.

## The lift

`tools/lift.py` is the SQ1 and Stunts lifter cut down to one segment. It:
1. walks recursively from the entry point;
2. adds the near function pointers stored in DGROUP and in immediates;
3. runs `pcrecomp` lift16 over each function;
4. writes the C, a sorted address-to-function table for indirect calls, and the load
   image.

The result is 651 functions, 21,517 instructions, 0 undecodable targets and 0 unhandled
instruction forms. The walls, in the order they turned up:

### 1. `$csav` calls the rest of the function

```
caller:  call f
f:       mov ax, -locals
         call $csav           ; $csav: pop bx / push bp / mov bp,sp / add sp,ax /
         ...body... / ret     ;        push di / push si / call bx / pop si / pop di /
                              ;        mov sp,bp / pop bp / ret
```

`$csav` pops its return address and calls it, so a function's body runs as a
subroutine of its own prologue. lift16 pushes a sentinel rather than a real return
address, so `call bx` had nothing to go to. The fix has three parts:
- The walk stops a function at `call $csav` and makes the next address an entry of its
  own, the body.
- The call site becomes `aztec_csav(cpu, fn_body); return;`.
- `aztec_csav` (`src/machine.c`) does exactly what `$csav` does: the frame, the stack
  check, the body as a call, and the unwind.

300 functions are built this way.

### 2. `$swt` reads its table from after the call

`mov cx, N / call $swt` is followed by N-1 case words and then N target words (the last
is the default). `$swt` pops the table's address and runs `repnz scasw` on it.

The walk reads the table from the bytes after the call, and adds the targets as jump
table arms. The call becomes `aztec_swt(cpu, table)`, which does the search in guest
memory and leaves the target in CX. A synthetic `jmp cx` after it becomes a C `switch`
to the arms. There are 9 of these.

A first version paired each `$swt` call with the wrong table in a function that has
two of them. The rewrite now goes in address order.

### 3. `cmp N / jae` is N arms, not N+1

A dense switch, `sub ax,-2 / cmp ax,5 / jae default / ... jmp cs:[bx+T]`, has 5 arms.
`cmp/ja` has N+1. The bound came out one too many, so the sixth word, data, was
decoded as code. That gave 1,600 instructions of garbage and four "undecodable" targets.

### 4. Interrupt handlers have no prologue

The INT 1Ch and INT 23h handlers start `cli / push ds / push ax` and `push ax / call`. A
far pointer to them is built as `mov ax, offset` with the segment read from DGROUP:8
(where `begin.asm` keeps CS), or as `mov dx, offset` followed by `mov ax, 2523h /
int 21h`. An immediate followed within six instructions by either of those is now an
entry.

### 5. `sysint()` builds its INT on the stack

The runtime's software-interrupt call writes `int nn / mov bp,cs / mov ss,bp /
mov sp,imm / retf` into its own stack frame and far-calls it. `dispatch_far` recognises
that stub and runs the INT on the BIOS, restoring SS:SP as the stub would.

### 6. The display page

Play happens on page 3. INT 10h AH=05h now moves the 6845's start address, and the BIOS
text calls (cursor, write, scroll, teletype) take the page from BH, as the real BIOS
does. Before this fix the screen stayed black after the name prompt.

### 7. The beep has no time

The speaker routine's delay loop takes no emulated time once lifted, so 300 edges arrived
at the same moment and made no sound. `audio.c` now plays each hand-made edge of port 61h
as the half-period it took on a 4.77 MHz PC, about 180 µs, which gives a 2.8 kHz beep.
The game's time catches up afterwards.

## The machine (`src/`)

| File | What |
|---|---|
| `machine.c` | PIC, PIT, keyboard controller, IRQ delivery at loop back-edges, dispatch, `aztec_csav` / `aztec_swt` |
| `dos.c` | INT 21h (files in `saves/` first, the game folder read-only), INT 10h, INT 16h, INT 9 with shift states and the keypad |
| `video.c` | The CGA: text 40/80 with pages and the 6845 cursor, 320x200x4 and 640x200x2, ports 3D4h to 3DAh |
| `audio.c` | The PC speaker |
| `host.c` | The window (Win32 or SDL2), scripted keys, frame and text dumps |
| `port3ds.c` | The 3DS's screens and controls ([3ds.md](3ds.md)) |

Headless runs are deterministic. Every interrupt poll advances emulated time by 300 µs,
and DOS reports noon on 1 January 1985 plus that time. So the same keys always reach
the same dungeon, which is what `tools/conformance.py` relies on.
