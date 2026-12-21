# test/phy_lcn — the LCN-PHY against wl's bus

Compiles `phy_lcn.c`, `tables_phy_lcn.c`, `tables_phy_lcn_common.c` and the
files every PHY links against as they are, against the kernel headers (as
`../integration` does), puts a BCM4313 (chip rev 1, core rev 24, LCN-PHY rev
1, radio 2064 rev 1) on a bus that turns their MMIO, agent and ChipCommon
accesses into the ops `mmio2ops.py` prints, serves every read from the capture
and compares the two streams. It is `../phy_n` for the LCN-PHY; the capture is
the Compaq CQ57's under `$TRACES/bcm4313-rev1/compaq-cq57`.

```sh
make K=... KG=...        # the kernel headers, see ../integration/README.md
./gates.sh --min-block 8 --gap-tol 2   # PHY init to wl's first MAC enable
./lcn-trace FLOW OPS FIRST LAST [-v | -o TRACE]
```

`gates.sh` needs `$TRACE_TOOLS` for `mmio2ops` and `tracelib`; `GATE_TMP=DIR`
keeps the window's ops, the decoded SROM and b43's trace.

## The capture and the board

`traces/mmio-attach/attach.txt.gz` is an x86 mmiotrace of wl's attach and
`up`, without marks. `gates.sh` decodes it with `mmio2ops.py`, which takes
BAR0 from the trace's `MAP` line. The board values come from the SROM:
`srom.txt`, through `../sprom/decode_r8`, the tree's rev 8 extractor, as the
`LCN_NVRAM` the harness reads. The board has no FEM (`boardflags=0x402201`):
an internal PA.

## From the PHY init through wl's first MAC enable

The window runs from the first of wl's three analog switches before the PHY
init (those of its two core resets and the init's own: b43 makes the same
three in flow `full`) to the op before wl's first MAC enable, after its
calibrations: #1090-#22858. wl's attach tunes channel 1, and b43 runs on it
the PHY calls of its core in its order: the analog switch of
`b43_wireless_core_reset()`, `b43_phy_bringup()`'s analog switch,
`b43_phy_init()` and RX antenna, and the TX power check of mac80211's first
config. `../unit/cmp_skip.py --bus
--rmw` scores the two streams; the line to quote is `raw`, with its two
parameters. The second row compares the PHY's and radio's operations only:
the core's MMIO, shared memory and wrapper accesses are outside a harness
that compiles no core, and its calls into the core are counted on stderr.

On 2026-12-10, `--min-block 8 --gap-tol 2`:

| capture | raw | PHY+radio |
|---|---|---|
| attach | 16000/19868 = 80.53% | 15785/15996 = 98.68% |

The raw score counts wl's core operations, which this harness cannot emit:
since the core reads the shared memory's address back as wl does, the 785
reads of 0x160 in the window count among them, as it counts the reads of
PHY_VER that flush every 24 writes on both sides, 310 of b43's against
wl's 311.

The init follows wl's through the tables, the baseband and radio init, the
hardware TX power control, the channel and the PMU, then the calibration of
the init: the idle TSSI, the TX I/Q-LO and the RX I/Q calibrations, the TX
power warm-up and the PAPD calibration, and the TX power recalculation of
mac80211's first config. What b43 does not make yet, in wl's order:

- a few operations of unknown purpose, which no source explains: reads of
  0x4a5, 0x40d and 0x4a2 in the TSSI setup
  (`../../docs/lcn-retrace-todo.md`);
- wl polls the I/Q-LO calibration's status (0x451) more often than b43,
  which offsets the reads around each command.

## The channel switches

The capture holds wl's scans over channels 1-13 and its associations, all
on channel 1. `gates.sh` scores every switch of the second scan, where wl
has its calibration from the init and loads it again on each channel:
from the switch's first PHY operation to the MAC's enable, flow `switch`,
with the calibration's results wl holds there (`switches.py`, `calres.py`).
On 2026-12-04, `--min-block 8 --gap-tol 2`, PHY and radio:

| channels | PHY+radio |
|---|---|
| 2-4, 9-12 | 1609/1609 = 100.00% |
| 5-8 | 1615/1615 = 100.00% |
| 13 | 1615/1616 = 99.94% |

What b43 does not make there is the noise measurement's 0x434 on channel
13 (`../../docs/lcn-retrace-todo.md`).

## The watchdog

`gates.sh` finds every turn of wl's 1 s watchdog with the TX power control
on, 156 in the capture, and runs flow `watchdog` on each, from its read of
0x4a4 to its read of 0x477, with the frame count wl holds before it: the
shared memory's TXALLFRM at the control's last turn-on or estimate. The
turn's PHY operations are compared value for value. On 2026-12-04: 156/156.

## The virtual CQ57

`vboard.sh` boots wl on b43-tools' x86 board (`$B43_TOOLS/pmap/boot.sh`,
QEMU's `bcm-board` in `QEMU`) with the CQ57's capture as its reads and
words of the SROM changed, and scores b43 on the same SROM as `gates.sh`
does: flow `full` on the attach's window, flow `switch` on each channel
switch of a scan (`-scan`, channels 2-13, 14 with `jp`, and back to 1).
The variants are at its head; the CQ57's own (`cq57`) gives the capture's
score.

```sh
QEMU=.../qemu-system-x86_64 GATE_TMP=/tmp/vb ./vboard.sh --min-block 8 --gap-tol 2
```

