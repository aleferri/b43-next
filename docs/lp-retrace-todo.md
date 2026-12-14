# LP-PHY open items

What is suspected in `phy_lp.c` and not yet settled, one item per entry, with
the evidence and the check that closes it. Closed items are not kept.

The evidence is the code itself, the reverse-engineered specs at
bcm-v4.sipsolutions.net (an archive of 2016, partly updated to wl 5.10.56.46,
partly older than the code and in places wrong) and brcmsmac's LCN-PHY, a
sibling with the same register block, and one capture: wl's attach of the
HP 550's BCM4312 (PHY rev 1, radio 2062 rev 2, boardflags `0x00060A01`,
`rssisav2g` 0) in b43-next-traces, `bcm4312-rev1/hp-550`: init, tunes to 7
and 1, scans of channels 1-11. `test/phy_lp` runs b43's init against it.

*pmap* is b43-tools' perturbation map of wl on that capture: one read
changed at a time, the writes that change with it. The map of 2026-11-30
covers the reads of `test/phy_lp/pmap.reads` (`--per-read`, 668 runs). Its
values exercise few bits of a register that reads 0 (0, 1, 4 and 13): its
masks hold for the bits it tried. wl reads each SROM word twice, and with
one read changed it does not come up: the SROM's words want a run without
`--per-read`. Table reads in bulk and registers read twice in a row are
polls to pmap, served as captured without `--polls`.

*vboard.sh* (`test/phy_lp`) runs wl on b43-tools' virtual HP 550, the
board that replays the capture, with words of its SROM or other reads
changed, and scores b43 against it on the same SROM: FEM_BT, PAREF, NOPA,
HGPA, `rssisav2g`, and the PHY's revision faked in PHY_VER, rev0, and rev2
with a radio 2063 rev 0. It shows what wl's code does with them, in its
order; the values it computes from registers the capture never read are
the board's 0s.

More captures would cover the rest:

- a rev 2 chip (BCM4325, radio 2063): init and a channel switch, with the
  crystal frequency.
- BCM5354 (PHY rev 0): init only.
- a dual-band BCM4325 on 5 GHz: wl's attach, a tune to a channel of each
  sub-band (36, 100, 149) and the SROM dump. b43 keeps the LP-PHY on
  2 GHz (`b43_wireless_core_attach()`), so every 5 GHz path in `phy_lp.c`
  is the specs' and has never run.

Hardware TX power control runs on every board, without the idle TSSI
where NOPA is set; the items marked *unreachable* are the ones it still
does not reach.

## Suspects

An entry that opens with *Changed, to confirm* has its fix in the tree.
Revert the fix if the capture disagrees; delete the entry when it agrees.

### Flag of the 5354 PR45960 workaround

Changed, to confirm: PHASESHIFT (`0x00100000`) as in the specs, step 39,
instead of FEM_BT.

Check: on a 5354 in the 4712S package, whether PHY 0x4BF = 5 and
0x4BE = 0xFFFF are written, with the board's flags.

### TX filter cap on channel 14

Changed, to confirm: the `+ 5` is skipped on rev 1 when the channel is 14, as
in the specs (SetRCCap, step 3).

Check: radio 0x4F (north) on the BCM4312 tuned to 14. The capture has
channels 1-11 only, where wl adds the 5: `rc_cap` 0x89 gives TX_CTL_A
0x89.

### Hardware TX power control

As wl on the BCM4312, and on the virtual HP 550 with NOPA without the
idle TSSI (the specs' TXPwrCtrlInit gives software control to boards with
NOPA). The per-rate targets are brcmsmac's chain
over the board's PPR, as for the HT-PHY: wl's locale row for the CCK rates
(17 dBm on channels 1-11), regulatory and user limits, less 1.5 dB, at
least 9 dBm. The hardware takes wl's floor, 9 dBm, as its base and each
rate's distance above it: on the HP 550, 0x24 in PHY 0x4A7 and 26 and 24
above it, CCK 62 and OFDM 60, as wl.

Open:

- the CCK row is the one of the locale the capture was taken in; other
  locales, and channels 12-14, which have no row, are not captured.
- the floor is wl's base on this capture, where every rate stands above
  it; whether a target under 9 dBm moves the base is not captured.
- rev2 (table 7, PHY 0x4D0) runs the same code; the virtual rev2 agrees
  on the order, not on the values.
