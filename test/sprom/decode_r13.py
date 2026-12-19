#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""
Decode a SROM rev 13 image with srom13_layout.txt, as the stock firmware's
tables describe it: an NVRAM dump and the raw words, for ./test.

    decode_r13.py srom13_layout.txt map.bin NVRAM_OUT SROM_OUT

map.bin is the image as BCA boards keep it, little-endian words. A
variable's records are mask-and-shifted; flags 0x1 put the next record's
field 16 bits higher, 0x100 make it an array; an ETHADDR (0x20) is three
words, high byte first. A variable all of whose fields are all ones is left
out when it has flags 0x2, as the firmware does.
"""
import struct
import sys

SRFL_MORE, SRFL_NOFFS, SRFL_ETHADDR, SRFL_ARRAY = 0x1, 0x2, 0x20, 0x100


def load_layout(path):
    bases, recs = None, []
    for line in open(path):
        f = line.split()
        if not f or f[0].startswith("#"):
            continue
        if f[0] == "pathbase":
            bases = [int(x, 0) for x in f[1:5]]
            continue
        recs.append((f[0], None if f[1] == "-" else f[1],
                     int(f[2], 0), int(f[3], 0), int(f[4], 0)))
    return bases, recs


def variables(recs, kind):
    """(name, [(flags, word, mask), ...]) of one table"""
    out = []
    for k, nm, fl, w, m in recs:
        if k != kind:
            continue
        if nm is None:
            out[-1][1].append((fl, w, m))
        else:
            out.append((nm, [(fl, w, m)]))
    return out


def field(words, w, m):
    return (words[w] & m) >> ((m & -m).bit_length() - 1)


def value(words, base, recs):
    """The text of one variable, or None"""
    fl0 = recs[0][0]
    if fl0 & SRFL_ETHADDR:
        b = []
        for i in range(3):
            v = words[base + recs[0][1] + i]
            b += [v >> 8, v & 0xff]
        return ":".join(f"{x:02x}" for x in b)
    items, cur, shift, all_ones = [], 0, 0, True
    for fl, w, m in recs:
        v = field(words, base + w, m)
        all_ones &= v == m >> ((m & -m).bit_length() - 1)
        cur |= v << shift
        if fl & SRFL_MORE:
            shift += 16
            continue
        items.append(cur)
        cur, shift = 0, 0
        if not fl & SRFL_ARRAY:
            break
    if fl0 & SRFL_NOFFS and all_ones:
        return None
    if len(items) > 1:
        return ",".join(f"{x:#x}" for x in items)
    return str(items[0])


def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    bases, recs = load_layout(sys.argv[1])
    data = open(sys.argv[2], "rb").read()
    words = struct.unpack(f"<{len(data) // 2}H", data)
    if len(words) != 590 or words[-1] & 0xff != 13:
        sys.exit(f"{sys.argv[2]}: not a 590-word rev 13 image")

    # The revision is the low byte of the last word, not a variable
    nv = ["sromrev=13"]
    for nm, r in variables(recs, "G"):
        v = value(words, 0, r)
        if v is not None:
            nv.append(f"{nm}={v}")
    for c, base in enumerate(bases):
        for nm, r in variables(recs, "P"):
            v = value(words, base, r)
            if v is not None:
                nv.append(f"{nm}{c}={v}")
    with open(sys.argv[3], "w") as f:
        f.write("\n".join(nv) + "\n")
    with open(sys.argv[4], "w") as f:
        for i in range(0, len(words), 8):
            f.write(f"srom[{i}]: " +
                    " ".join(f"0x{x:04x}" for x in words[i:i + 8]) + "\n")


if __name__ == "__main__":
    main()
