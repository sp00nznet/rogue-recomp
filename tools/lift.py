#!/usr/bin/env python3
"""
lift.py - lift Rogue (Epyx / A.I. Design, DOS, 1985) to C.

    py tools/lift.py            # game/ROGUE.EXE -> work/rogue/gen/

From the SQ1 and Stunts recomps' lifter, cut down to what this program is:
one small-model Aztec C (Manx) executable, not packed, no overlays, one code
segment at 0000 and DGROUP at 0D6D. The pipeline:

  1. discover    recursive descent from the entry point, plus the near code
                 pointers stored in DGROUP and in `mov reg, offset` / `push
                 offset` immediates (the command and daemon tables), plus
                 whatever a previous run recorded as a dispatch miss.
  2. lift        pcrecomp lift16.Lifter, one C function per entry point.
  3. emit        work/rogue/gen/: chunked C, prototypes, the address ->
                 function table indirect calls go through, and the load image.

Aztec C's function prologue is `mov ax, -locals / call $csav`, and $csav pops
its return address and *calls* it: the function body runs as a subroutine of
$csav, which then unwinds the frame and returns to the original caller. The
lifter pushes a sentinel, not a return address, so each `call $csav` becomes
`aztec_csav(cpu, <body>)` (src/machine.c), the body lifted as its own entry.
docs/lifting.md has the details.

The output is generated from your copy of the game and is never committed.
"""
import filecmp
import json
import os
import re
import shutil
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GAME = 'rogue'

# Where the program image goes in guest memory: the PSP at 0100, the image
# after it. Baked into the lifted C (relocated segment immediates), so the
# runtime must agree (src/dos.c).
PSP_SEG = 0x0100
LOAD_SEG = PSP_SEG + 0x10
NL = chr(10)
CHUNK = 40          # functions per generated .c file


def _pcrecomp_home():
    env = os.environ.get('PCRECOMP_HOME')
    cands = [env] if env else []
    cands += [os.path.join(os.path.dirname(ROOT), n) for n in ('pcrecomp', 'pcrecomp-main')]
    for c in cands:
        if c and os.path.isfile(os.path.join(c, 'tools', 'lift', 'lift16.py')):
            return os.path.abspath(c)
    sys.exit('cannot find the pcrecomp toolkit; set PCRECOMP_HOME to a checkout of\n'
             '  https://github.com/sp00nznet/pcrecomp')


PCR = _pcrecomp_home()
for sub in ('disasm', 'lift'):
    sys.path.insert(0, os.path.join(PCR, 'tools', sub))
import decode16                     # noqa: E402
decode16.WRAP_NEAR_TARGETS = True   # IP arithmetic wraps inside the segment
from decode16 import Decoder, OpType  # noqa: E402
import lift16                       # noqa: E402
from lift16 import Lifter           # noqa: E402

TERMINATORS = {'ret', 'retf', 'iret', 'hlt'}
JCC = {'jo', 'jno', 'jb', 'jae', 'je', 'jne', 'jbe', 'ja', 'js', 'jns', 'jp',
       'jnp', 'jl', 'jge', 'jle', 'jg', 'loop', 'loopz', 'loopnz', 'jcxz'}

# $csav: pop bx / push bp / mov bp,sp / add sp,ax / cmp sp,[stack limit] / ...
CSAV_SIG = bytes((0x5B, 0x55, 0x8B, 0xEC, 0x03, 0xE0))
# $swt: pop bx / push di / push es / mov di, cs / mov es, di / mov di, bx / mov bx, cx
SWT_SIG = bytes((0x5B, 0x57, 0x06, 0x8C, 0xCF, 0x8E, 0xC7, 0x8B, 0xFB, 0x8B, 0xD9))


