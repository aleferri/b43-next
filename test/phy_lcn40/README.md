# test/phy_lcn40 — the LCN40-PHY against wl's bus

`../phy_lcn` for the LCN40-PHY: its Makefile, bus (`trace.cpp`) and stubs
(`stubs.c`), with this directory's `flows.c`, which compiles `phy_lcn40.c`
and puts a BCM43142 (chip rev 1, core rev 33, LCN40-PHY rev 3, radio 2065
rev 0) on that bus. The capture is the HP 2230's under
`$TRACES/bcm43142-rev1/hp-2230`.

```sh
make K=... KG=...        # the kernel headers, see ../integration/README.md
./gates.sh --min-block 8 --gap-tol 2   # the init, the switches, the watchdog, the down
./lcn40-trace full OPS FIRST LAST [-v | -o TRACE]
```

`gates.sh` needs `$TRACE_TOOLS` for `mmio2ops` and `tracelib`; `GATE_TMP=DIR`
keeps the window's ops, the decoded SROM and b43's trace.

## The capture and the board

`traces/mmio-attach/attach.txt.gz` is an x86 mmiotrace of wl's attach and
`up`, without marks. The board values come from the SROM, rev 10:
`srom.txt`, through `../sprom/decode_r8`, `decode_r9` and `decode_r10`, as
the `LCN_NVRAM` the harness reads (`boardflags=0x400201`,
`boardflags2=0x800`, `ccode=XT`).

wl writes a PHY register in one 32-bit access to 0x3fc, the address in the
low half and the value in the high one, and in a read-modify-write the value
alone, after the read, as `phy_lcn40.c` does; mmio2ops and `trace.cpp` print
both as `PHY.WR`.

## From the PHY init through wl's first MAC enable