On 2026-12-10, PHY and radio:

| variant | what | PHY+radio |
|---|---|---|
| cq57, nobt, jp | BFH_FEM_BT or not, internal PA; ccode JP | 15785/15996 = 98.68% |
| epa, epa-mp60, epa-mp72, epa-cck3 | BFL_FEM; maxpwr 60, 72; cck2gpo 0x3333 | 13654/13839 = 98.66% |
| btepa, btepa-p250 | BFL_FEM and BFH_FEM_BT, board rev 0x1107, 0x1250 | 13656/13841 = 98.66% |
| temp | tempsense_option 0 | 11439/11708 = 97.70% |

| scan | channels 3-12, 14, 1 | 13 | 2 |
|---|---|---|---|
| cq57-scan | 100.00% | 1615/1616 | 1607/1611 |
| epa-scan | 100.00% | 1559/1560 | 1551/1555 |
| temp-scan | 100.00% | 1321/1322 | 1312/1314 |
| jp-scan | 100.00% | 1615/1616 | 1607/1611 |

On 13 the noise measurement's 0x434; on 2, the first switch after the
init, the calibration's results `switches.py` takes are the init's, which
wl writes again sign extended there.

What is left is what is left on the CQ57 (the noise measurement, the
PAPD's reads of unknown purpose), and on `temp` what of the PAPD those
shift.

### Left up

With `MPC=0` (`$B43_TOOLS/pmap/boot.sh`, a guest with `wlvar`) wl keeps the
core up and its watchdog runs, every 120 s its calibration included; with
`WAIT=300` it makes two. Flow `watchdog` with `LCN_CAL_DUE=1` is that turn.
On 2026-12-04, `--min-block 8 --gap-tol 2`, PHY and radio, the first of
them (from the turn before it to the next one):

| board | turn | PHY+radio |
|---|---|---|
| cq57 | 1 s, estimate, TX I/Q-LO, VCO, idle TSSI, TX gains | 6651/7801 = 85.26% |
| temp | 1 s, the soft control's index again | identical |

What differs on `cq57` is the replay's: the RF power wl writes from pads it
reads back off the capture where the table it wrote stands, and the six
reads of the ADC power-up value (`../../docs/lcn-retrace-todo.md`). A boot
takes about 25 s,
but the windows are found by hand (`watchdogs.py` lists the turns, the
noise measurement's operations sit between them): the runs are not in
`vboard.sh` yet.

## Flows

- `full`: above; the TX power check's adjust runs where b43 queues it.
- `switch`: `b43_switch_channel()` and `channel_calibrate`, as
  `b43_op_config()` makes them, on `LCN_CHANNEL` after an init, the
  calibration's results from `LCN_TXIQCC_A`, `LCN_TXIQCC_B`, `LCN_TXDIDQ`,
  `LCN_LOFT0`-`3`, `LCN_RXIQCOMP_A` and `_B`.
- `watchdog`: `pwork_1sec`, the frame count of the last estimate from
  `LCN_TSSI_TX_CNT`; with `LCN_CAL_DUE=1` its 120 s turn, the last
  estimate's index from `LCN_TSSI_IDX`.

## Environment

`LCN_NVRAM` (the board's nvram), `LCN_CHANNEL` (1-14, default 1), `LCN_DEBUG=1`
(each read past the window on stderr).

The chip is the BCM4313 unless `LCN_CHIP`, `LCN_CHIP_REV`, `LCN_CORE_REV`,
`LCN_PHY_REV`, `LCN_RADIO` and `LCN_RADIO_REV` say another, and its crystal's
20 MHz unless `LCN_XTAL` does (Hz). The BCM4330 (LCN-PHY rev 3, radio 2066):

```sh
LCN_CHIP=0x4330 LCN_CHIP_REV=4 LCN_CORE_REV=25 LCN_PHY_REV=3 LCN_RADIO=0x2066 \
	LCN_XTAL=26000000 LCN_NVRAM=board.txt ./lcn-trace full OPS FIRST LAST -o TRACE
```

Its board file is the one its SDIO firmware takes, whose `maxp2ga0` stands for
`pa0maxpwr`; rev 3 also reads `swctrlmap_2g`, `swctrlmap_5g`, `cckPwrIdxCorr`
and `rfreg033` from it. `LCN_CHANNEL` takes the 5 GHz channels there too.

The captures are the stock firmware's, run in an emulator whose accesses go to
the chip: no capture of it exists otherwise, as it runs on the chip's own ARM
core. The share of the driver's operations of its init that are the
firmware's, with the reads only one of them makes taken out of the queues:
99.4 to 99.6% on channels 1, 8, 36, 48, 64, 100, 140, 149 and 165, 98.9% on
14. They are 89 to 90% of the firmware's, which repeats writes without
an effect, reads the temperature and sets up the noise measurement in between.
The `switch` flow within a band, which calibrates again on rev 3: 88% from 8 to
1, 97% from 48 to 36 and from 36 to 149. Most of the rest is the TX gain table,
which the driver first loads with the last channel's results.

The shared memory's reads are served from the window's `OBJ.RD`, without
ops: they are the core's.

## pmap

`pmap.reads` names, for b43-tools' `pmap/pmap.py`, the reads of the capture
behind the open items of `../../docs/lcn-retrace-todo.md`, where its map is
described.