class Image:
    def __init__(self, path):
        raw = open(path, 'rb').read()
        h = struct.unpack_from('<14H', raw, 0)
        assert raw[:2] == b'MZ', 'not an MZ executable'
        hdr = h[4] * 16
        end = h[2] * 512 - ((512 - h[1]) if h[1] else 0)
        self.img = raw[hdr:end]
        self.ss, self.sp, self.ip, self.cs = h[7], h[8], h[10], h[11]
        self.relocs = [struct.unpack_from('<HH', raw, h[12] + 4 * i) for i in range(h[3])]
        self.reloc_at = {s * 16 + o for o, s in self.relocs}
        # Aztec C's begin.asm: mov bp, DGROUP / test bp, bp / ...
        e = self.cs * 16 + self.ip
        assert self.img[e] == 0xBD, 'not the Aztec C startup (mov bp, DGROUP)'
        self.dgroup = struct.unpack_from('<H', self.img, e + 1)[0]
        self.code_end = self.dgroup * 16
        self._dec = None
        i = self.img.find(CSAV_SIG)
        assert 0 <= i < self.code_end and self.img.find(CSAV_SIG, i + 1) < 0, '$csav not found once'
        self.csav = i
        i = self.img.find(SWT_SIG)
        assert 0 <= i < self.code_end and self.img.find(SWT_SIG, i + 1) < 0, '$swt not found once'
        self.swt = i

    def decode(self, ip):
        if self._dec is None:
            self._dec = Decoder(self.img[:self.code_end], 0)
        if not 0 <= ip < self.code_end:
            return None
        self._dec.pos = ip
        try:
            return self._dec.decode_one()
        except (IndexError, KeyError):
            return None


def jump_table(im, fn, ins):
    """Arms of `jmp word cs:[bx+T]` after `cmp bx, N / ja`, as IPs; else None."""
    o = ins.op1
    if not (o and o.type == OpType.MEM and o.base == 'bx' and not o.index and o.seg == 'cs'):
        return None
    bound = None
    for j in [fn[a] for a in sorted(fn) if ins.address - 32 <= a < ins.address][-8:]:
        if (j.mnemonic == 'cmp' and j.op1 and j.op1.type == OpType.REG16 and j.op2
                and j.op2.type in (OpType.IMM8, OpType.IMM16)):
            after = fn.get(j.address + j.length)       # cmp N / ja: N+1 arms; cmp N / jae: N
            bound = (j.op2.disp & 0xFFFF) + (0 if after and after.mnemonic == 'jae' else 1)
    if not bound or bound > 0x400:
        return None
    t = o.disp & 0xFFFF
    return [struct.unpack_from('<H', im.img, t + 2 * k)[0] for k in range(bound)]


def discover(im, extra):
    """{entry ip: {ip: Instruction}}, {entry: {jmp ip: arms}}, [bad],
    {csav call ip: body ip}, {swt call ip: table ip}

    `mov cx, N / call $swt` is Aztec C's sparse switch: N-1 case words follow
    the call, then N target words (the last is the default). $swt pops the
    table's address and `jmp`s to the target; here the targets are arms of the
    enclosing function, as a jump table (see main)."""
    entries, work = set(), []

    def add(ip):
        if 0 <= ip < im.code_end and ip not in entries:
            entries.add(ip)
            work.append(ip)

    add(im.ip)
    pending = sorted(extra)
    bodies, tables, bad, csav_calls, swt_calls = {}, {}, [], {}, {}
    while work or pending:
        if not work:
            for ip in pending:
                add(ip)
            pending = []
            continue
        lin = work.pop()
        fn, tbl, todo = {}, {}, [lin]
        while todo:
            ip = todo.pop()
            if ip in fn:
                continue
            ins = im.decode(ip)
            if ins is None or ins.mnemonic == 'db':
                bad.append((ip, lin))
                continue
            fn[ip] = ins
            m, o = ins.mnemonic, ins.op1
            nxt = (ip + ins.length) & 0xFFFF
            if m in TERMINATORS or m == 'jmp far':
                continue
            if m == 'jmp':
                if o.type in (OpType.REL8, OpType.REL16):
                    todo.append(o.disp & 0xFFFF)
                else:
                    arms = jump_table(im, fn, ins)
                    if arms:
                        tbl[ip] = arms
                        todo.extend(arms)
                continue
            if m in JCC:
                todo.append(o.disp & 0xFFFF)
            elif m == 'call' and o and o.type == OpType.REL16:
                t = o.disp & 0xFFFF
                add(t)
                if t == im.csav:              # the rest of this function is its body
                    csav_calls[ip] = nxt
                    add(nxt)
                    continue
                if t == im.swt:
                    prev = fn.get(ip - 3)
                    assert prev and prev.mnemonic == 'mov' and repr(prev.op1) == 'cx', f'$swt at {ip:04X}: no mov cx'
                    n = prev.op2.disp & 0xFFFF
                    tt = nxt + 2 * n - 2
                    arms = [struct.unpack_from('<H', im.img, tt + 2 * k)[0] for k in range(n)]
                    swt_calls[ip] = nxt
                    tbl[ip + 1] = arms         # the synthetic `jmp cx` main() puts after the call
                    todo.extend(arms)
                    continue
            todo.append(nxt)
        bodies[lin] = fn
        tables[lin] = tbl
    return bodies, tables, bad, csav_calls, swt_calls