- 5 GHz takes the specs' PA coefficients per sub-band, a TSSI index of 64
  and no CCK limit; unreached while b43 keeps the band off.

### Initial TX power index override (unreachable)

Changed, to confirm: the override starts at `-1`, which means none in the
code. What wl starts from is not known and a capture does not show it.

### PA gain from the rev2 TX gain table

Changed, to confirm: Set PA Gain is called on rev2+, as in the specs
(SetTXPwrbyIndex, step 14), and no longer on rev0/1.

Check: PHY 0x4FB and 0x4FD written after 0x4B5 when wl sets a power index
on a rev 2 chip. On the BCM4312 (rev 1) wl never reaches either register,
which agrees with the rev0/1 half.

### Layout of the PA gain in PHY 0x4FB

Changed, to confirm: bits 8-14 for the get and both sets, taken from the
LCN-PHY, not from any LP-PHY evidence. The specs give three layouts
(GetPAGain bits 0-6, SetPAGain bits 6-12, SetTXGain bits 8-14).

Check: the value wl writes to 0x4FB on 2 GHz, where the table's PA gain is
`0x7F`: `0x7Fxx` is bits 8-14, `0x1FC0 | pad` is bits 6-12.

### 2063 PLL words

The words are wl's on a virtual rev2 with a 20 MHz crystal (vboard.sh
rev2, channels 1-11 of a scan), the count one less than rounded and the
charge pump's offset rounded up. Open:

- radio 0x81: wl writes it three times, b43 twice (bit 2, then bit 1 by
  the crystal); the specs give bit 0 with bit 1. The virtual board reads 0
  back, so the third write's bits are not known.
- a crystal above 26 MHz, whose branches (`div` 2, 0x81 bit 1) no run has
  taken.
- the channel table has the 12 columns of the older driver; the updated
  specs have 15, other registers, and write PHY 0x4F0/0x4F1 in the tune.
  wl writes the same 12 on channel 1.

### TX filter on the 2063

`b43_lpphy_op_switch_channel()` runs the filter setup and the gain table
adjust for the 2062 only; the specs run both for either radio
(SetChanSpecLPPHY, steps 6-7). The rev2 branch of
`lpphy_set_analog_filter()` is the old one (radio 0x55 = `0x3F`) and is never
reached; the updated specs write PHY 0x448, 0x4EA, 0x4EB and a digital
filter instead (TxFilterInit, step 4).

wl on a virtual rev2 (vboard.sh rev2), right after the 2063 tune: PHY 0x448
bit 9 set, radio 0x55 `0x3F`, PHY 0x4EA and 0x4EB, radio 0x119 `0x0E`, 0x4EB
`0x03`; then the TX I/Q-LO calibration of the next item. The board reads 0
for every register the capture does not have, so the masks are not known.

### rev2 calibrations

wl on a virtual rev2 runs, after the tune, a TX I/Q-LO calibration (PHY
0x43E, 0x503-0x509, radio 0x122) and two long phases on PHY 0x4D0-0x4DC
and 0x4FA, about 5100 and 10900 operations, which b43 has none of: its rev2
calibration is the PAPD's stub. They read registers the HP 550 never read,
so the virtual board answers 0; a rev2 capture is needed for their values,
vboard.sh rev2 for their order.

### Calibrations applied again at an up

After the first init, `b43_lpphy_op_init()` on rev0/1 calibrates nothing:
it sets the RC cap, tunes, and `lpphy_restore_calibration()` writes the TX
I/Q and LO coefficients, the TX gain table's copies of them, the radio's LO
offsets and the RX I/Q compensation, as wl at NetworkManager's down and up
on the BCM4312. The radio LO offsets come from the best coefficients 7
(ei, eq) and 9 (fi, fq) in the 2062's sign-magnitude form; the capture has
one set of them, -2, -1, 2, 1, written 0xFF20, 0xFF10, 2, 1. Rev2 still
calibrates at every init. pmap could change them, read in bulk, with
`--polls`.

Check: a capture whose LO offsets are positive in ei or eq, and a rev2 up.

### Periodic calibration

