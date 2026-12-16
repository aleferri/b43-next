# AX-PHY retrace: what is left

b67's NVRAM decoding (`b67-next/phy_ax_nvram.c`) is measured on b43-tools'
RAX50v2 guest (`qemu/rax50v2.md`, wl 17.10.188) against two captures: the
RAX50v2's 2.4 GHz one, and the RT-AX56U's of both slices (17.10.157). A run
with another band's capture answers wl's read-modify-writes with that
band's values: a bit wl derives from a read is checked on the capture of
its own slice.

## NVRAM

### rpcal: the cores' phase, for beamforming

With `rpcal2g` other than 0, of any value, wl runs a step more at 2.4 GHz:
radio 0x1f2 of each core cleared and restored, P 0x019e bit 1 set, a tone
loaded in PHY table 0x11. What it measures reaches no register, table or
SHM: on both captures the runs with and without it end the same, also with
every PHY and radio read from that step on served by a seeded generator.
`rpcal5gbN` runs nothing at 5 GHz. It is wl's own state, the phase between
the cores its beamformer steers with. TODO: with a beamformer in b67, the
measurement and its use.

### `swctrlmap4_cfg` other than 3

wl writes the same FEM map with 0, 2, 3, 4, 8 and 0x13 (the RAX50v2's
keys), another with 1, 5 and 7: at 2.4 GHz 1 drops the high nibble of the
`fem7to4` states. b67 maps 3 alone; the others keep the defaults.

### A maxp of 128 or more

wl's powers are 8-bit signed: a maxp of 128 or more, or a rate over 127
qdBm before the sideband floors or the cap of 120, wraps. At 128 exactly the
rate has wl's value of a disabled one, 0x80, and so do the set's MCS 0 to
7; over it the rate escapes the cap. Its tables are not modelled: b67 keeps
the defaults for that channel set.

### eLNA gains outside 2 to 4, bypass over the band's

P 0x06ee is not monotonic in them in wl, the same on both captures (259
runs of the RX keys, every output equal). b67 keeps the defaults.

### The beacon's word, SHM 0x0190

Inferred: the lowest legacy rate's byte twice. Neither guest beacons; an AP
run would show it.

### `sromrev` other than 18

With 19 wl writes another estimated power table (T 0x40/0x60). b67 assumes
18.

### `low_adc_rate_en`

Changes about 30 PHY and radio writes at 2.4 GHz; b67 does not read it.
