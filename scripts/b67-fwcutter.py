#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""
Write b67's firmware files from a dongle firmware image of Broadcom's.

    scripts/b67-fwcutter.py rtecdc.bin OUTDIR

The image is recognised by its MD5; the files go to OUTDIR, to be installed
in /lib/firmware/b67/. The first image of the table was checked against the
accesses of its own firmware at its boot: the ucodes are what the firmware
loads through the object window, the initvals the records it writes after
them, in the order initvals, initvalsx, bsinitvals. The second one has each
ucode's size in the word after it, and a second pair of ucodes, at 0x97a40
and 0xa2d68, that the firmware does not load on the Aruba AP-344.

The 10.28.2 image also has the program and data of the PHY's VASIP, which
its firmware loads once at its attach through PHY table 0x30: cell 0x8000 =
0, the program from cell 0, cell 0x8000 = 4, the data from cell 0x3400
(b43-next-traces bcm43465-rev4/aruba-ap344: traces/efw-2g and efw-5g; the same words in
both). The program file has the words as a ucode file; the data file is
records of a count, a cell of table 0x30 and the words, each a big-endian u32.
The RTV1907's firmware loads another program (its trace efw-full); without
its image here, its offsets are not known, so it has no VASIP files.

In the image an initvals table is little-endian records of a u16 offset, a
u16 size and a u32 value, closed by offset 0xffff. A b67 file is the header
of b67_fw_header, then the ucode's 32-bit words, big-endian (the image has them
little-endian), or the initvals records as b67_write_initvals() reads them.
"""

import hashlib
import os
import struct
import sys

IV_32BIT = 0x8000

# Of each image: the ucodes (offset, bytes) and the initvals tables (offset)
IMAGES = {
    # BCM4366c0 10.10.122.309 (r673690), FWID 01-ec09f002, ucode 1128.13905:
    # /etc/wlan/dhd/4366c0/rtecdc.bin of the Askey RTV1907
    "a9c40bf93110a8a0f548ffe3579e1a7f": {
        "name": "BCM4366c0 10.10.122.309",
        "ucode": {
            "ucode65": (0xa0e98, 0xa888),
            "ucodex65": (0xab720, 0x21e0),
        },
        "iv": {
            "ac33initvals65": 0x7d244,
            "ac33initvalsx65": 0x7ee1c,
            "ac33bsinitvals65": 0x7cfac,
        },
    },
    # BCM4366c0 10.28.2 (r769115), FWID 01-d2cbb8fd, ucode 1128.17924:
    # linux-firmware's brcm/brcmfmac4366c-pcie.bin
    "e3bb4457082aa54769253e9168db2269": {
        "name": "BCM4366c0 10.28.2",
        "ucode": {
            "ucode65": (0x87ff0, 0xae38),
            "ucodex65": (0x9550c, 0x2530),
        },
        "iv": {
            "ac33initvals65": 0x930bc,
            "ac33initvalsx65": 0x94f3c,
            "ac33bsinitvals65": 0x92e2c,
        },
        # The 15160 cells the traces write from cell 0 of table 0x30
        "vasip": {
            "vasip_pmw65": (0xd6d38, 15160 * 4),
        },
        # The 576 cells the traces write from cell 0x3400 of table 0x30
        "vasipdata": {
            "vasip_dmw65": [(0xd5b34, 576, 0x3400)],
        },
    },
}


def header(kind, size):
    return struct.pack(">BBxxI", ord(kind), 1, size)


def ucode(image, off, size):
    if size % 4 or off + size > len(image):
        raise ValueError(f"ucode at {off:#x}: {size} bytes out of the image")
    words = struct.unpack_from(f"<{size // 4}I", image, off)
    return header("u", size) + struct.pack(f">{size // 4}I", *words)


def vasipdata(image, records):
    out = []
    for off, count, cell in records:
        if off + 4 * count > len(image):
            raise ValueError(f"VASIP data at {off:#x}: out of the image")
        words = struct.unpack_from(f"<{count}I", image, off)
        out.append(struct.pack(f">II{count}I", count, cell, *words))
    data = b"".join(out)
    return header("u", len(data)) + data


def initvals(image, off):
    out = []
    while True:
        addr, size, value = struct.unpack_from("<HHI", image, off)
        off += 8
        if addr == 0xffff:
            break
        if addr >= 0x1000 or size not in (2, 4) or \
           (size == 2 and value > 0xffff):
            raise ValueError(f"initvals record at {off - 8:#x}: "
                             f"{addr:#x}/{size}/{value:#x}")
        if size == 4:
            out.append(struct.pack(">HI", addr | IV_32BIT, value))
        else:
            out.append(struct.pack(">HH", addr, value))
    return header("i", len(out)) + b"".join(out)


def main():
    if len(sys.argv) != 3:
        sys.exit(f"usage: {sys.argv[0]} rtecdc.bin OUTDIR")
    image = open(sys.argv[1], "rb").read()
    md5 = hashlib.md5(image).hexdigest()
    desc = IMAGES.get(md5)
    if desc is None:
        sys.exit(f"{sys.argv[1]}: unknown image (MD5 {md5})")

    files = {n: ucode(image, *u) for n, u in desc["ucode"].items()}
    files.update({n: initvals(image, o) for n, o in desc["iv"].items()})
    files.update({n: ucode(image, *v)
                  for n, v in desc.get("vasip", {}).items()})
    files.update({n: vasipdata(image, r)
                  for n, r in desc.get("vasipdata", {}).items()})

    os.makedirs(sys.argv[2], exist_ok=True)
    print(desc["name"])
    for name, data in files.items():
        path = os.path.join(sys.argv[2], name + ".fw")
        with open(path, "wb") as f:
            f.write(data)
        print(f"  {path}: {len(data)} bytes")


if __name__ == "__main__":
    main()
