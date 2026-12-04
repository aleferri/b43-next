#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""The channel switches of a capture's scan, after its TUNE-th tune (the
writes of 0x657: channel 1's SFO 965, 2 more each channel up to 13, 994 on
14), up to the first switch to channel LAST: each window from the switch's
first PHY operation (0x780) to the op before the MAC is enabled again, in
DIR/swCH.ops, and on stdout its first and last op, its channel and the
calibration's results wl holds at its start (calres.py), as lcn-trace's
environment.

    switches.py OPS DIR TUNE [LAST]
"""
import re
import sys

from calres import CalRes


def main():
    ops, out, tune = sys.argv[1], sys.argv[2], int(sys.argv[3])
    last = int(sys.argv[4]) if len(sys.argv) > 4 else None
    sfo = {965 + 2 * c: c + 1 for c in range(13)}
    sfo[994] = 14
    tunes = start = 0
    cal = CalRes()
    for line in open(ops):
        cal.feed(line)
        f = line.split()
        if len(f) < 5:
            continue
        n = int(f[1][1:])
        if ' PHY.WR addr=0x0657 ' in line:
            tunes += 1
            if tunes > tune:
                ch = sfo[int(f[5].split('=')[1], 16)]
        if tunes < tune:
            continue
        if ' PHY.RD addr=0x0780 ' in line and not start:
            start, win, env = n, [], cal.env()
        if tunes > tune and start and \
                re.search(r'MAC\.MCTRL val=0x\w*[13579bdf]\s*$', line):
            with open('%s/sw%d.ops' % (out, ch), 'w') as w:
                w.writelines(win)
            print(start, n - 1, ch, env)
            start = 0
            if ch == last:
                break
        if start:
            win.append(line)


main()
