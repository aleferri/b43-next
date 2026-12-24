# test/integration — the whole of b43 on AC and HT

Compiles the tree's b43 (`b43-next/main.c`, `phy_common.c`, `leds.c`,
`rfkill.c` and the rest) and bcma's core management (`bcma-next/`) as they are,
against real kernel headers and the tree's `include/`, stubs the bus and
subsystem layers, and runs the probe, `ifconfig up` and the capture's
timeline. The trace is taken at the
MMIO bus.

On `cold01` the probe and `start` return 0; the score is in the top-level
README.

## Running it

Prerequisites: `gcc`, `binutils`, `make`, `python3`, `unzip` (`gdb` for
backtraces); the headers of a kernel the module supports, 6.18 or later, in
`/usr/src` (with several installed, pass `KVER=` to every `make`), or `K=` and
`KG=` for a source tree and its build tree; the captures and their decoders
where `../paths.sh` says.

Without a 6.18 headers package, a v6.18 tree prepared for modules does, with
b43 and what it needs enabled (`CONFIG_BCMA_BLOCKIO`, which b43's bcma bus
calls, comes with them):

```sh
git clone --depth 1 --branch v6.18 https://github.com/torvalds/linux linux-6.18
cd linux-6.18
make O=../build-6.18 defconfig
scripts/config --file ../build-6.18/.config --enable WLAN \
    --enable WLAN_VENDOR_BROADCOM --module CFG80211 --module MAC80211 \
    --module SSB --module BCMA --module B43 --enable B43_BCMA --enable B43_SSB
make O=../build-6.18 olddefconfig modules_prepare
ln -s $PWD /usr/src/linux-headers-6.18.0-0
ln -s $(realpath ../build-6.18) /usr/src/linux-headers-6.18.0-0-generic
```

```sh
make check          # every file of b43 and of the port: must say "0 errors"
make b43-trace      # expects "kernel 0" and only libc symbols unresolved
```

b43's, bcma's and ssb's options are those of the headers' kernel
(`include/config/auto.conf`), under this tree's names, plus the three the
suite needs whatever the kernel has: `B43_NEXT_BCMA`, `B43_NEXT_PHY_AC`,
`B43_NEXT_LEDS`.

### A run against a cold segment

Without an oracle every read returns zero and the trace measures nothing. The
segment is stripped of the other core's attach (`b43_validate_chipaccess` would
otherwise get wl0's `UCODEREV`) and folded:

```sh
unzip -d /tmp/cold $TRACES/d6220/cold-sweep.zip
python3 $TRACE_TOOLS/strip_other_core.py \
    /tmp/cold/cold01-ch36-bw20.txt /tmp/cold01-clean.txt
python3 $TRACE_TOOLS/trace_filter.py --retvals /tmp/cold01-clean.txt /tmp/m01
python3 $TRACE_TOOLS/timeline.py /tmp/m01 /tmp/tl01
make run ORACLE=/tmp/m01 B43_TIMELINE=/tmp/tl01 TRACE_OUT=/tmp/int.trace

python3 ../unit/cmp_skip.py /tmp/m01 /tmp/int.trace 167:38445 --board d6220 --bus \
    --min-block 8 --gap-tol 2
python3 ../unit/compare.py /tmp/m01 /tmp/int.trace --auto-align --bus
```

On this run b43 reads firmware version 43605.21930, `0xaa55.0x55aa`, not the
segment's 928. `b43_validate_chipaccess()` writes the two patterns in the
opposite order to `wl`, and the shared-memory model consumes a queued vendor
read only from the head of its queue, so one pattern read per cell stays
queued and `b43_upload_microcode()` gets it. The template layout is chosen
by that revision: with an unknown one the AP is refused and no beacon is
written. Dropping `#156` and `#158` from the oracle gives the driver 928.

`B43_CHANNEL`, `B43_BW` and `B43_BOARD` choose the configuration and the
profile of `../board_profile.h`; the channel must be one b43 registered.
`make run` also writes `TRACE_OUT.fn` with function markers, and the `b43: ...`
lines go to stderr. The window is the one `../unit/gates.sh` derives, from the
AC attach's first `PHY.RD 0x0739` to the last operation.

After `start` the suite does what mac80211 does for an AP (`add_interface`,
`config(~0)`, four `conf_tx`, `start_ap`, on a radar channel after the check
with the release and the retune in between), then plays the timeline. The
driver's timers are jiffies advanced only by the timeline, one second per
vendor watchdog turn; `NOISE` raises `B43_IRQ_NOISESAMPLE_OK`, `TPL` is
`bss_info_changed(BEACON)`, `BSS_UP` ends the check, `IRQ` raises the reason
the capture has in `GEN_IRQ_REASON` and the DMA channel 0 status the vendor
acknowledged (a bus capture only: the wl-diag ones have no MAC registers).
`dma.c` is compiled with `dma_stub.c` under it, so the interrupt handler
programs the rings, acknowledges the channels and, on `RX_DONE`, walks the
receive ring up to the slot the oracle reports; the buffers hold the poison
`dma.c` puts there, so every frame is dropped and recycled, which is the same
register traffic as a received frame with b43's ring geometry. Interrupts the
vendor took during its bring-up are delivered together when the environment
starts, since here the bring-up is one call.

