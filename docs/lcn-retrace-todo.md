# LCN-PHY retrace: what is left

The LCN-PHY is measured by `test/phy_lcn` against the Compaq CQ57's BCM4313
attach capture (LCN-PHY rev 1, radio 2064 rev 1, SROM rev 8, internal PA, BT
FEM switch); `#n` are the capture's operations as `gates.sh` decodes them.
The scores are in `test/phy_lcn/README.md`.

*pmap* is b43-tools' perturbation map of wl on the same capture: one read
changed at a time, the writes that change with it. The map of 2026-11-30
covers the reads of `test/phy_lcn/pmap.reads` (`--per-read 8 --diffs 64`,
560 runs). Its four values exercise few bits of a register that reads 0
(0, 1, 4 and 13): its masks hold for the bits it tried.

The *virtual CQ57* is the same board, b43-tools' x86 QEMU with `bcm-board`
and `pmap/boot.sh`: wl 6.30.223.271 attaches on the capture's reads with
words of the SROM changed, and with `SCAN=1` scans channels 2-13 and back
to 1. Its run of the CQ57's SROM writes what the capture holds, and b43
scores the same on both. `test/phy_lcn/vboard.sh` scores b43 on its
variants (BFL_FEM, BFH_FEM_BT, board rev 0x1250, tempsense_option 0, maxpwr
and cck2gpo with a FEM); a read the variant moves is still served from the
capture, so a value wl reads back after its own write can be the capture's.

## Missing from b43

- **The rest of wl's 1 s watchdog** (the bulk decoding, from #110735 on):
  b43's `pwork_1sec` makes only the PHY's estimate and sense values. wl's
  turn on core rev 24 starts with 0x158, the shared memory at 0x15fa,
  0x1630, 0x1632 and 0x1570, REG 0x6c2, the DMA channels and 0x224, not
  `b43_watchdog_poll()`'s 0x4d0, which the LCN-PHY does not call; it reads
  0x4a4 once more after the sense values, then the 32-bit counters at
  0x06c0-0x06d4 (high, low, high), 0x010e, 0x010c and the TSF. It skips the
  PHY's part on a few seconds around its scans. No noise sample: wl never
  writes MACCMD. Its turns every 120 s are not in the capture, whose core
  wl powers down between scans: b43 makes them from the virtual CQ57
  (below).
