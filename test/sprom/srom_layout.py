#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""
The SROM rev 13 layout, from the variable tables of a dongle image.

    srom_layout.py rtecdc.bin wl.ko > srom13_layout.txt

rtecdc.bin is the BCM4366c0's 10.10.122.309 (the Askey RTV1907's); its tables
are records of a name pointer, a revision mask, flags, a word offset and a
mask, closed by a null record. Of the names the image points at outside
itself, those of the rev 11 variables are taken from wl.ko's table of the same
records (pci_sromvars, the record whose offset, mask and flags match); the
others are the continuation records of a variable, which have no name.

Each output line is one record valid on rev 13:

    G|P  name|-  flags  word  mask

G for the global table, P for the per-chain one, whose words count from a
chain's block; '-' continues the variable before it (flags 0x1: the next
16 bits of its value, 0x100: its next array element). The bases of the
chains' blocks are not in the tables; the "pathbase" line has the four
words that the rev 13 globals leave free, 0x48 words each, which hold the
blocks on every map of the RTV1907.
"""
import hashlib
import struct
import sys

from elftools.elf.elffile import ELFFile
from elftools.elf.relocation import RelocationSection

IMAGE_MD5 = "a9c40bf93110a8a0f548ffe3579e1a7f"
RAMBASE = 0x200000
GLOBAL, PERPATH = 0xFA264, 0x7C53C
PATHBASE = (0x100, 0x148, 0x190, 0x200)
PATHWORDS = 0x48
REV = 13
SRFL_MORE, SRFL_ARRAY = 0x1, 0x100


def image_tables(path):
    fw = open(path, "rb").read()
    if hashlib.md5(fw).hexdigest() != IMAGE_MD5:
        sys.exit(f"{path}: not the 10.10.122.309 image")

    def name(ptr):
        o = ptr - RAMBASE
        if not 0 <= o < len(fw):
            return None
        s = fw[o:fw.index(b"\0", o)]
        return s.decode() if all(32 < c < 127 for c in s) else None

    def table(off):
        out = []
        while True:
            p, rm, fl, w, m = struct.unpack_from("<IIIHH", fw, off)
            if p == 0 and rm == 0:
                return out
            out.append([name(p) if p else "", p, rm, fl, w, m])
            off += 16
    return table(GLOBAL), table(PERPATH)


def elf_table(path, sym):
    e = ELFFile(open(path, "rb"))
    s = next(x for x in e.get_section_by_name(".symtab").iter_symbols()
             if x.name == sym)
    sec = e.get_section(s["st_shndx"])
    rel = {}
    for r in e.iter_sections():
        if isinstance(r, RelocationSection) and r["sh_info"] == s["st_shndx"]:
            st = e.get_section(r["sh_link"])
            for x in r.iter_relocations():
                rel[x["r_offset"]] = st.get_symbol(x["r_info_sym"])
    out = []
    for i in range(s["st_size"] // 16):
        o = s["st_value"] + 16 * i
        ptr, rm, fl, w, m = struct.unpack_from("<IIIHH", sec.data(), o)
        nm = None
        if o in rel:
            d = e.get_section(rel[o]["st_shndx"]).data()
            a = rel[o]["st_value"] + ptr
            nm = d[a:d.index(b"\0", a)].decode()
        out.append((nm, rm, fl, w, m))
    return out


def chains(table):
    """(head, [continuations]): a record with flags 0x1 or 0x100 is
    continued by the next one, whatever that one's revision mask"""
    i = 0
    while i < len(table):
        head, cont = table[i], []
        while table[i][3] & (SRFL_MORE | SRFL_ARRAY):
            i += 1
            cont.append(table[i])
        yield head, cont
        i += 1


def resolve(table, ref, empty):
    """Name the heads valid on REV whose name is outside the image"""
    by = {}
    for nm, rm, fl, w, m in ref:
        if nm:
            by.setdefault((w, m, fl), set()).add(nm)
    for head, _ in chains(table):
        if head[0] is None and head[1] != empty and head[2] & (1 << REV):
            c = by.get((head[4], head[5], head[3]), set())
            if len(c) != 1:
                sys.exit(f"no single name for {head[4]:#x}/{head[5]:#x}")
            head[0] = next(iter(c))


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    glob, path = image_tables(sys.argv[1])
    wl = elf_table(sys.argv[2], "pci_sromvars")
    wlp = elf_table(sys.argv[2], "perpath_pci_sromvars")
    # The continuations' pointer: the one most continuations share
    ptrs = [c[1] for _, cs in chains(glob + path) for c in cs if c[1]]
    empty = max(set(ptrs), key=ptrs.count)
    resolve(glob, wl, empty)
    resolve(path, wlp, empty)

    print(f"# SROM rev {REV}: {sys.argv[1].split('/')[-1]} 10.10.122.309, "
          f"tables at +{GLOBAL:#x} and +{PERPATH:#x}")
    print("pathbase " + " ".join(f"{b:#05x}" for b in PATHBASE) +
          f" words {PATHWORDS:#x}")
    for kind, t in (("G", glob), ("P", path)):
        for head, cont in chains(t):
            if not head[0] or not head[2] & (1 << REV):
                continue
            for i, (nm, _, _, fl, w, m) in enumerate([head] + cont):
                print(f"{kind} {nm if i == 0 else '-'} {fl:#06x} {w:#05x} {m:#06x}")


if __name__ == "__main__":
    main()
