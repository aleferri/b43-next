#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""
The capture of efw-monitor-dbg and the harness's output, as ops.

    trace.py ops EFW OUT              decode (EFW may be .gz)
    trace.py oracle OPS LO HI OUT     the reads of seq LO to HI, the harness's
                                      oracle
    trace.py cut OPS LO HI OUT        the ops of seq LO to HI, without seq and
                                      PC, to compare
    trace.py score WANT GOT [N] [--min P]
                                      how many of WANT's ops GOT has, in order,
                                      and the first N differences; fails
                                      under P percent

An op is one access, or two of a port: PHY.WR/RD a= v= (the address port
0x3fc, data 0x3fe; a 32-bit write of the address port carries the value in
its high half), RAD.WR/RD (0x3d8, 0x3da), OBJ.WR/RD sel= o= w= v= (0x160,
0x164 and 0x166, o in bytes, with the auto-increment bits), REG.WR/RD off=
w= v= for the rest. A gap record of the capture is a MARK.
"""
import gzip
import subprocess
import sys

AUTOINC_R = 0x02000000
AUTOINC_W = 0x01000000


def decode(lines, out):
    phy_addr = rad_addr = obj_ctl = None
    for line in lines:
        if line.startswith('#'):
            out.write('MARK ' + line[1:].strip() + '\n')
            continue
        f = line.split()
        if len(f) < 6:
            continue
        seq, pc, off, op, val = f[0], f[1], f[3], f[4], f[5]
        if not off.startswith('d11+'):
            continue
        off = int(off[4:], 16)
        rw, w = op[0], int(op[1])
        v = None if val.startswith('-') else int(val, 16)
        pre = f'{seq} {pc} '
        unk = '????'
        if off == 0x3fc and rw == 'W':
            if w == 4:
                phy_addr = v & 0xffff
                out.write(pre + f'PHY.WR a={phy_addr:04x} v={v >> 16:04x}\n')
            else:
                phy_addr = v
            continue
        if off == 0x3fe:
            a = unk if phy_addr is None else f'{phy_addr:04x}'
            s = unk if v is None else f'{v:04x}'
            out.write(pre + f"PHY.{'WR' if rw == 'W' else 'RD'} a={a} v={s}\n")
            continue
        if off == 0x3d8 and rw == 'W':
            rad_addr = v
            continue
        if off == 0x3da:
            a = unk if rad_addr is None else f'{rad_addr:04x}'
            s = unk if v is None else f'{v:04x}'
            out.write(pre + f"RAD.{'WR' if rw == 'W' else 'RD'} a={a} v={s}\n")
            continue
        if off == 0x160:
            if rw == 'W':
                obj_ctl = v
            continue
        if off in (0x164, 0x166) and obj_ctl is not None:
            sel = (obj_ctl >> 16) & 0xff
            word = obj_ctl & 0xffff
            o = word * 4 + (2 if off == 0x166 else 0)
            s = unk if v is None else (f'{v:08x}' if w == 4 else f'{v:04x}')
            out.write(pre + f"OBJ.{'WR' if rw == 'W' else 'RD'} sel={sel} "
                      f'o={o:04x} w={w} v={s}\n')
            if (rw == 'W' and obj_ctl & AUTOINC_W) or \
               (rw == 'R' and obj_ctl & AUTOINC_R):
                if w == 4 or off == 0x166:
                    obj_ctl = (obj_ctl & ~0xffff) | ((word + 1) & 0xffff)
            continue
        s = unk if v is None else (f'{v:08x}' if w == 4 else f'{v:04x}')
        out.write(pre + f"REG.{'WR' if rw == 'W' else 'RD'} off={off:03x} "
                  f'w={w} v={s}\n')


def ops_range(path, lo, hi):
    for line in open(path):
        f = line.split()
        if f[0] == 'MARK':
            continue
        s = int(f[0], 16)
        if s < lo:
            continue
        if s >= hi:
            break
        yield f


def key(f):
    c = f[2]
    if c.startswith('PHY'):
        return 'P:' + f[3][2:]
    if c.startswith('RAD'):
        return 'R:' + f[3][2:]
    if c.startswith('OBJ'):
        return f'O:{f[3][4:]}:{f[4][2:]}:{f[5][2:]}'
    return f'M:{f[3][4:]}:{f[4][2:]}'


def wildcards(want, got):
    """The ops whose value the capture does not have: no value, either side"""
    wild = set()
    for line in open(want):
        if line.rstrip().endswith('v=????'):
            wild.add(line.rsplit(' ', 1)[0])
    if not wild:
        return want, got
    out = []
    for path in (want, got):
        dst = path + '.w'
        with open(path) as i, open(dst, 'w') as o:
            for line in i:
                head = line.rstrip().rsplit(' ', 1)[0]
                o.write(head + ' v=*\n' if head in wild else line)
        out.append(dst)
    return out


def main():
    cmd = sys.argv[1]
    if cmd == 'ops':
        src = sys.argv[2]
        op = gzip.open if src.endswith('.gz') else open
        with op(src, 'rt') as i, open(sys.argv[3], 'w') as o:
            decode(i, o)
    elif cmd == 'oracle':
        lo, hi = int(sys.argv[3], 16), int(sys.argv[4], 16)
        with open(sys.argv[5], 'w') as o:
            for f in ops_range(sys.argv[2], lo, hi):
                if f[2].endswith('.RD') and not f[-1].endswith('?'):
                    o.write(f'{key(f)} {f[-1][2:]}\n')
    elif cmd == 'cut':
        lo, hi = int(sys.argv[3], 16), int(sys.argv[4], 16)
        with open(sys.argv[5], 'w') as o:
            for f in ops_range(sys.argv[2], lo, hi):
                o.write(' '.join(f[2:]) + '\n')
    elif cmd == 'score':
        args = sys.argv[2:]
        least = None
        if '--min' in args:
            k = args.index('--min')
            least = float(args[k + 1])
            del args[k:k + 2]
        want, got = wildcards(args[0], args[1])
        nshow = int(args[2]) if len(args) > 2 else 0
        nw = sum(1 for _ in open(want))
        ng = sum(1 for _ in open(got))
        d = subprocess.run(['diff', want, got], capture_output=True,
                           text=True).stdout.splitlines()
        miss = sum(1 for x in d if x.startswith('<'))
        extra = sum(1 for x in d if x.startswith('>'))
        pct = 100.0 * (nw - miss) / max(nw, 1)
        print(f'{nw - miss}/{nw} ops of the capture in order '
              f'({pct:.2f}%), {extra} of {ng} not in it')
        shown = 0
        for x in d:
            if x[0].isdigit():
                shown += 1
                if shown > nshow:
                    break
            if shown:
                print(x)
        if least is not None and pct < least:
            sys.exit(f'  under {least}%')
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