The window runs from wl's first PHY operation after its ucode upload to the
op before its first MAC enable, after its calibrations: #3395-#38599. b43
runs the PHY calls of its core in its order, as `../phy_lcn` does in flow
`full`, on channel 1, the one wl writes to the SHM before its init (#3393).

On 2026-12-15, `--min-block 8 --gap-tol 2`:

| capture | raw | PHY+radio |
|---|---|---|
| attach | 30615/32535 = 94.10% | 29857/29949 = 99.69% |

The 46 values that differ are the rates' offsets, see below.

b43 follows wl through the radio's switch on, the static tables, the TX gain
table, the switch control table, the power offsets, the PAPD table's clear,
the baseband init with the TX gains of index 40, the 2065's static registers,
its RC calibration's three passes, the filters' codes from it, the clear of
the TX power offsets, the idle TSSI estimate, the power of each TSSI and the
hardware power control on (#3395-#9219), then the channel switch: the 2065's
tune, the TX filters, the channel's tweaks and the temperature sense
(#9220-#9691), which b43 makes inside the init as wl does, then the periodic
calibration: deaf, the PLL's update, another sense, the TX I/Q-LO calibration
with its coefficients into the TX power table, another idle TSSI estimate,
and the PAPD calibration's search of the TX index, twelve calibrations with
their RX gain search, back to the hardware control (#9692-#36238), and the
init's end: the RX gains, a tune pulse, a sense (#36252-#36520), and the TX
power check of mac80211's first config: the control off, the rates' offsets
at 0x340 and the MACs' at 0x80 (0, then -12), the target 0x24 in 0x4a7,
the control back on with them (#37910-#38507).

The rates' offsets are the LCN-PHY's, from the SROM's rev 9 rates, at wl's
target of 36 qdBm, under the channel's limit from Linux's regulatory: wl's
locale for ccode XT caps them lower on every channel of its scans. Of the
SROM, as the changes of its words by pmap
(b43-tools, branch `vchip`) show (2026-11-30): the CCK power offset goes to 0x4d0 at the idle TSSI estimate,
not to the CCK rates' offsets, whose 22 over their power no word moves; the
target stays within what the PA's curve reaches, from TSSI 125 to TSSI 7.
b43 does not follow what moves with a `maxp2ga0` of 0x80 or more (the
rates' offsets), a `tssipos2g` of 1 (the whole TSSI setup), an `aa2g` other
than 3 (0x44d and 0x471), a `txchain` other than 1 (the PHY control words
in the SHM), an `rxchain` of 2 (the target) and a byte 1 of
`swctrlmap_2g`'s last word other than 2 (the switch table), and warns. The rest of that map builds the switch table and 0x4e2 as
wl does, on all of pmap's changes of its words.

Each channel's first switch of wl's scans, flow `switch` after the init's
(`LCN_PRIME`), from wl's write of the channel to the SHM to the op before
its release of the forced HT clock: all of the 14 channels' PHY and radio
ops but the rates' offsets (2026-12-04: 92.35% on channel 14, 95.34% on 12
and 13, 95.53% on 1, 96.29% on the others). The switch's dividers are functions of the
frequency that give the values of all 14 channels; what else the tune writes
per channel is a table from the capture. After the tune, its frame count and
`b43_mac_enable()`'s place in `b43_op_config()`, wl writes back the
calibration's results, sets the RX path up as at the init's end and makes
the TX power check, which b43 makes in `channel_calibrate`. Around it wl
forces the HT clock before it writes the channel and releases it before the
MAC's enable, which `../integration/hp2230.sh` scores.

Of the capture's 312 switches after the init, the 154 before its first
periodic calibration (#452224), flow `switch` with the start index and the
RX gain's step the watchdog left (`LCN_TSSI_IDX`, `LCN_RXGAIN_ADJ`): 154 at
100% (2026-11-30), with 0xa53 and 0xa52 by the sense values as wl writes
them, 0x31fb and 0x1f78 above a sum, 0x31fd and 0x1fb8 below. After that
calibration wl writes back its new results.

## 40 MHz

Three qemu-vfio captures of another wl as an AP on the same board, in one
guest, decoded by `mmio2ops --format qemu-vfio`: the attach and an up at
40 MHz on channel 3 (secondary above), then an up on channel 9 (secondary
below), then one at 20 MHz on channel 3. Its microcode is 986.137, not
832.127, and its ccode IT, not XT. The 20 MHz up tells what changes with
the width from what changes with the driver, against the attach capture
above; b43 follows the width's changes only. They are not in
b43-next-traces yet.

Flow `full` with `LCN_BW=40` (`LCN_SEC=-1` for the secondary below), on the
first up, from its first PHY operation to the op before its first MAC
enable, `--min-block 8 --gap-tol 2` (2026-11-30): 18686/19535 = 95.65%
PHY+radio. The rest is the driver's: a pulse of 0x44a's bit 6 before each
sense setup, two reads of radio 0x099 in the RF setup, no switch table in
the PAPD rounds, no 0xa6d and 0x572 after the RX gains, no 0x44c bit 2 at
the init's end and the order of two reads of 0x4ab; and the locale's: the
TX power target, 56 on every channel, and the rates' offsets. The second
up is the driver's warm up, the RC calibration's codes and the TX I/Q-LO's
coefficients reused, which b43 does not do; its channel switch on center 7
is wl's.

## The watchdog

The PHY's part of wl's 1 s watchdog, which it skips while scanning, every
one of the capture's 142 turns: 142/142 PHY and radio ops value for value,
flow `watchdog` from the turn's read of the microcode's count at SHM 0x10c
to its last sense value, with the state wl holds before it
(`LCN_TSSI_TX_CNT`, `LCN_RXGAIN_CNT`, `LCN_RXGAIN_ADJ`, `LCN_RXGAIN_QUIET`).

With the MAC suspended, the count: a growth of more than a threshold since
the last turn lowers the RX gain by a step of 3, down to -18, and writes it
even at -18; 20 turns without raise it by one. 0x472's low byte follows the
step and 0x432's goes against it, from their values, down to 0x36 and up to
0xb8; 0xa57's two bytes are 0x61 and 0x63 plus the step, the high one also
at every switch's RX setup; a tune pulse closes the write. The threshold is
fitted: a growth of 20 does not move the gain, one of 34 does. The bounds
the other way, the HP 2230's values before any step, the capture does not
reach. Then, with more than a frame sent since the control's turn-on, the
last sense or the last move, the control's start index to the index it
reached, as the LCN-PHY's; then the four sense values.

Radio 0x40 after the first pass of the RC calibration, the filters' fields of
0x933-0x937 and the LPF's 0x53c and 0x53d follow the codes as wl writes them
for codes other than this board's 7 and 8, which b43-tools' pmap served it:
0x40 is the first code less 4, the LPF's values are linear in the second.
So does the PAPD's gain search, by steps of 3, 2 and 1 within [0, 9], on
wl's power window [2^17, 2^18). The index's search aims the last entry's
power, I and Q, at 179², fitted inside (31939, 32309] from the capture's
twelve tries and wl's answers to the changed ones, and at 243² at 40 MHz as
wl: it goes up while the power stays at the aim or above, down while it
stays below, and keeps the nearer of the last two; it starts from wl's 45 at
20 MHz, from half the hardware control's index at 40 MHz. Around the idle TSSI
estimate's dummy frame and each PAPD round wl holds the Bluetooth coexistence
(0x6b4-0x6b8, 0x6f0), which b43 does not do: those are core ops, in the raw
line only. wl's reads and
read-modify-writes whose use is not known are kept: those that change
bits mask the bits they change, those that change none on this board mask
the bits wl holds against pmap's changed reads, the others go through
`b43_phy_lcn40_rewrite()`. The raw line also counts the PHY_VER reads of
the posted writes' flush and wl's reads of MACCTL among the radio's
writes, which fall where wl's do only once b43 counts its flush as wl
does.

## The down

wl's down at the capture's end, flow `down`, what `b43_wireless_core_exit()`
runs of the PHY: the radio's switch off, with its channel to the Bluetooth
side cleared in ChipCommon's ECI (0x140, 0x144), and the analog's
(#926788-#926822). 35/35 PHY and ChipCommon ops value for value
(2026-12-02). The PHY's 26 are also those of the three downs of the 40 MHz
capture, whose wl leaves the ECI alone, and of wl's switch off before it
disables the core at the attach (#641-#675), where they change no bit: the
PHY powers up with the radio and the analog off. wl makes them after a core
and a PHY reset, b43 before it disables the core; the overrides they write
are among the few PHY registers those resets keep.

## Environment

`LCN_NVRAM` (the board's nvram: its board flags, 2.4 GHz RSSI, PA and
per-rate power parameters), `LCN_CHANNEL` (flow `full`'s and `switch`'s
channel, 1-14, default 1), `LCN_BW` (20 or 40) and `LCN_SEC` (the secondary
channel at 40 MHz, 1 above or -1 below), `LCN_PRIME=FLOW:FIRST:LAST` (a flow on its own window first, whose
ops are dropped: `full` on the init's for `switch`), `LCN_TSSI_IDX` and
`LCN_RXGAIN_ADJ` (the control's start index and the RX gain's step, for
`switch` and `watchdog`), `LCN_TSSI_TX_CNT`, `LCN_RXGAIN_CNT` (-1 before the
first turn) and `LCN_RXGAIN_QUIET` (flow `watchdog`'s frame count, count and
quiet turns), `LCN_DEBUG=1` (each read past the window on stderr).

## Waits

Under mmiotrace a PHY or radio write and a read take 6 us; what lasts more
in the capture is a wait of wl's. In the init and the switch, by the gaps of
the capture's timestamps (2026-11-29): polls of 0x451 (TX I/Q-LO, every
100 us), 0x676 (PAPD) and radio 0x214 (RC calibration), which b43 polls;
fixed waits of 1 ms after 0x44c's bit 8 at the init and before each PAPD
round's final run, 300 us and 100 us in the channel's RF setup, 3 x 20 us
and 100 us in the 2065's VCO calibration, 20 us after radio 0x020 in the
TSSI setup, 10 us in the sense setup's pulse of 0x4e5, after 0x49c's bit 0
in each PAPD round, and twice in the temperature sense. b43 waits as long.
