#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""
Write b67's firmware files from a dongle firmware image of Broadcom's.

    scripts/b67-fwcutter.py rtecdc.bin OUTDIR

The image is recognised by its MD5; the files go to OUTDIR, to be installed
in /lib/firmware/b67/. Each image of the table was checked against the
accesses of its own firmware at its boot: the ucodes are what the firmware
loads through the object window, the initvals the records it writes after
them, in the order initvals, initvalsx, bsinitvals.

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
}


def header(kind, size):
    return struct.pack(">BBxxI", ord(kind), 1, size)


def ucode(image, off, size):
    if size % 4 or off + size > len(image):
        raise ValueError(f"ucode at {off:#x}: {size} bytes out of the image")
    words = struct.unpack_from(f"<{size // 4}I", image, off)
    return header("u", size) + struct.pack(f">{size // 4}I", *words)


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

    os.makedirs(sys.argv[2], exist_ok=True)
    print(desc["name"])
    for name, data in files.items():
        path = os.path.join(sys.argv[2], name + ".fw")
        with open(path, "wb") as f:
            f.write(data)
        print(f"  {path}: {len(data)} bytes")


if __name__ == "__main__":
    main()
