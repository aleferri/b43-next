#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""The turns of wl's 1 s watchdog with the TX power control on, from its
read of 0x4a4 to the second sense value (0x477): each turn's ops in
DIR/FIRST.ops, and on stdout its first and last op and the frame count wl
holds before it, from its last turn-on of the control or estimate.

    watchdogs.py OPS DIR
"""
import re
import sys

OP = re.compile(r'#(\d+)\s+cpu\d+ (\S+) (?:addr|off)=0x([0-9a-f]+) val=0x([0-9a-f]+)')


def main():
    lines, ops = [], []
    for line in open(sys.argv[1]):
        m = OP.search(line)
        if m and not (m[2] == 'REG.RD' and m[3] == '0160'):
            lines.append(line)
            ops.append((int(m[1]), m[2], int(m[3], 16), int(m[4], 16)))
    cnt = 0
    for i, (n, cls, a, v) in enumerate(ops[:-2]):
        shm = ops[i + 1][1:3] == ('OBJ.RD', 0xe0)
        if cls == 'RAD.WR' and a == 0x11f and shm:
            cnt = ops[i + 1][3]
        if (cls, a) == ('PHY.RD', 0x4a4) and shm and \
                ops[i + 2][1:3] == ('PHY.RD', 0x4a5):
            j = next((k for k in range(i, len(ops))
                      if ops[k][1:3] == ('PHY.RD', 0x477)), None)
            if j is None:
                break
            with open('%s/%d.ops' % (sys.argv[2], n), 'w') as w:
                w.writelines(lines[i:j + 1])
            print(n, ops[j][0], cnt)
            if any(o[1:3] == ('PHY.WR', 0x4a4) for o in ops[i:j]):
                cnt = ops[i + 1][3]


main()
