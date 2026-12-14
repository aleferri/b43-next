# test/phy_lp — the LP-PHY against wl's bus

Compiles the LP-PHY's files, the ones every PHY links (`files.mk`) and
`ssb-next/driver_chipcommon_pmu.c` as they are, against the kernel headers
(as `../phy_n` does), puts a BCM4312 (chip rev 1, core rev 15, LP-PHY rev 1,
radio 2062 rev 2) on an SSB bus that turns their MMIO and ChipCommon accesses
into the ops `mmio2ops` prints, serves every read from the capture and
compares the two streams. It is `../phy_n` for the LP-PHY; the capture is the
HP 550's under `$TRACES/bcm4312-rev1/hp-550`.

```sh
make K=... KG=...        # the kernel headers, see ../phy_n/README.md
./gates.sh --min-block 8 --gap-tol 2   # PHY init to the MAC enable, scored
./lp-trace FLOW OPS FIRST LAST [-v | -o TRACE]
make LP_FN=1 && LP_FN=1 ./lp-trace full OPS FIRST LAST -o TRACE
```

`gates.sh` needs `$TRACE_TOOLS`: the capture is the raw mmiotrace of `wl`'s
attach, and `b43trace.bus.mmio2ops` decodes it at each run. `GATE_TMP=DIR`
keeps the window's ops and b43's trace.

## From the PHY init to the MAC enable

The window runs from wl's first PHY operation after its MAC control write
`0x44020402` to the operation before the first MAC enable: the tables, the
baseband and 2062 init, a tune to channel 7, the RC calibration, two tunes to
channel 1 and the calibrations around them. b43 runs, on channel 1 (flow
`full`), the PHY calls of its core in its order: the analog switch of
`b43_wireless_core_reset()` and of `b43_phy_bringup()`, then
`b43_phy_init()`. `../unit/cmp_skip.py --bus --rmw` scores the two streams;
the line to quote is `raw`, with its two parameters. The second row
compares the PHY's and radio's operations only: the core's MMIO, shared
memory and ChipCommon accesses outside the PMU's LDOs are outside a harness
that compiles no core, and its calls into the core are counted on stderr.

On 2026-12-14, `--min-block 8 --gap-tol 2`:

| capture | all | PHY+radio |
|---|---|---|
| attach | 22342/25930 = 86.16% | 22292/23711 = 94.02% |

What is left are regions of a few operations, the largest wl's reads of
0x42f and 0x420 and its rewrite of 0x410 after the turn-on (9); the rest of
the difference is what the tolerance lets into the blocks.

## The steps after the init

wl's later steps are scored each against a window of its own, PHY and
radio only:

- **switches**: its channel switches with the MAC up, the scans and the
  BSS's channel, each from its MAC suspend to its MAC enable around its
  write of the channel to MMIO 0x3f0, up to the interface's first down and
  up;
- **up**: that up's PHY init, NetworkManager taking the interface down and
  up at a connection change: core resets (TMSLOW 0x00030001), then the init
  from its first table write to the MAC enable.

Flow `station` runs the init and then the steps `LP_SCAN` lists, channel
switches as `b43_op_config()` runs them (the MAC suspended, the channel
set, `b43_switch_channel()`, the MAC enabled) and channel 0 as
`b43_wireless_core_init()` (`op_prepare_structs()` and the init again). It
marks where each step begins, and from the mark on serves the reads from
the step's own window (`LP_STEPS`, the #number where each begins).

| capture | PHY+radio |
|---|---|
| switches, 22 windows | 9862/9950 = 99.12% |
| up | 4440/4746 = 93.55% |

What wl does once the station is up is left out. At the up wl writes the
target power register, which a core reset has cleared, and takes the
start index again; the harness serves the register from b43's write of the
first init, so b43 writes neither.

Every run prints, on stderr, the reads past the window (served from b43's
own writes, or 0), the window's reads b43 did not take, b43's messages and
the calls into the core.

## Other boards and revisions

`vboard.sh` scores b43 on boards the capture does not cover: wl's attach
on b43-tools' virtual HP 550 (`pmap/boot.sh`, QEMU's `bcm-board` replaying
the capture), with words of its SROM or other reads changed, against
b43's flow full on the same SROM, the window as `gates.sh` takes it. rev0
and rev2 fake the PHY's revision in PHY_VER, rev2 the radio 2063 rev 0 as
well; `LP_PHY_REV`, `LP_RADIO` and `LP_RADIO_REV` give the harness the
same.

```sh
QEMU=.../qemu-system-x86_64 ./vboard.sh --min-block 8 --gap-tol 2 [VARIANT...]
```

On 2026-12-10, `--min-block 8 --gap-tol 2`, PHY+radio:

| variant | |
|---|---|
| hp550 | 22278/23728 = 93.89% |
| fembt | 22270/23736 = 93.82% |
| noparef | 22279/23729 = 93.89% |
| nopa | 21390/23227 = 92.09% |
| hgpa | 22120/23886 = 92.61% |
| rssisav | 22269/23737 = 93.82% |
| rev0 | 22114/23842 = 92.75% |
| rev0-nofem | 22110/23846 = 92.72% |
| rev2 | 3649/17839 = 20.46% |

The replay answers a read-modify-write with the capture's value, b43 with
its own write: where the read differs from what the HP 550 had, the
writes after it differ on both sides by that alone. rev2 lacks wl's TX
I/Q-LO calibration and its two long phases on PHY 0x4D0-0x4DC
(`../../docs/lp-retrace-todo.md`).

## How the harness differs from ../phy_n

- **Reads**: a register the hardware does not change, one whose reads in
  the window differ from wl's last write fewer than three times (its PHY
  resets), is served from b43's own last write once b43 has written it; the
  others, and every register before b43 writes it, from wl's reads in order.
  Radio 0x5a (north) is always served from wl's reads: the hardware sets it
  to 0x77, which the count misses (`hw_changed_keys[]`).
- **Shared memory** is on the bus as OBJ.RD/OBJ.WR ops, its reads served
  from wl's like the registers'.
- **The table port** is PHY 0x455 (table id << 10 | offset), 0x457 (high
  half) and 0x456 (low half, which advances the offset); reads are served per
  cell, as `../phy_n` does.
- **The radio** is reached through 0x3f6/0x3fa, and a read of LP-PHY rev 0/1
  addresses register | 0x100: a read the capture does not have is served
  from b43's write to the register without that bit.
- **The board** comes from its SROM dump (`srom.txt`), through ssb-next's
  `sprom_extract_r8()`, which the Makefile cuts out of `ssb-next/pci.c`; the
  PCI subsystem IDs are its words 2 and 3.
- **ChipCommon** is on the bus for `ssbn_pmu_set_ldo_voltage()` and
  `ssbn_pmu_set_ldo_paref()`, through ssb-next's own code.

## Environment

`LP_SROM` (the SROM dump, set by `gates.sh`), `LP_CHANNEL` (1-14, default
1), `LP_SCAN` (the steps of flow `station`, comma separated channels, 0 for a
down and up), `LP_STEPS` (where wl's window of each step begins),
`LP_MAX_POWER` (cfg80211's limit of the channel, dBm, default 20),
`LP_CALSTAT=1` (the calibration statistics on stderr, as `../phy_n` prints
them), `LP_DEBUG=1` (each read past the window on stderr), `LP_FN=1`
(function markers in the trace; the binary must be built with
`make LP_FN=1`).

## pmap

`pmap.reads` names, for b43-tools' `pmap/pmap.py`, the reads of the capture
behind the open items of `../../docs/lp-retrace-todo.md`, where its map is
described.