def opens_function(im, off):
    """Aztec C functions start `mov ax, imm / call $csav`, or `push bp / mov bp, sp`."""
    if not 0 <= off < im.code_end - 6:
        return False
    b = im.img[off:off + 6]
    if b[0] == 0xB8 and b[3] == 0xE8 and (off + 6 + struct.unpack_from('<h', b, 4)[0]) & 0xFFFF == im.csav:
        return True
    return b[:3] == bytes((0x55, 0x8B, 0xEC))


def code_pointers(im, bodies):
    """Near function pointers: words in DGROUP, and `mov reg, imm` / `push imm`
    immediates in code, that name a function opening (opens_function)."""
    out = set()
    for p in range(im.code_end, len(im.img) - 1):
        v = im.img[p] | im.img[p + 1] << 8
        if opens_function(im, v):
            out.add(v)
    for body in bodies.values():
        seq = [body[a] for a in sorted(body)]
        for k, ins in enumerate(seq):
            if ins.mnemonic not in ('mov', 'push'):
                continue
            for o in (ins.op1, ins.op2):
                if o is None or o.type != OpType.IMM16:
                    continue
                v = o.disp & 0xFFFF
                if opens_function(im, v):
                    out.add(v)
                elif v < im.code_end and im.decode(v) is not None and any(
                        _vector_use(j) for j in seq[k + 1:k + 7]):
                    out.add(v)                  # an interrupt handler (they open any way at all)
    return out


def _vector_use(j):
    """An instruction that says the offset just loaded is an interrupt vector:
    `mov ax, 25xxh` (DOS set vector, the handler in DX), or a read of DGROUP:8,
    where begin.asm keeps the code segment (the far pointer then goes into the
    vector table by hand)."""
    o1, o2 = j.op1, j.op2
    if j.mnemonic == 'mov' and o2 is not None and o2.type == OpType.IMM16 and repr(o1) == 'ax'             and (o2.disp >> 8) == 0x25:
        return True
    return j.mnemonic == 'mov' and o2 is not None and o2.type in (OpType.MEM, OpType.MOFFS)         and not o2.base and not o2.index and o2.seg in ('', 'ds') and (o2.disp & 0xFFFF) == 8


def smc_targets(bodies):
    """Code bytes written through a constant `cs:` address (self-modifying code)."""
    writes = {'mov', 'add', 'sub', 'and', 'or', 'xor', 'inc', 'dec', 'not', 'neg', 'pop', 'xchg'}
    out = set()
    for body in bodies.values():
        for ins in body.values():
            o = ins.op1
            if (ins.mnemonic in writes and o is not None and o.type in (OpType.MEM, OpType.MOFFS)
                    and o.seg == 'cs' and not o.base and not o.index):
                for k in range(o.size or 2):
                    out.add((o.disp + k) & 0xFFFF)
    return out


def load_misses(path):
    """seg:off lines as the runtime writes them (load-segment form)."""
    out = set()
    if os.path.exists(path):
        for line in open(path):
            if ':' in line:
                s, o = line.strip().split(':')[:2]
                if int(s, 16) == LOAD_SEG:
                    out.add(int(o, 16))
    return out


def _seal_fallthrough(insts):
    """Make a fallthrough edge an explicit jmp when its successor is not the
    next instruction in the list (two decodes of the same bytes)."""
    out = []
    for i, ins in enumerate(insts):
        out.append(ins)
        if ins.mnemonic in TERMINATORS or ins.mnemonic in ('jmp', 'jmp far'):
            continue
        nxt = (ins.address + ins.length) & 0xFFFF
        if i + 1 < len(insts) and insts[i + 1].address == nxt:
            continue
        j = decode16.Instruction()
        j.mnemonic, j.address, j.offset, j.length, j.raw = 'jmp', -1, ins.offset, 0, b''
        j.op1 = decode16.Operand(type=OpType.REL16, disp=nxt, size=2)
        out.append(j)
    return out