- **The noise measurement, every 256 ms**: a request to the microcode
  and its answer, then a change of 0x434's input power offset. What the
  capture shows, in the order a turn goes:
  - The PHY's sample capture is armed: 0x6da bits 13 and 3 on (0x2048 at
    #8362, kept from then on), 0x5a6 = 5, 0x5a2 = 0xc3 (mode 3 in both
    fields), 0x5a5 = 7, 0x583-0x586 = 0x320, 0, 0x200, 0. These are the
    registers of brcmsmac's `wlc_lcnphy_samp_cap()`, with other values.
  - Then the request, in a block of shared memory the word 0x008e points
    to (0x702 here): +0x26 (0x0e50) a parameter, 5, or 0xfa (250) in the
    turn after a change of 0x434; +0x27 (0x0e52) a sequence number in bits
    4-15 and a state in bits 0-3, 1 when requested and 0 when stopped
    (wl's down, #723, ends with one); +0x28 (0x0e54) the microcode's
    answer, the sequence number with state 2. Each init starts again from
    0x10, then 0x21.
  - The answer is interrupt bit 18, `B43_IRQ_NOISESAMPLE_OK` (#23380).
    wl reads +0x27 and +0x28, sets MCTRL bit 28 (b43's TBTTHOLD), makes an RMW
    of 0x448, reads entry 0 of table 21 (16 bits), then all 160 entries
    (32 bits), and arms the next turn.
  - The samples: 80 complex ones, I on the even entries and Q on the odd,
    a 14-bit signed value in bits 4-17; bit 18 is 1 on I and 0 on Q, bits
    0-3 are 0b0101 on I and 0b1010 on Q. The DC is about +107 on I and -86
    on Q.
  - The decision: every 64 turns with samples (65 counted between two, 71
    after an init), wl reads 0x423, reads 0x434, writes its low byte, and
    reads 0x423 again (#58444-#58448): 21 of them in the capture, always a
    write, unchanged or not, between 0xfb and 0xfd and one step at a time.
    0x423 is 0x2a46 in every read. The higher the samples' power over the
    64 turns, the lower the offset, but the plain mean does not order the
    21 decisions (16 inversions): about 4% of the turns hold a burst, some
    7 dB over the noise with its energy at a random frequency. Which
    statistic wl takes over the turns, and how it leaves the bursts out, is
    not known. No other register's writes follow 0x434 in the capture: what
    the offset changes (RSSI, carrier sense) happens in the PHY.
  - The switch to channel 13, alone of the spur avoidance channels, sets
    0x434's low byte to 0xfb after the RMW of 0x416 and 0x420 (#106637,
    and every other switch to 13); the loop takes it back on channel 1.
  - The saves: 0x423, 0x550, 0x434 and 0x432 read before the 2064's init
    (#6045); 0x434 and 0x423 written back with an RMW and 0x550 with the
    value read there (0x164) at the first arming (#8353-#8357) and after
    every PAPD outside an init (#187541).
  The virtual CQ57 with `MPC=0` and a responder in place of the microcode
  (b43-tools' `pmap/noisex.py`: +0x28 the request's sequence with state 2,
  interrupt bit 18 until acknowledged, table 21's samples made per turn,
  0x434 holding what is written) makes the turns and the decisions, every
  65 turns, the first 70 after the init:
  - The offset is absolute, not a step: about 40 - 10 log10(P), rounded, P
    the samples' power with their mean taken off, whatever 0x434 held. +1,
    -5 and -11 for a standard deviation of 64, 128 and 256 on I and Q; the
    DC moves nothing.
  - A turn with a sample over 2048 on I or Q (2200 ends it, 2048 does not)
    from the ninth sample on ends there: wl reads no more of table 21 and
    the turn does not count. The first eight samples are not looked at.
  - The power is a floor that falls fast and rises slowly. From 128 to 256
    (6 dB) the offset is -5, -7, -8, -9 at the decisions 55, 120, 185 and
    250 turns after the step, from 128 to 181 (3 dB) -5, -6, -6, -7; from
    256 to 128 it is -5 at the first decision after. A quarter of the turns
    12 dB over the rest moves nothing; one turn at 128 in 16 at 256 takes
    it from -9 to -6 in 200 turns, one in 4 keeps it at -5. A filter in dB
    that rises 1/256 of the difference per turn fits the rises, but no
    fall rate fits both the step down and the one in 16: the rule is not
    known yet.
  b43 makes none of it.

## HT

HT20 runs at full rate on hardware as an AP, A-MPDUs both ways included.
What no capture shows and b43 takes from elsewhere:

- **PLCPFV on intact HT frames**: the LCN-PHY sets it in PHY RX status 0 on
  every HT frame of a client's, HT-SIG CRC good, acknowledged and decrypted
  by the microcode; the HT-SIG CRC judges them (`b43_rx_ht_sig_by_crc()`).
- **A-MSDU pieces**: one first piece seen, with neither the PHY RX status
  nor the response bit, as the BCM43227's; the pieces after it are taken as
  the BCM43227's too (`b43_rx_amsdu_by_last()`), not seen yet. Outside
  block ack sessions only: b43 does not ask for A-MSDUs inside A-MPDUs.
- **TX A-MPDUs**: built as brcmsmac does for the BCM4313, with the TX header
  and the two-package TX status of the BCM43227; wl's are in no capture.

## Firmware

`b43trace fw-from-capture <attach.txt> --format mmiotrace --rev 24 -o DIR`
rebuilds `ucode24_lcn.fw` (9962 words), `lcn0initvals24.fw` (561 writes)
and `lcn0bsinitvals24.fw` (35) from the capture, the names `b43` asks for
the BCM4313; wl's revinfo says ucode 0x340006e (832.110). The bsinitvals are
the band registers and 15 shared memory cells after them, written blind
(#12051-#12070 of the `--no-bulk` decoding): the IFS registers, 0x000c,
0x000e, the slot time, the beacon TSF offset, the synth PU delay,
0x1670-0x1672 and the eight cells 0x0770-0x080a at stride 0x16. A run of
blind writes ends before the OBJADDR select of the driver's access that
follows it. The files come from the proprietary driver: keep them out of
the tree.

## The shared memory

b43 no longer zeroes it on the LCN-PHY, as wl: every cell wl writes, b43
writes too (the whole bsinitvals, the MAC config block, the coreinit cells,
the beacon listen interval, the five host flag words at the bsinit). The
host flags are the core's shadow, BTCOEX and EDCF in it before the bsinit
as in wl, ANTDIV from `set_rx_antenna`. At the end of the attach window the
host flags and the ACK/CTS PHY control word are wl's (`cq57.sh`'s trace).

Settled by the virtual CQ57, with each bit of boardflags and boardflags2
changed (pmap): wl's BT coexistence, before the bsinit, is HOSTF1's BTCOEX,
HOSTF3 0x0100 and the wires: HOSTF3 0x2000 with BTC3WIRE, HOSTF2 0x0200 in
its place with boardflags2 bit 25 (3 wires only), HOSTF3 0x1000 and
ChipCommon's ECI (0x140-0x1dc) written without either. wl sets it without BFL_BTCOEX
too; b43 keeps BFL_BTCOEX as its condition and leaves ECI off, as on the
AC cores (`b43_bluetooth_coext_enable()`). HOSTF4 0x0040 is wl's but with
boardflags2 bit 14, HOSTF5 0x0080 with any boardflags. wl writes the ACK/CTS
word's antenna as brcmsmac (the last RX one), then antenna 0, antenna 1 with
boardflags2 bit 23 (#31517 of the `--no-bulk` decoding). The other bits the
sweep moves are of boards b43 has not seen: BFL_PACTRL (GPIO 9 in
ChipCommon's GPIO control), BFL_BTCOEX (ChipCommon 0x130 and 0x1e0),
boardflags2 bit 3 (HOSTF3 bit 0 and the shared memory 0x00c2-0x00c8),
bit 11 (ChipCommon's GPIO pull-up to output enable), bit 28 (radio 0x03c and
0x03d); BFL_XTAL_NOSLOW gives HOSTF1's DSCRQ, as in b43.

HOSTF5 0x0001 (MHF5_4313_GPIOCTRL) is wl's on every BT board but those
with a FEM below board rev 0x1250, which take HOSTF4 0x4000
(MHF4_EXTPA_ENABLE) as every other board with a FEM: brcmsmac's with
BFL_FEM, and the CQ57's without (`b43_4313_hostflags()`).
With a FEM wl sets ChipCommon's gpiocontrol bit 6 before the first core
reset, brcmsmac's `ai_epa_4313war()`, bit 5 too from rev 0x1250; b43 takes
both in `b43_gpio_init()`.

Settled: the basic rate map at the init is wl's (`brcms_c_set_ratetable()`
with the mandatory rates, `b43_basic_rates_init()`), from the direct maps
scanned once after RFATT (`b43_rate_dirmap_read()`, #31533, as the AC-PHY's), and 0x0480-0x04ff, no
table of the 832 microcode, is left alone as on the AC-PHY; the TX FIFOs
are brcmsmac's for core 24 (`b43_txfifo_init_ht()`);
the PHY TX control words keep the initvals' and get only their antenna, the
LCN-PHY's automatic one being the last RX antenna (0, brcmsmac's
PHY_TXC_LCNPHY_ANT_LAST). The EDCA parameters (0x0242-0x02ae) are the ones
mac80211 hands b43 with `conf_tx` at the interface's add, where wl keeps the
initvals' until it associates; PRMAXTIME stays b43's 1, its firmware never
answering probes. MIMO_MAXSYM and the A-MPDU watchdog (0x00ba, 0x003c) wl
raises to 0xffff and 10 for its 64K A-MPDUs (#33248), as
`b43_chip_init_mac()` does with HT.

## The whole of b43 on the virtual chip

`test/integration/cq57.sh` runs b43, its core included, against the attach
capture (profile `cq57`; bcma reads the SROM off the chip, in
`bcmn_bus_register()`'s order; the firmware rebuilt from the capture), and
scores the window from the capture's start to the op before wl's first MAC
enable (#1-#33281 of the `--no-bulk` decoding) against b43's trace cut at
its own first enable after the PAPD. On 2026-12-04, `--min-block 8
--gap-tol 2 --anchor-values`:

| ops | score |
|---|---|
| all | 28767/32792 = 87.73% |
| PHY, radio, MACCTL, I/O control | 15181/16410 = 92.51% |

What is left in the control operations, in the order they come:

- **The bus scan** (#1-#69): wl reads the chip id and the EROM; the harness
  builds the cores by hand.
- **The OTP** (#105-#117): wl reads words 0 and 0x14 of the SROM and the OTP
  registers before the SROM.
- **The PMU and the core resets**: wl's PMU and PLL sequences on chipcommon
  differ, and it cycles the core's wrapper more often; it sets the PCIe
  MDIO up again after the resets.
- **After the up**: wl's block on 0x49e and chipcommon (about 1245 ops).
- **The station's events**: `pipeline.timeline` reads an AP's (watchdog,
  templates, BSS up) and finds none here. The scans (channels 1-13, 15 of
  them), the three associations (#290980, #742070, #1055976 of the bulk
  decoding) and wl's watchdog while associated need their markers and
  their mac80211 calls.

## Operations of unknown purpose

wl makes them and no source explains them. b43 makes those whose masks pmap
gives: 0x4d0 &= ~0x10 and 0x478 &= ~0x3 at the init's start (#1679), 0x55d
|= 0x2 and |= 0x1 before the 2064's init (#6049) and |= 0x1 after the RX
antenna's 0x410 (#21020), 0x4a5's low byte set again after 0x4a8 in the
TSSI setup (#7083), 0x448 |= 0x8000 after every tune (#8251), and table
7's index 0, gain (0xc0), I/Q (0x140) and RF power (0x240), written back as
read once after every PAPD (all 7 of the capture): at its end outside an
init (#187503), at the turn-on after the init's (#22750), also when the PAPD
times out, never without one (BFL_FEM), and after the 120 s calibration's
reload; index 0 whatever 0x4a4's (pmap). Left:

- The pulse of 0x44a after the noise measurement's restore, at its first
  arming (#8358) and after the PAPDs outside an init: an RMW |= 0x44
  (pmap), then 0x80.
- wl's MAC writes around the idle TSSI (0x6b4, 0x6b8, 0x6f0): the core's,
  outside the harness.

Settled by the virtual CQ57's runs with a read changed: the six reads of
0x4a5, 0x40d and 0x4a2 between 0x4a8 and the RMW of 0x4a5 in the TSSI
setup (#7083), each register twice, are the registers of the ADC power-up
value, in its order, and no write follows from them; the RMW sets 0x4a5's
low byte to 0xff. b43 does not make the reads. The three more accesses of
0x4eb after the 2064's 0x4eb setup (#6069) are &= ~0x200, &= ~0x400 and
brcmsmac's field 6-8. On the spur avoidance
channels 0x416 and 0x420 get their high bytes, 0x9d and 0x13, after
0x424/0x425 (#55625); the two RMWs of 0x6d1 after a channel switch's
calibration results are &= ~0x4, as the init's.

## Modelled from the capture, to be confirmed

What b43 makes where wl's capture shows the operations but not their
reason, and where brcmsmac, when it has the step, differs. Each entry says
what the capture shows, what b43 does with it, and what would tell.

### Tables and init

- **TX gain table of the internal PA** (`b43_lcntab_tx_gain_tbl_2ghz_rev0`):
  wl's 128 entries at #3333, pad and BB multiplier taken off the capture.
  brcmsmac's `dot11lcnphy_2GHz_gaintable_rev0` differs on 103 of them, the
  pad on 70; whether wl's is a newer table or this board's is not known.
  The PA gain (0x60) and the fixed gm (15) are brcmsmac's and wl's.
- **RF power by pad gain** (`b43_lcntab_rfpower_ipa`): wl reads only the
  gain entry (0xc0+i) and writes 0x240+i; over the 128 entries the value is
  a function of the pad alone, consistent on every entry, 31 pads (1-31).
  brcmsmac computes it from the BB multiplier, which wl does not read. Pad
  0 never occurs in this table. With a FEM it is the same function of the
  pad, over the external PA's table (the virtual CQ57).
- **Switch control tables**: wl's five, by `BFL_FEM`, `BFH_FEM_BT` and
  the board rev as brcmsmac chooses (the BT ePA one from rev 0x1250), the
  CQ57's at #4484 and the others from the virtual CQ57: each 32 entries
  written twice. brcmsmac's repeat their entries 2-3 in 6-7 of every 8,
  wl's their entries 0-1, and wl's without FEM or BT swaps each pair of
  brcmsmac's `dot11lcn_sw_ctrl_tbl_4313_rev0`. RFSEQ (table 8): entries 0
  and 1 = 150 and 220 without a FEM, entry 4 = 200 with a FEM and BT
  (brcmsmac's 100 on every BT board), nothing on an ePA board without BT.
- **0x44a and radio 0x09b in the BU tweaks**: wl writes 0x84 between
  brcmsmac's 0x44a |= 0x44 and 0x80, in all four inits (#5807), and makes
  the RMW of 0x09b on this board rev 0x1107, below brcmsmac's 0x1204. The
  register is 0xff there. pmap: the RMW is |= 0xf0, as b43's, on every
  board; wl's condition is not shown, three of pmap's four board revs stop
  wl's attach and 0x1127 changes nothing.
- **The R calibration's end**: radio 0x129 bit 1 cleared after 0x057
  (#6101), only in the first init, the only one with the calibration.
- **The radio writes at the end of the 2064's init** (#6109-#6124): wl's,
  written as they are, only without a FEM, as brcmsmac's last three
  (0x032, 0x033, 0x039) are.

### TX power control

- **Where the hardware control starts**: index 180 and 0 packets
  (`B43_LCN_TX_PWR_CTRL_START_IDX`, `_NPT`), what wl writes to 0x4a4 and
  0x4a5 when it turns the control on (#8117). brcmsmac starts from 140 and
  1. pmap: the index is written as 0xb4 whatever 0x4a4 reads, and neither
  it nor the npt moves with the SROM's maxpwr, PA parameters, power
  offsets, RSSI parameters, antenna gain or ccode; a later turn-on would
  still tell.
- **Only `b43_phy_lcn_set_tx_pwr_by_index()` loads an index's gains**, after
  turning the control off; turning it off alone loads none. Every case of
  the capture fits: one transition and a load at #7421 (index 52, the idle
  TSSI's restore) and #10465 (index 30, the TX I/Q-LO calibration), one
  transition and no load at #8674 and in every recalculation.
- **The idle TSSI's restore loads the index, then restores the mode**
  (#7421, #7485); brcmsmac restores only the mode.
- **The TX I/Q-LO calibration loads index 30 twice** (#10465, #10726), where
  brcmsmac turns the control off and sets fixed target gains, then loads it.
- **0x4a9 bit 15 off when the control turns on**, after the gain override
  (#8130 and every turn-on, the register at 0): brcmsmac's
  `wlc_lcnphy_set_tx_pwr_soft_ctrl()` sets it in the same place, for the
  index the software control imposes.
- **The target at the init is 0** (0x4a7, #8110): wl's; brcmsmac sets
  `LCN_TARGET_PWR` (60). The rate table is written, there and when the
  control turns on, only once a recalculation has computed it.

- **0x525 after every write of the control's mode**: an RMW that leaves it
  at 0 in every case of the capture; b43 makes it as a read-back. pmap:
  written as read on bits 0, 1, 4 and 13; the others are not tried.
- **0x40b in the RSSI parameters**: 0x2280, vmid fine 0, in all eight
  writes of the capture (#7350 the first), where brcmsmac writes 0x40c's
  0x2284. pmap: `rssiparm2g` moves 0x40a, 0x4db and 0x4dc as b43 computes
  them, and neither 0x40b nor 0x40c.
- **0x4d0 bits 6-14 = 0x1f8 in the TSSI setup** (#7289): wl's; brcmsmac
  writes 0.
- **The TSSI mux after the PA**: brcmsmac's, with wl's write of radio 0x07f
  = 0 after 0x11a and without the two 0x4d7 bits at its start, which wl sets
  in the idle TSSI estimate instead (#7028-#7058).

### TX power recalculation

wl's steps are brcmsmac's `wlc_phy_txpower_recalc_target_lcnphy()`: the
control off, the 20 offsets at 0x340 (4 CCK, 8 OFDM, 8 MCS) and the target,
the control on, which writes both again (#22422 after the init, #87399 after
the switch to channel 2). The values, in qdBm, on the CQ57:

| channels | target | CCK | OFDM, MCS 0-6 | MCS 7 |
|---|---|---|---|---|
| 1-11 | 58 | +12 | -2 | 0 |
| 12-13 | 40 | +10 | 0 | 0 |

- **The offsets' sign**: power = target - offset, as brcmsmac's
  `-tx_power_offset`; the other way MCS 7 would be stronger than MCS 0-6,
  against the SROM.
- **OFDM and MCS**: the SROM's (66, 64, MCS 7 62), capped by a locale row
  (64 on 1-11, 44 on 12-13), less a backoff of 4 where brcmsmac has 6; the
  target is the lowest of them. The rows are of this board's ccode (XV):
  with any of pmap's four other ccodes wl caps neither OFDM nor CCK.
- **CCK**: the SROM's, capped by a row of its own (64 on 1-11, 48 on
  12-13), less the backoff, offset = target - power + 14. With it b43 gives
  wl's offsets on all 24 pmap runs of maxpwr and the four power offset words
  (on 1-11: a CCK nibble of 3 moves the offset by 2, of 1 not at all) and
  the capture's on 12-13. JP, on the virtual CQ57's scan, caps nothing on
  1-14; on 14 the target is the CCK rates' and the OFDM and MCS offsets are
  0x80 (`jp-scan`).
- **The target under 30**, and with PA parameters far from the board's:
  pmap's maxpwr 0x17 gives the offsets of a target of 13 and writes 30;
  0xad gives the offsets of 173 capped at 64 (target 60) and writes 30;
  pa0b0 0x58c1 and 0x0e2f write 0xaa and 0x32 in all three writes of 0x4a7,
  the warm-up's 0x40 included. None of it is explained; pmap's 64
  differences cut table 7 there, a run with more would show the TSSI table
  wl writes beside it.
- **The target is written every time**, unchanged or not (#22726, #87658);
  brcmsmac writes it only when it changes. When it changes, the control
  starts again from 1 packet, wl's 0x4a5 from #22731 on, and from the index
  it had: brcmsmac's `wlc_lcnphy_txpower_reset_npt()` resets both, but in
  the scan at #450197-#482262 of the bulk decoding the target goes from 58
  to 40 and back and every turn-on starts from 0x98, the watchdog's.
- **The watchdog's estimate** (`b43_phy_lcn_tx_pwr_update_npt()`), every
  second with the control on: once the frames since the last estimate or
  turn-on exceed 2^npt, the npt read back goes up by one to at most 2, and
  0x473 less its bit 0 becomes the start in 0x4a4 at once and at the next
  turn-on. Every turn-on writes npt 1, never the watchdog's 2: wl keeps no
  npt from it, where brcmsmac's keeps the one it read. brcmsmac neither
  raises the npt nor writes the start there, and calls it only when the
  control turns off. The capture's 156 turns fit; whether the 2 is a
  ceiling or a value wl sets is not known.
- **0x476 and 0x477**, read by the watchdog right after the estimate and
  once when the control turns on (#8138): brcmsmac's tempsense registers,
  read without its setup as `wlc_lcnphy_tempsense_new(pi, 0)` does. b43
  keeps them in `lcn->sense`; that they are a temperature on a board
  without the temperature based control is not shown. The watchdog's
  estimate runs when the mode's bits 14-15 are both on, whatever bit 13
  (the virtual CQ57 with the turn's 0x4a4 changed).
- **The regulatory limit less the antenna gain, and the user's**, applied to
  both chains as the HT-PHY and brcmsmac (`channel.c`) do: not in the
  capture, whose channels have none in the harness. The CQ57's SROM has an
  antenna gain of 8 dB (`ag0`): under a 20 dBm limit, 12 dBm, against wl's
  15 on channels 1-11. pmap: four values of `ag0` move none of wl's writes.

Settled by pmap: the TSSI to power table is `b43_phy_lcn_load_tssi_pwr()`'s
from `pa0b0`-`pa0b2` (0xc2-0xc6) on 12 runs; wl uses nothing of the SROM's
0xe0-0xe6.

### Warm-up and PAPD calibration

After the init's calibration, with the control on (#17725-#21012), as wl:
brcmsmac has neither, so the capture is the only source, and all 7 of them
are on channel 1.

- **The warm-up's start**, in all 7 (#17484 the first): 0x4a5 and the mode
  read, the control turned off and on again, so it starts from the index
  and npt of the last estimate, before the offsets are cleared.
- **The warm-up**: the offsets cleared, the target at 0x40, 50 dummy frames
  (`b43_dummy_transmission()`) each followed by the control's index
  (`b43_phy_lcn_get_current_tx_pwr_idx()`), between deaf modes. 50 in every
  warm-up of the capture, also when the index settles after 3 (#184388): no
  stop condition. The PAPD loads the index it settles at (#19632, 0x44 from
  0x473 = 0x88). pmap: the first 8 of the 50 index reads move nothing, not
  even the frame count; the last one is the PAPD's index, (0x473 & 0x1ff) /
  2.
- **The PAPD's helpers are b43's**: the RX gain override, `tx_pu`, the RX
  gain by distribution (brcmsmac's, now with biq2, lna1 and the TR switch),
  `set_tx_pwr_by_index`, the AFE clock init, the TR switch override, the TX
  filter latch. 0x671 = the index's RF power times 8, as 0x6a6 in
  `b43_phy_lcn_load_tx_pwr_index()`.
- **The engine's setup is wl's on channel 1**, written as it is
  (`b43_phy_lcn_papd_setup[]`, the 8 samples of table 21, the radio
  loopback values): which values depend on the channel, the board or the
  index is not known. A capture on another channel would tell. pmap: none
  of the SROM's maxpwr, PA parameters, power offsets, RSSI parameters,
  antenna gain or ccode moves it.
- **Table 24's bit 19** (0x80000) is set in every write and absent in the
  reads back: taken as a write flag. The post-processing copies entry 5
  into 0-4, 0x3e into 0x3f and 1 into 0, as wl.
- **The PAPD compensation** is 0x676 bit 7, 0x6da bit 0 and three nibbles
  of 0x86c (4 each): wl turns it off before the calibration, in that order,
  one RMW per nibble, and on after it. At the attach it is off already, so
  the RMWs leave the registers as they are; at #187615 it is on and they
  clear 0x676 0xb8a0 to 0xb820, 0x6da 0x2049 to 0x2048, 0x86c 0x444 to 0.
  These are the only bits of the three that change in the capture.
- **Around the PAPD, from brcmsmac's fields and the capture's changes**:
  0x4eb bits 0-2 = 3 (2 with a FEM) and bits 3-5 = 3, the fields of
  brcmsmac's init, restored with 0x4ea to its 0x4688 and 0xb; 0x631 |= 0x15,
  as brcmsmac's RX I/Q calibration; radio 0x0ff bit 4 and 0x007 bit 0 off,
  the bits the I/Q-LO loopback turns on (the only ones that change in the
  capture); radio 0x0d7 bit 3 on after the calibration (likewise).
- **wl's RX gain** writes, after brcmsmac's fields, lna1 again into 0x4b1
  bits 11-12 after the TR switch (pmap) and into 0x4e6 bits 3-4 (as
  brcmsmac's other `set_rx_gain()`), then clears 0x4ae bits 12-15, the only
  bits of 0x4ae that change in its 77 calls.
- **0x4d7**: read once more, then saved; after the calibration bit 3 and
  bits 12-14 come back from the save, in that order (pmap: the save is the
  second of the three reads before the first write).
- **The registers wl reads after the calibration** (0x671, 0x673-0x676,
  0x679, 0x6da) are written nowhere else in the capture: not a save. b43
  reads them for the calibration statistics only (`papd/regs`).
- **The PAPD's end**: after the control's turn-on, the pulse of 0x44a and
  deaf mode off, in all seven PAPDs of the capture (#20983 the first).
  After the four of an init only, before the RX antenna (#20994-#21012):
  the control set to HW again, which reads 0x4a4 once, so without reading
  the mode first, deaf mode off again and the TX gain override off. Which
  of wl's functions makes them is not known.
- **The PAPD's RMWs that change nothing in the capture**, their masks from
  the virtual CQ57: 0x4b0 |= 0x100 before the first RX gain (#19587), 0x6a3
  &= ~0x2 after bit 0's pulse, 0x6c9 &= ~0x1000 after table 24's init
  (#19984), 0x939 |= 0x800 after 0x938's, 0x676 |= 0x80 once the
  calibration succeeds, and after 0x4eb's restore radio 0x0d7 &= ~0x2 then
  |= 0x8, 0x128 &= ~0x8 and 0x116 = 0, before the radio's restore writes
  0x116 again.
- **Not understood yet**: the TX gains read before the index is loaded
  (#19629), not restored: pmap finds nothing that depends on them but bit
  15 of 0x4fd, which the next write of 0x4fd keeps. It shifts the harness's
  reads of those registers.

### Channel

- **The 2064's 0x03d by channel**: 0xa on 1-3, 0x9 on 4-7, 0x8 on 8-14, as
  every tune of the capture and of the virtual CQ57's JP scan writes it;
  brcmsmac writes 0x3.
- **0x942 in the spur avoidance**: wl writes 0xf, 0, 0xf turning it on and
  0, 0xf, 0 turning it off, after the 0 of the channel tweaks; brcmsmac
  writes 7 or 0 once. Written as wl does, 0x93b/0x93c before them turning
  it on and after them turning it off.
- **0x424/0x425 on the spur avoidance channels** (5-8, 13): 0x25 and 0x590f,
  wl's on every tune of the capture; brcmsmac's 0x1f and 0x590a.
- **The pulses of the AFE overrides after a tune**: bits 0 then 1 of 0x43b
  and 0x43c, override on, value on, value off, override off (#8317, and on
  every switch). The name is b43's.
- **The TX filters**: wl's coefficients are brcmsmac's CCK type 25 and OFDM
  type 2 with the numerator negated (b0, b1, b2 of each section), the
  values 16-bit sign extended; kept under those types. Without a FEM wl
  loads OFDM 2, brcmsmac a type 3 its table lacks. wl writes the first
  coefficient twice and latches the filter (0x6da, 0x6d3).
- **No second tune after the init**: wl tunes once, inside the init, before
  the calibration; `b43_phy_init()` skips its tune for the LCN-PHY as for
  the HT-PHY.

### Calibrations

- **A read of 0x4a4 in the TX I/Q-LO calibration**, after 0x6da = 0xffff
  and before the first command, in all four of the capture (#11071 the
  first, 0x10b4 every time): wl's, its use not known. b43 makes it too,
  so the harness's later reads of 0x4a4 get their own values. pmap: no
  write depends on it.
- **The idle TSSI starts from the control's index** (0x4a4, 0x473, #8458),
  which it loads back at its end (#9973, index 90), as wl; brcmsmac takes
  its cached index.
- **The periodic calibration's end**: wl reads the mode at its start
  (#8417) and restores neither it nor an index at its end, where brcmsmac
  does; each calibration restores its own.
- **The periodic calibration's preamble** (#8419-#8444), all 4 of the
  capture: deaf, the PAPD compensation off, the TX I/Q-LO coefficients
  cleared (radio 0x089-0x08c = 0x88, `wlc_lcnphy_set_tx_iqlo_coeffs()`'
  value for 0, then LOCC and IQCC). Off, the compensation also keeps the
  harness's reads of 0x676 in wl's order for the PAPD. The radio's four
  are cleared again before every TX I/Q-LO calibration's commands
  (#10786).
- **The order of the init's calibration**: deaf, the idle TSSI estimate and
  the TSSI to power table, the TX I/Q-LO calibration, the RX I/Q one, as
  wl (#8417 on). brcmsmac's `wlc_lcnphy_periodic_cal()` runs the I/Q
  calibrations first.
- **The TX I/Q-LO commands**: wl's seven (0x8421 and 0x8423 where brcmsmac
  has 0x8434), each with brcmsmac's number.
- **The TX I/Q-LO calibration's loopback**, the same 90 operations in all
  four of the capture (#10819 the first): brcmsmac's radio list with 0x0ff
  again and 0x0c0, 0x0ca, 0x0c5, saved and restored; 0x03a cleared bit by
  bit; 0x025 = 0xe then bit 0; no 0x012, 0x036 = 0x11 or 0x112 bits 1-2,
  which wl never sets in the capture. The read-modify-writes that leave the
  registers as they are take pmap's masks: 0x03a &= ~0x6 the second time
  and |= 0x1 the third, 0x11a |= 0x10 then |= 0x8 (brcmsmac's 0x18 then
  0), 0x4d7 |= 0x1 the first time (on the virtual CQ57 with
  tempsense_option 0, without the idle TSSI that sets it before) and |=
  0x40 the second; 0x4eb's in the cleanup keeps every bit pmap tried.
  0x4d7, saved before the radio, is written back at the end.
- **The LO coefficients after the calibration**: radio 0x089-0x08c, each
  read twice, as `LCNPHY_IQLOCC_READ()` evaluates its argument, before the
  results are read from table 0 (#11646). brcmsmac calibrates again at
  index 16 when fi and fq are both at 15; never in the capture.
- **The RX I/Q calibration's loopback is wl's**, the same in all four of
  the capture (#13169-#13214): radio 0x098 = 3 only, 0x44c |= 0x1800,
  0x44d |= 0x2000, 0x938 bits 0-8 and 0x939 = 0x09e in them, 0x43b/0x43c
  bits 0-1, 0x6d1 bit 2 (cleared again before the results), 0x4b7 =
  0x6c00, then 0x938 bits 9 and 11, 0x939 bit 11 cleared, 0x4b0 bits 3
  and 11; no TR switch override. brcmsmac writes ten radio registers and
  other override bits. wl saves 0x112, 0x0ed, 0x0ec and 0x4b7 too, reads
  the TX gains under the override, and restores every register it saved,
  0x44c with its own value (brcmsmac writes 0x44d's into it). The masks
  are the bits that change on the CQ57, but where the register does not
  change there: 0x939 &= ~0x200 before 0x938's bit 9, 0x4b1 &= ~0x2000
  (pmap, on the bits it tried).
- **0x4b1 in wl's RX gain**, in the RX I/Q calibration's gains and the
  PAPD's: lna1 into bits 11-12, bit 9 off, bit 10 off, and after the TR
  switch lna1 again (pmap, with bits 11-12 set in the reads).
- **The calibration's cleanup**, 77 operations in all four: the tone
  stopped first, then the loopback restored, where brcmsmac does the
  reverse; the gains are the current ones (index 30's), wl calls it
  without target gains, where brcmsmac's table calibration passes gm 7,
  pga 0, pad 21.
- **The RX I/Q calibration's tones**: amplitudes 60 and 120 (#13249,
  #13377), brcmsmac's 20 and 40; the gain search and the ratio test are
  brcmsmac's. The compensation is `b43_rx_iq_comp()` of `calibrate.c`,
  shared with N, HT and AC, rounding the root of b as wl does: on the CQ57
  wl's estimate (#17295-#17300) gives b = 0x3e6 rounded, 0x3e5 truncated,
  and wl writes 0x3e6 (#17308). Not a hypothesis any more.
- **The results a channel switch loads**: the TX I/Q coefficients (sign
  extended from 10 bits, as wl writes them there, 0xfff1, where after the
  calibration it writes 0x03f1), the LO, the radio's LO (0x089-0x08c, read
  back after the calibration) and the RX compensation, in wl's order
  (#86227-#87398).

## Covered by the virtual CQ57 only

What b43 makes from wl's runs on the virtual CQ57, the variants of
`vboard.sh`; the scores are in `test/phy_lcn/README.md`.

- **Boards with a FEM** (`epa`, `btepa`, `btepa-p250`): the external PA's TX
  gain table (brcmsmac's, as b43 had it), its switch control table and RF
  power, the TSSI after the external PA (the mux's 0x07f, 0x028, 0x112,
  0x005, 0x4d0's field at 0, 0x028's field at 1), the OFDM filter 0 with
  the numerator negated as the other filters, 0x44e's low byte set and
  0x44f's cleared around the RX I/Q calibration, and no warm-up or PAPD.
  The TX power's backoff is 6, brcmsmac's, and the CCK rates' offset 6
  (`epa-mp60`, `epa-mp72`, `epa-cck3`: targets 48, 58, 56 and offsets as
  wl's).
- **The temperature based control** (`temp`, tempsense_option 0; 1 and 2
  write the same): the sense setup as brcmsmac's with its two TODOs, the
  ADC power-up value computed and 0x4a5's low byte set again, no radio
  0x112; the control's turn-on is the soft control, with CCK offsets 6
  (brcmsmac's 22) and index 0 whatever the sense values, the slope, maxpwr
  or cck2gpo; the offsets' clear skips the rates', and the warm-up and PAPD
  run with a target of 0. After a channel switch, with the mode's bits
  14-15 on, wl sets 0x4a9 bit 15 and reads the index back. Every 120 s wl's
  watchdog sets the index to 0 again, then reads the mode and the sense
  values (`b43_phy_lcn_tempbased_adjust()`); brcmsmac's calibration on a
  change of temperature or after 90 of these turns is not seen in 300 s.
- **The calibration every 120 s** with the hardware control, which the
  capture lacks: wl's watchdog runs once `mpc` is off (`MPC=0`, see
  `test/phy_lcn/README.md`). Deaf, the TX I/Q-LO calibration, the 2064's
  VCO calibration, the idle TSSI and its power table, the TX gain table and
  its RF power written again with table 7's index 0 read and written back,
  then the index and the mode restored (`b43_phy_lcn_glacial_cal()`),
  brcmsmac's `glacial_timer_based_cal()` with its CTS duration.
- What is left on these boards is what is left on the CQ57: the noise
  measurement, the PAPD's reads of unknown purpose.

## Not covered by the capture

- LCN-PHY revs 0 and 2. 5 GHz, which rev 3 alone has here.
- On rev 3 (the BCM4330, `test/phy_lcn/README.md`): the noise measurement,
  which needs the microcode, the periodic work, what the firmware does on the
  channels a scan visits, and the PAPD's limit in a search's first trial from
  channel 149 on (`b43_phy_lcn_papd_trial()`).
- On rev 3, the TX power at a join. On channel 48 the stock firmware sends
  15 probe requests before it authenticates, and its first frames rise from
  -94 to -82 dBm at a monitor within them. b43-next authenticates after
  mac80211's one probe, at -90 dBm. Its RTS frames held at -82 dBm under
  pings of 84 bytes and reached -78 within 4 s of pings of 1000, the
  hardware control's index then 16 (it starts from 80); the firmware's are
  at -78 too, at the same target (0x4a7 0x30). A capture of the firmware's
  0x473 and 0x4a4 through a join would tell whether it starts its control
  from another index.
- The polling of 0x451 (I/Q-LO calibration) and 0x481 (I/Q estimate):
  hardware timing, b43 polls fewer times than wl.

## The harness

- `test/phy_lcn/gates.sh` scores the attach, the second scan's channel
  switches and the PHY's part of every watchdog turn; the first scan
  (#45250-#82148) and the associations are not scored.
- `test/phy_lcn/vboard.sh` scores the attach of the virtual CQ57's variants
  and the channel switches of their scans, with gates.sh's windows.
- The capture has no marks: the windows are found by patterns, see
  `gates.sh`.