**A capture taken at the bus.** The agcombo's `wl-mmio-trap` captures
(`$TRACES/vd625-agcombo/*.bin`) also carry the MAC registers, the wrapper
and every shared-memory space, and need no strip:

```sh
python3 $TRACE_TOOLS/mmio2ops.py $TRACES/vd625-agcombo/ch36.bin \
    -o /tmp/ch36.m2o
python3 $TRACE_TOOLS/timeline.py /tmp/ch36.m2o /tmp/ch36.tl
B43_BOARD=agcombo B43_READ_ORACLE=/tmp/ch36.m2o B43_CHANNEL=36 B43_BW=80 \
    B43_TIMELINE=/tmp/ch36.tl B43_TRACE_OUT=/tmp/int36.trace ./b43-trace
python3 ../unit/cmp_skip.py /tmp/ch36.m2o /tmp/int36.trace \
    1:$(grep -c . /tmp/ch36.m2o) --board agcombo --bus --min-block 8 --gap-tol 2
```

With `B43_FW_DIR` the harness loads the ucode and the initvals from a
directory instead of the minimal blob, so that b43 writes the init lists the
stock driver writes. A bus capture of the stock `up` holds both:

```sh
python3 $TRACE_TOOLS/fw_from_capture.py \
    $TRACES/vd625-agcombo/ch36.bin -o /tmp/fw-agcombo
B43_FW_DIR=/tmp/fw-agcombo B43_BOARD=agcombo ... ./b43-trace
```

None of the three holds the attach, which ran before the capture. `ch36` is
the first `up` after the module load; `ch100` and `ch149-wep` are later ups
and read no `UCODEREV`, so their probe takes its reads from `ch36`.

### The HT-PHY: the R6400 v1

```sh
./r6400.sh [cold-2g6-20]
```

runs b43 on the R6400 v1's BCM4331 (corerev 29, HT-PHY rev 1, radio 2059)
against one of its cold captures, from the probe to the BSS's start and the
capture's events, and scores the window from `up` to `beaconing`. It needs
`$TRACES/bcm4331-rev2/r6400v1` and b43-next-trace-tools with the HT-PHY's
firmware names and watchdog marker. What differs from the AC boards:

- the build has `BCM63XX=0`: the R6400's host is a BCM4708, where neither b43
  nor wl reads the register addresses back;
- the profile `r6400v1` gives the core revision, the PHY's type and the
  first generation's PCIe core; the SROM comes from the router's NVRAM
  (`B43_NVRAM`, prefix `pci/1/1/`) through `nvram/bcm47xx_sprom.c`;
- the capture is decoded with wl's flush reads, for the PHY's version, and
  without folding its bulk writes, which b43 makes one by one; the firmware
  is wl's, from the same capture (`fw_from_capture.py --rev 29`);
- the RX ring's status the capture reads is wl's ring's address, moved onto
  b43's ring;
- the PHY's table reads are served by the table address they start from,
  0x0072 on the HT-PHY, as on the AC; the 16-bit radio interface (0x03f6,
  0x03fa) goes out raw, as the decoder leaves it;
- the score anchors on the values first (`cmp_skip.py --anchor-values`):
  both sides have them, and on identity alone a run of table writes is
  paired one off when an operation before it is missing.

The second score has the PHY's and the radio's operations and the MAC's
around them, MACCTL and the core's I/O control with its forced gated clock.
wl's power saving while no BSS is up is not scored
(`drop_power_save()` in `../unit/compare.py`). On `cold-2g6-20`,
2026-11-13: `raw` 37472/57594 = 65.06%, PHY+radio+MAC 25746/26676 =
96.51%.

With `UCODE=DIR` the run goes against a real ucode on b43-tools' virtual
chip: b43 uploads the firmware in DIR, the chip runs it and answers the MAC
side (MACCONTROL, the interrupts, the shared memory the ucode writes), and the
PHY's and the radio's reads still come from the capture
(`B43_VCHIP_PHY=oracle`). DIR is what `b43trace blob.fw_from_object --rev 29`
writes from a wl object. On `cold-2g6-20`, 2026-11-14, b43 brings each up
and starts the BSS with no MAC suspend failed, no warning:

| ucode | from | `raw` | PHY+radio+MAC |
|---|---|---|---|
| 928.10006 | DD-WRT's 7.14.164.18, the R6400's own | 68.33% | 96.51% |
| 784.2 | the DSL-3580L's 6.30 | 40.64% | 96.51% |
| 675.2 | DD-WRT's 5.100.138.9 | 39.97% | 96.51% |

`raw` is against wl's run with the 928: with another ucode the upload's
words and the initvals differ from the capture's.

### The LCN40-PHY: the HP 2230

```sh
./hp2230.sh
```

runs b43 on the HP 2230's BCM43142 (corerev 33, LCN40-PHY rev 3, radio
2065) against its attach capture, a station, from the probe to the up and a
scan of channel 2, and scores the window up to wl's first MAC enable, then
the scan's switch from the MAC's suspend to its enable. It needs
`$TRACES/bcm43142-rev1/hp-2230` and b43-next-trace-tools with the LCN40-PHY's
firmware names (`fw_from_capture --rev 33`). What differs from the CQ57:

- the radio's identity at RADIO24_CONTROL 0 and 1, as on the AC;
- a PHY register written in one 32-bit access to PHY_CONTROL, the address in
  the low half and the value in the high one;
- wl reads 224 words of the OTP, bcma 230: the 6 it leaves out, with the
  revision and the CRC, come from the board's dump, `B43_SROM=WORD:FILE`
  (its first word at WORD of ChipCommon's SROM window);
- `B43_SCAN=CH,...`, a station's software scan as mac80211 makes it.

On 2026-12-15, `--min-block 8 --gap-tol 2`: the attach `raw` 42010/53073 =
79.16%, PHY+radio+MAC 28827/30546 = 94.37%; the switch PHY+radio+MAC
1972/2066 = 95.45%, no op missing or too many. The values that differ are
MACCTL's configuration and PHY reads the oracle serves out of the PHY's
order: `../phy_lcn40` scores the PHY's. In the switch they are 47: 38 are
the rates' offsets of `../phy_lcn40`, 7 MACCTL and clk_ctl_st (0x1e0), 2
reads of 0x4b0. The PHY PLL's request is wl's, in
psm_corectlsts (0x4f0) after every core reset and taken back before the
core's disable, with none in clk_ctl_st.

### The AC-PHY rev 18: the MacBook Pro's BCM43602

```sh
./bcm43602_sta.py [--first] [CAPTURE-ops.txt.gz]
```

scores `../unit`'s `ac_trace full bcm43602` against a macOS bus capture of the
card. Only the PHY port runs, not b43's core. The capture holds repeated chip
starts. The script takes the last full one, and reads the first-init setting
and the channel from it. It prints the three before the score. With `--first`
it takes the first bring-up of a `vfio-boot` capture instead, which has no row
in `baseline.tsv` yet. Both of its lines count all the port's ops, so the table
load of a first bring-up is in them. It needs
`$TRACES/bcm43602-rev1/macbook-pro-2015`.

On 2026-12-23, `--min-block 8 --gap-tol 2`: `raw` 8147/19612 = 41.54%,
PHY+radio+MAC 8194/8576 = 95.55%. "199 queues exhausted" counts the reads that
the port makes of a register after the capture's values for it have run out.
They get the last value written, or that of a read plan.

Reads of the table write gate, PHY 0x019e, of
0x0070 and of the registers that the temperature and idle-TSSI readings save do
not come from the oracle but from the port's own writes (`AC_READ_MIRROR` of
`../unit/wrap.c`). Only the value from before the port's first access is the
capture's.
In the capture only the driver changes 0x019e, apart from a chip reset, which
clears it.

`cmp_skip.py --by-kind` splits the `raw` line. The split is information only,
and `baseline.tsv` does not hold it. The same run, PHY+radio+MAC:

| kind | score | wrong |
|---|---|---|
| read | 1865/1939 = 96.18% | 0 |
| write | 1635/1675 = 97.61% | 2 |
| change bits | 1205/1338 = 90.06% | 4 |
| table data | 2279/2279 = 100.00% | 0 |

A read and the write of the same register right after it count as one change of
bits. It is wrong when the capture changes a bit outside the port's mask, which
the `raw` line does not see. No pair here does. Table data is wrong when the
table or the cell differs, even with an equal value.

The target power 0x0646 is 0x4a in the port and 0x46 in the capture on each
core. The capture has other targets on other 2.4 GHz channels, 0x48 on
channels 2-11 and 0x36 on channel 13. The SROM has one maxp2ga for the band, so
a limit per channel is at work. The harness has no such limit.

Some of the missing accesses are left out of the port on purpose. The macOS
driver reads a PHY register and writes the same value back 60 times in this
window where the port does nothing, 14 of them on 0x05ab. No bit changes, so
the port does not repeat them, and the score counts them as missing.