def sync(src, dst):
    """Move src's files over dst's, touching only those that differ."""
    os.makedirs(dst, exist_ok=True)
    changed = 0
    for f in os.listdir(dst):
        if not os.path.exists(os.path.join(src, f)):
            os.remove(os.path.join(dst, f)); changed += 1
    for f in os.listdir(src):
        a, b = os.path.join(src, f), os.path.join(dst, f)
        if os.path.exists(b) and filecmp.cmp(a, b, shallow=False):
            continue
        shutil.copyfile(a, b); changed += 1
    shutil.rmtree(src)
    return changed


def main():
    src = os.path.join(ROOT, 'game', 'ROGUE.EXE')
    if not os.path.exists(src):
        sys.exit(f'{src} not found -- run Setup (it copies ROGUE.EXE from your Steam copy) '
                 'or copy your own ROGUE.EXE, ROGUE.PIC and ROGUE.SCR into game/')
    work = os.path.join(ROOT, 'work', GAME)
    out = os.path.join(work, 'gen')
    os.makedirs(work, exist_ok=True)
    im = Image(src)

    extra = load_misses(os.path.join(work, 'misses.txt'))
    extra |= load_misses(os.path.join(ROOT, 'tools', 'rogue_seeds.txt'))
    fps = set()
    while True:
        bodies, tables, bad, csav_calls, swt_calls = discover(im, extra | fps)
        more = code_pointers(im, bodies) - fps
        if not more:
            break
        fps |= more
    entries = sorted(bodies)
    print(f'ROGUE.EXE: DGROUP {im.dgroup:04X}, $csav at {im.csav:04X}, {len(entries)} functions '
          f'({len(csav_calls)} $csav bodies), {sum(len(b) for b in bodies.values())} instructions, '
          f'{len(fps)} stored code pointers, {sum(len(t) for t in tables.values())} switch tables '
          f'({len(swt_calls)} $swt)')
    if bad:
        print(f'  {len(bad)} undecodable targets, first: ' + ', '.join(f'{i:04X} (in fn_{l:05X})' for i, l in bad[:5]))

    names = {lin: f'fn_{lin:05X}' for lin in entries}
    lifter = Lifter(known_funcs=names, reloc_words=im.reloc_at, load_seg=LOAD_SEG)
    lifter.far_base = 0
    lifter.dispatch = True
    lifter.iret_frame = True
    lifter.smc_imm = smc_targets(bodies)
    lift16.DIV0_FN = 'recomp_div0'
    lift16._CODE_SEG = '0000'
    csav_name, swt_name = names[im.csav], names[im.swt]

    tmp = out + '.new'
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    unhandled, files = {}, []
    for ci in range(0, len(entries), CHUNK):
        path = os.path.join(tmp, f'recomp_{ci // CHUNK:03d}.c')
        files.append(path)
        with open(path, 'w') as f:
            f.write('/* generated by tools/lift.py from your own copy of the game -- do not commit */\n')
            f.write('#include "lifted.h"\n\n')
            for lin in entries[ci:ci + CHUNK]:
                insts = []
                for ins in _seal_fallthrough([bodies[lin][a] for a in sorted(bodies[lin])]):
                    insts.append(ins)
                    if ins.address in swt_calls:   # $swt leaves cx = the target: a switch on it
                        j = decode16.Instruction()
                        j.mnemonic, j.address, j.offset, j.length, j.raw = 'jmp', ins.address + 1, ins.address + 1, 0, b''
                        j.op1 = decode16.Operand(type=OpType.REG16, reg=1, size=2)
                        insts.append(j)
                lifter.jump_tables = {ip: arms for ip, arms in tables[lin].items()}
                body = lifter.lift_function(names[lin], insts, 0, entry_addr=lin)
                # `call $csav` here: the rest of the function is its own entry
                for ip, nxt in csav_calls.items():
                    if ip in bodies[lin]:
                        body, n = re.subn(rf'\b{csav_name}\(cpu\);', f'aztec_csav(cpu, {names[nxt]}); return;', body, count=1)
                        assert n == 1, f'{names[lin]}: no $csav call to rewrite'
                # `call $swt` here: aztec_swt (src/machine.c) does the search, cx is the arm
                for ip, table in sorted(swt_calls.items()):      # in address order, as lift16 emits them
                    if ip in bodies[lin]:
                        body, n = re.subn(rf'\b{swt_name}\(cpu\);', f'aztec_swt(cpu, 0x{table:04X});', body, count=1)
                        assert n == 1, f'{names[lin]}: no $swt call to rewrite'
                for line in body.split('\n'):
                    if 'UNHANDLED' in line or 'needs dispatch' in line:
                        k = line.split('/*')[-1].strip(' */')
                        unhandled[k] = unhandled.get(k, 0) + 1
                f.write(body + '\n\n')

    # near calls into nothing (bytes decoded past a call that never returns): stub, logged
    near = set()
    for path in files:
        near |= set(re.findall(r'\b(resn?_[0-9A-F]{6})\(cpu\)', open(path).read()))
    near -= set(names.values())
    if near:
        with open(files[-1], 'a') as f:
            f.write('#include <stdio.h>\n')
            for n in sorted(near):
                f.write(f'void {n}(CPU *cpu) {{ cpu->sp += 2; fprintf(stderr, "[miss] near call {n}\\n"); }}\n')
        print(f'  {len(near)} near calls into nothing (stubbed, logged)')

    with open(os.path.join(tmp, 'recomp_all.h'), 'w') as f:
        f.write('/* generated by tools/lift.py -- do not commit */\n#pragma once\n')
        f.write(f'#define SEG_0000 0x{LOAD_SEG:04X}\n')
        for lin in entries:
            f.write(f'void {names[lin]}(CPU *cpu);\n')
        for n in sorted(near):
            f.write(f'void {n}(CPU *cpu);\n')
    with open(os.path.join(tmp, 'recomp_dispatch.c'), 'w') as f:
        f.write('/* generated by tools/lift.py -- do not commit */\n#include "lifted.h"\n')
        f.write(f'const uint16_t g_load_seg = 0x{LOAD_SEG:04X};\n')
        f.write(f'const uint16_t g_psp_seg = 0x{PSP_SEG:04X};\n')
        f.write(f'const uint16_t g_entry_cs = 0x{im.cs:04X}, g_entry_ip = 0x{im.ip:04X};\n')
        f.write(f'const uint16_t g_entry_ss = 0x{im.ss:04X}, g_entry_sp = 0x{im.sp:04X};\n')
        f.write(f'const char g_game_id[] = "{GAME}";\n')
        f.write(f'const unsigned g_func_count = {len(entries)};\n')
        f.write('const RecompFunc g_funcs[] = {\n')
        for lin in entries:
            f.write(f'  {{0x{lin:05X}, {names[lin]}}},\n')
        f.write('};\n')
    # The load module: the code is lifted, but the image's data is loaded and
    # relocated at boot exactly as DOS would.
    with open(os.path.join(tmp, 'image.c'), 'w') as f:
        f.write('/* generated by tools/lift.py -- do not commit */' + NL + '#include <stdint.h>' + NL)
        f.write(f'const unsigned g_image_len = {len(im.img)};' + NL)
        f.write(f'const unsigned g_nrelocs = {len(im.relocs)};' + NL)
        f.write('const uint16_t g_relocs[][2] = {' + ','.join(f'{{0x{o:X},0x{s:X}}}' for o, s in im.relocs) + '};' + NL)
        f.write('const uint8_t g_image[] = {' + NL)
        for i in range(0, len(im.img), 32):
            f.write(','.join(str(b) for b in im.img[i:i + 32]) + ',' + NL)
        f.write('};' + NL)
    json.dump({'game': GAME, 'dgroup': im.dgroup, 'functions': len(entries),
               'csav_bodies': len(csav_calls), 'instructions': sum(len(b) for b in bodies.values()),
               'unhandled': unhandled, 'undecodable': len(bad)},
              open(os.path.join(work, 'lift.json'), 'w'), indent=1)
    if unhandled:
        print(f'  unhandled instruction forms: {sum(unhandled.values())} ({len(unhandled)} kinds), '
              f'first: {list(unhandled)[:6]}')
    else:
        print('  0 unhandled instruction forms')
    changed = sync(tmp, out)
    print(f'  -> {out} ({len(files)} files, {changed} changed)')


if __name__ == '__main__':
    main()