wl on the virtual HP 550 with MPC off (pmap's `MPC=0 WAIT=260`, the
reads past the capture its last ones) calibrates every 123 s: a TX I/Q-LO
recalibration (21 commands to PHY 0x451) and the RX compensation from the
channel's table (PHY 0x49E twice), with no I/Q estimate (PHY 0x481) at
all, as at the init. b43 runs `lpphy_calibration()` every eighth turn of
the 15 s work, 120 s after the init's: the same recalibration and
compensation, not scored, as the capture ends before wl's first one.

5.60.120.19 on the E1200 machine (b43-tools' qemu/e1200, `--rx-iq`) does
the same at its up and channel switches: its 684 estimates are the loopback
gain search (12, DDFS 0x505) and the RC calibration (32 caps by 21
frequencies), `lpphy_loopback()` and `lpphy_rev0_1_rc_calib()`; PHY 0x49E
only gets the table's values. Its periodic calibration was not reached.

### TX I/Q-LO calibration beyond the BCM4312

`lpphy_tx_iqlo_cal()` follows wl's rev1 runs, whose coefficients it
reproduces. Without evidence:

- rev0 (the 5354 among them) runs the same steps; the specs' commands,
  older than wl's, differ.
- the target gains of boards with HGPA or NOPA are the specs' branch that
  the capture shows inverted; the 5354 rev3 entry and the 5 GHz one are
  the specs'.
- rev2 has no TX I/Q-LO calibration: its branch of TXIqloCal (PHY 0x43E,
  0x4D0, 0x503, radio 0x121) is not written.

Check: a rev0 or rev2 capture, and the periodic calibration after 120 s.

### TX antenna and host flags 1

wl puts antenna 0 in its TX headers' PHY control (`B43_TXH_PHY_ANT0`) and
in the ACK/CTS and probe response words, which it writes 0x0000, on the HP
550, which has two antennas on 2 GHz (`aa2g` 3), and writes HOSTF1 0x0100
alone: no ANTDIVHW, and no BTCOEX though the board has BTCOEXIST (the
capture's attach; wl 6.30.223.271 and 5.60.120.19 associated on the
virtual HP 550). b43 does the same on every LP board.

Check: wl's TX headers and HOSTF1 on a board with one antenna and on one
without BTCOEXIST.

## Hunches

Noticed while reading, with nothing to weigh them against: no spec page read,
no sibling code, no computation. They are places to look first, not claims.
The `SPEC FIXME` notes already in `phy_lp.c` are not repeated.

### Band data on SDIO

`ssbn_sdio_get_invariants()` fills the SPROM with `0xFF` and reads the MAC,
the PA parameters and the maximum powers from the CIS. `tri2g`, `bxa2g`,
`rxpo2g` and the three `rssi*2g` stay `0xFF`, so on an SDIO chip the rev2
init writes `0xFF` to the low byte of INPUT_PWRDB and `0xFFFF` to
AFE_RSSI_CTL_1. Where wl takes them from there is not known.

### RSSI of received frames

`b43_rx()` sends LP-PHY frames through `b43_rssi_postprocess()`, the G-PHY
conversion of the JSSI byte. Nothing says the LP-PHY reports the same
quantity.

### Crystal entry of the 2062 init

`lpphy_2062_init()` takes the first entry of `freqdata_tab` above the
reference frequency. The table ends at 19200 kHz: the 25 MHz of the 5354
matches nothing and gets the last entry from the fallback. The 20 MHz of
the BCM4312 gets it too, and there wl writes the same values.

### Arithmetic of the rev0/1 RC calibration

The squared error is kept in 32 bits and wraps when a tone measures more than
about 16 times the first. If the first tone measures 0, every cap scores the
same and 128 is taken. On wl's measurements of the BCM4312 the errors stay
under 2^27 and the cap is wl's, 0x89. pmap: the loopback search before it
stops where `lpphy_loopback()`'s window says on all 416 runs that change
one of its first 26 estimates (the 13th in the capture); the calibration's
own estimates come after those.

## Not reviewed

Not compared with the specs or with anything else: the rev2 baseband init,
the 2063 radio init, the software rfkill, `lpphy_pr41573_workaround()`, and
the rev2 tables in `tables_lpphy.c`.

Compared with wl's bus on the BCM4312 only (`test/phy_lp`), where they agree
but for the entries above: the 2062 radio init, the rev0/1 RC calibration and
the loopback search, `lpphy_disable_crs()` and its restore, the periodic
calibration and its TX I/Q-LO part, `lpphy_tx_pctl_init_hw()` and the rev0/1
tables.