### bcma's PMU against the stock attach

```sh
./pmu_gate.sh
```

compares the PMU and PCIe2 writes of the harness's bcma init (`pmu_ops.py`)
with the stock driver's attach on `macbook` and `archer`, chip rev 3 with
chipstatus bit 5 clear and set. Chip revs 2 and 4 (`B43_CHIP_REV`) must write
nothing, a USB-strapped 4360 (`B43_CC_CHIPSTATUS`) no PLL. Every line must
say `PASS`.

### On the virtual chip

`VCHIP` runs the 802.11 core on b43-tools' virtual chip
(`interpreter/vchipd.py`, branch `vchip`) instead of the oracle: it runs the
ucode b43 uploads, answers the core's MMIO and raises its interrupts; the
delays and the timeline pass its time. The other cores still read the oracle.
`FW_DIR` is the directory `b43-fwcutter -w` wrote the firmware to:

```sh
make run ORACLE=/tmp/m01 B43_TIMELINE=/tmp/tl01 \
    VCHIP="pypy3 $B43_TOOLS/interpreter/vchipd.py" FW_DIR=/tmp/fw
```

The harness gives `vchipd` the board from `../board_profile.h` (core and PHY
revision, radio id and revision), and `B43_VCHIP_ARGS` adds options. With
DSL-3580_EU's ucode on cold01, probe and start return 0 in about 30 s under
`pypy3`, a minute under `python3`.

### Why `--bus`

The bus has none of the accessor classes: a `PHY.MOD` is a `PHY.RD` plus a
`PHY.WR`, a `TBL.WR` is words on the data port, a `MAC.MHF` is a software
shadow. `tracelib.unfold_bus()` rewrites the vendor side into that vocabulary
and `cmp_skip.py --bus` aligns on (class, register). Five details matter more
than the driver:

- the vendor tracer records every radio maskset as `RAD.MOD` plus its internal
  `RAD.RD` and `RAD.WR`, and `unfold_bus_seq()` drops the MOD;
- the oracle keeps a queue slot for each `PHY.MOD`'s read, returning the last
  known value, or the driver's maskset consumes the next read's value;
- `MACCONTROL` has no `RETVAL` in the captures, so the stub keeps it as a
  latch;
- the table-write gate, PHY `0x019e`, reads back the last value written on
  every capture, so after the driver's first write the oracle answers it
  from that value instead of its queue (`oracle_latch` in `trace_out.c`): a
  read more or less than the stock driver would otherwise shift every later
  read of the gate;
- reads of the table data ports (PHY `0x000f`-`0x0011`) are queued by the
  table address the read starts at, id in `0x000d` and offset in `0x000e`,
  not by port: a table the port reads and the stock driver does not would
  otherwise hand its values on to every table read after it.

The regulatory ceiling is not a knob: the D6220 has an empty `ccode`, and
`subsystem_stub.c` applies the same ceilings `wl`'s internal locale does as
`wl_default_locale_5g`.

## The stubs

| file | what it provides |
|---|---|
| `bcma_stub.c` | the bus: MMIO reads from the oracle (`REG.RD`), shared memory at its byte offset, `MACCONTROL` as a latch, the ucode's `MAC_SUSPENDED`, the agent space as `WRAP.RD/WR`, `clk_ctl_st` |
| `subsystem_stub.c` | mac80211/cfg80211: default channel, `power_level`, inline work items and firmware requests, the regulatory table |
| `kernel_shim.c` | kernel services in user code, `__sw_hweight32` with the kernel's register contract; `cfg80211_calculate_bitrate` aborts, since no timeline sends a data frame |
| `trace_out.c` | trace output and the environment |
| `chip_link.c` | the `vchipd` process, when `B43_VCHIP` is set |

`bcmn_core_enable/disable`, `bcmn_core_set_clockmode` and `bcmn_core_pll_ctl`
are `bcma-next/core.c` itself, and so are its ChipCommon, PMU and PCIe2
drivers (the port's `driver_chipcommon_pmu.c`), which the harness runs before
the probe as `bcmn_bus_register()` does. Their
accesses go out as `CC.*` and `PCIE.*`; the ChipCommon reset words come from
`../board_profile.h` (`cc_caps`, `cc_capext`, `cc_chipstatus`, `pmu_caps`),
and with them at zero the PMU init does not run.

**When a gate stops the probe**, take the value b43 reads from the dumps in
`$TRACES/`; an invented value makes b43 take the wrong branch silently.

## Debugging

```sh
make clean && make DEBUG=1 b43-trace
B43_READ_ORACLE=/tmp/m01 gdb -batch -ex run -ex bt ./b43-trace
```

`DEBUG=1` adds `-fno-inline -g` and keeps the `-O2` the headers require; run
`make clean` afterwards.
