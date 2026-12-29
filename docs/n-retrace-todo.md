# N-PHY retrace: what is left

The gate is `test/phy_n/gates.sh --min-block 8 --gap-tol 2`, against the
RT-AC56U's cold captures (BCM43217, N-PHY rev 17, radio 2057 rev 14,
external PA and LNA; wl 7.14.164.18 under DD-WRT r66477); the scores are in
[`test/phy_n/README.md`](../test/phy_n/README.md). Operation numbers here
are from `cold-2g6-20`.

## Changed, to confirm

- The A-MPDUs' preload from the first TX FIFO underflow on
  (`dma_ampdu_underflow()`), for the PHY TX errors of the HP BCM43228's 40 MHz
  uploads. It does not end the RT-AC56U's BCM43217's: about 90 a load, reason
  6, PHY error 0x0004 (Flatstik, #165). To find: their MPDUs and bytes against
  the preload, in the function's debug line, there and on the HP.
- An A-MPDU without TX status for 10 checks (500 ms) ends its wait
  (`b43_dma_ampdu_timeout()`), for the RT-AC56U's BCM43217's downloads that
  stop for 26 s with 784.2 and with 832.127 (Flatstik, #165). To find, in its
  warning: whether a TX status waits unread (`XMITSTAT` bit 0), whether the
  chip took the frames off the ring (`the chip at`), and whether the
  download goes on. On b43-tools' virtual BCM43228 it did not fire in three
  runs, none of which stalled.
- The BCM4331's check for an overdue A-MPDU (`b43_ampdu_kick_work()`) on the
  N-PHY and as an AP, for the RT-AC56U's BCM43217's TCP downloads, about 95
  Mbit/s or about 5 at random (Flatstik, #165). To confirm: `A-MPDU TX status
  overdue` in the debug log of a slow one, and the downloads with it.
- A-MPDU members at least 4 us apart (`b43_ampdu_tx_density()`), from
  reverbd's A/B of wl and b43-next on the virtual 43217 only (#54). To
  confirm: a two-stream client's HT40 upload on the RT-AC56U, and wl's null
  delimiters in a capture of its TX headers at other rates and lengths.

## Open

- Inside the RX I/Q calibration (#25240-#26214): b43 writes table 27 at
  0x14a where wl does other things.
- Inside the TX I/Q-LO calibration's phases.
- The small blocks of `up` b43 does not write: the CRS registers from
  `STRA_2U` 0x1df on (#953), the 20 MHz TX filter coefficients
  `TXF_20CO_*` 0x186-0x196 (#3295, b43 writes 0x2c6 only), table 7 from
  0x152 (#3445), and an RX gain block, 0x0c75 = 1 then 0x021/0x2a8 polled
  and gain tables 0-3, 7 and 8 (#3547, 313 ops).
- `ssid` and `bss-up`, what wl does when the BSS starts: b43 runs none of
  it on the N-PHY, and the gate does not score them.
- 40 MHz: the gate runs at 20 MHz only.

## The BCM43228 at 5 GHz

N-PHY rev 16 with radio 2057 rev 9, internal PA: wl 6.30.223.248 (ucode
832.122) on an HP card (subsystem 103c:182c, board type 0x182c) in an x86
desktop, `bcm43228-rev0/hp-182c/traces/mmio-attach/attach.txt.gz` in
b43-next-traces; operation numbers here are from its mmio2ops output. The
capture has no marks, and it is not cold: wl read ucode 986.137's revision
from SHM before its upload. It holds scans of channels 1-13, 36-64, 100-140
and 149-165 at 20 MHz, and associations at 40 MHz on the centres 38, 46 and
151.

A band change, and a change of width, runs a band init (the 5 GHz one at
#56925-#63299, the 2.4 GHz one at #91172-#98364, a 40 MHz one from
#168428), and a channel change in the same band runs only the channel
switch (#63300-#64299 is 36 to 40). The `switch` flow of the harness matches
the start of every switch of the capture (radio table, BW registers, BPHY
reset, classifier, iPA bias); the `full` flow against the three band inits
leaves the differences below, by the last value written (the harness serves the window's reads, and the full init's RCAL
and RCCAL polls run past it).

wl 7.14.89.14 on Revèrbd's `hp-182c-d6220` tunes the same chip to all it
lists with country ALL: channels 1-14, 36-64, 100-140 and 149-165, and at 40
MHz the 2.4 GHz pairs and the centres 38, 46, 54, 62, 102, 110, 118, 126,
134, 151 and 159. Where both wl went, the radio 2057 rows are the same.

Captures needed: a cold one per band, marked as the hitchhiker's guide
says.

*Changed, to confirm* on the board:

- The radio 2057 rev 9 table has every channel and centre of wl 7.14.89.14,
  34, 38, 42 and 46 included, which it lists for Japan only; b43 offers them
  there only and 802.11's 40 MHz pairs only (`b43_restrict_5ghz()`), and HT
  on 5 GHz as on 2.4.
- Channel 144 and the centre 142, which wl refuses in every country: the PLL
  and bandwidth words follow the frequency exactly on the other 37 rows at
  5 GHz, the tuning is 5700 MHz's.
- At 40 MHz, `PAD_BIAS_FILTER_BWS` 0x4c on both cores (0x3c at 20).
- The iPA's bias on every 5 GHz tune, in wl's order: below channel 100
  both cores' `IPA5G_IMAIN` then both `IPA5G_CASCONV` at 0x14, from 100 on
  core by core at 0x12.
- The metric data weights (table 30 at 2) at every 5 GHz tune: 0x44444444,
  0x00444444 on the centre 151.
- The TX filter's capacitors of core 2 (table 7 at 0x163-0x169) at 5 GHz, and
  the iPA's bias filters left at the radio init's 0xee. The init also clears
  radio 0x0fe, which wl never writes: the kernel's b43 leaves 0xff there, and
  the capture's radio inits keep what was written before them.
- A band change with a new width runs one init, at the new width's clock.
- Spur avoidance on channel 128 at 20 MHz and on the centres 102 and 151 at
  40, off everywhere else; the PLL is programmed only when the mode changes,
  as wl does.
- The TX power at 5 GHz: the SROM's rates less 6 quarter-dB, of the width in
  use. The target (0x1ea) and tables 26/27 at 0x044-0x093 are wl
  7.14.89.14's without a locale's limits, MCS 7 and 15 1 dB lower on the
  centre 151 included.
- The band init's tail at 5 GHz, as `b43_nphy_channel_setup_2057_rev9()`:
  0x09f, `NONPAYDECODETIMEOUTLEN`, `TISRC_TLEN` at 40 MHz, `TIMEOUTEN`,
  0x30b, the XTAL sizes (radio 0x00e, 0x00f, 0x030, 0x0ce, on both bands),
  0x323 and the noise variances (the second set at 5 GHz, at both widths);
  table 16 at 0x33/0x35.
- The gain control at 5 GHz (`b43_nphy_gain_ctl_workarounds_2057_rev9_5g()`),
  its CRS high power threshold (0x274/0x277), the auxiliary ADC's VMID and
  gain at 5 GHz, the 5 GHz TX gain table (the harness lacked the SROM's 5 GHz
  values) and the RF power offsets at 5 GHz.

- The periodic calibration at 5 GHz too, after each channel change and every
  two minutes: `b43_nphy_perical_run()` leaves what wl's run on the centre 38
  does (#1569500-#1598420). On a channel's first run, as wl, the idle TSSI
  and the power control's setup come between the RSSI and VCO calibrations.
- The TX gain pre-calibration, in both bands: see below.
- The PAPD at 5 GHz: the gain search on the PGA, the 5G coupler, baseband
  multiplier 107 at 20 MHz and 75 at 40, epsilon entries 0-35 smoothed over
  5. wl 7.14.89.14 starts the full pass at 17 (0x29f), wl 6.30.223.248 and
  b43 at 25.
- The PAPD's sequence, on both bands, wl 7.14.89.14's too on `hp-182c-d6220`:
  PHY 0x358 at 0 before each run (249 of 249 in the capture), and at 2.4 GHz,
  where b43 followed brcmsmac, radio 0x081/0x106 (`TR2G_CONFIG1`) cleared
  meanwhile, the coupler's attenuation 0xf2 and 0x2e5 at 0x10 in the gain
  search. b43 leaves out reads alone: of 0x340/0x341 at the tone and of
  0x2b1/0x2b2, 0x2bf/0x2c0 at the end. Without 0x358 the board on channel 112
  at 40 MHz found the saturation at PGA 15 and 13; wl finds 10/10 on the
  centre 38 and 12/8 on 151.
- The PAPD again from the 1 s watchdog, with the power control on (0x1e7) and
  a core's gain index 2 or more from the last PAPD's. No exception in the 71
  ticks of wl 6.30.223.248 nor in the 708 of wl 7.14.89.14 on
  `hp-182c-d6220`, with 0x1ed/0x1ee moved on purpose; brcmsmac waits for 4.
- PHY 0x324 bit 8 clear at 5 GHz: neither wl 6.30.223.248 nor 7.14.89.14
  writes the register, b43 set the bit at 40 MHz on both bands. On channel 112
  at 40 MHz, at -57 dBm, one MPDU in four came with a bad FCS.
- The microcode's OFDM responses (ACK, CTS, Block Ack) in CDD at 5 GHz: wl
  6.30.223.248 leaves the rates' PHY control word 1 at 0x000a, 0x020a, ...
  0x1a0a on every 5 GHz channel, at 20 and 40 MHz. At 2.4 GHz it takes SISO on
  channel 1 at the up and CDD on the others; b43 has SISO on all of them.
- The legacy OFDM frames and the RTSs in CDD at 5 GHz too: wl 6.30.102.7 (the
  DSL-3580L's, firmware 784.2) on the virtual board sends its management
  frames with word 1 at 0x000b, its RTSs at 40 MHz with 0x100d.
- `TSSIA` 0x21 at 5 GHz, the TSSI gain the power loop runs with.
- The idle TSSI on a NO_IR channel, skipped only during a scan, its returns to
  the operating channel included, where wl plays no tone. With the world
  domain channel 112 is NO_IR also while associated: the power loop ran with
  channel 1's idle TSSI, and the uploads peaked at 49 Mbit/s against 104 after
  `iw reg set IT`, same module.
- Nothing calibrated during a scan, its returns to the operating channel
  included: wl restores what it has (4476 PHY and radio writes a return, none
  to IQLOCAL_CMD, IQEST_CMD or SAMP_CMD) and calibrates 11 times in the
  capture, at the up and on a new operating channel. brcmsmac's
  `SCAN_RM_IN_PROGRESS` is on the same functions: the idle TSSI, the init and
  the multi-phase calibration, the PAPD watchdog, the noise sample.
- A new channel's TX I/Q-LO calibration in full, from zero, in all six phases,
  and the second one too: wl's 11 in the capture are, and 6.30.223.271's on the
  virtual board, 120 s later. b43 took the last channel's coefficients and the
  short commands instead; wl uses those only to repeat it on the same channel.
- The baseband multiplier's second copy (table 15 at 0x5f) with the first one
  at a fixed power index. After a calibration b43 left the TX gain
  pre-calibration's 0x4040 there.
- The power loop's start at 5 GHz: gain index 0x12, set before the control
  goes on, and then the one the loop had when it was turned off. wl keeps it
  for the band, across channels, scans and visits to 2.4 GHz (0x24/0x21 after
  the first association). b43 had 0x32 instead of 0x12.
- The antenna switch control (table 9) at 0x10-0x18 and 0x30-0x38 at 5 GHz,
  the 2.4 GHz values 0x10 cells further, and the first TX to RX delay (table
  7 at 0x090) 0x46 on both bands.
- On N-PHY rev 7 and later, the T/R switch forced to 2 on both cores in the
  TX I/Q-LO calibration, and 0x2ff bit 13 released after it and after the RX
  I/Q one; on revs 16 and 17, the carrier search off until the samples play.
- The interference mitigation, the CRS threshold from the noise and the radar
  detection: next sections.

Open:

- The switch from channel 1 to the centre 110 at 40 MHz, which no capture
  has, against wl 7.14.89.14 on `hp-182c-d6220`, with every
  read-modify-write's mask from pmap's method (what it reads at 0, 0xffff,
  0x5555 and 0xaaaa): up to the end of the init 3924 of wl's 4035 PHY, radio
  and table writes are b43's in order, the radio's 82 all. After it wl 7.14
  puts back the gain codes it read after the PHY reset (0x021/0x2a8 0x624,
  table 7 at 0x106/0x107) and the CRS threshold; wl 6.30.223.248 leaves
  0x644 and 0x643f on the board, and so does b43.
- b43 tunes three times on a band switch, wl once.
- wl 6.30.223.248 caps the capture's 5 GHz powers further, below channel 149
  most, by its locale; b43 has cfg80211's limits.
- After the band inits these still differ: the TX power control (0x1e7,
  0x1e9, 0x222, 0x297/0x298, 0x29b/0x29c),
  the RSSI calibration's results (0x1a4-0x1b7, radio 0x0b4/0x139), 0x0e7
  and 0x0ec, 0x2ff and 0x342/0x343; at 40 MHz also 0x08f, 0x091/0x092, 0x0a5, radio
  0x17a/0x17b and 0x19a/0x19b, and table 17 (zero in wl, b43's calibration
  tone); at 2.4 GHz 0x340/0x341 and 0x343.
- wl 6.30.223.248 differs from the BCM43227's wl that b43's 2.4 GHz code
  follows: it writes the band init's tail at band inits only (b43 on every
  switch), never 0x324, on every 2.4 GHz switch table 16 at 0x12-0x15 and
  0x32-0x35 by read-modify-write (0x020c0257 and 0x020c0277 at 0x32 and
  0x34 after the band init, 0x020c020c in b43), and the strength filters in
  another order.
- On b43-tools' virtual chip (Revèrbd's `hp-182c` board) b43-next probes the
  chip, reads its SROM and starts hostapd on channel 36 at 40 MHz. The MAC
  suspends its ucode left unanswered waited on the N-PHY's RX I/Q estimate,
  which the chip models now. A station (`boardd.py --station`, MCS 7 at
  40 MHz) authenticates, associates and uploads 20 A-MPDUs, 324 frames, on
  channels 36 and 157, and at 20 MHz on 36 and 6. The chip does not model the
  analog side: what the calibrations find needs the board.

## The BCM43228's interference mitigation

wl 6.30.223.248 in the capture, and 6.30.223.271 as a station on Revèrbd's
`hp-182c` with the false CRSs, the wideband samples and the noise chosen from
outside; its interference mode is the default, 3 (automatic). The rules below
are what those runs fit.

At 2.4 GHz and 20 MHz, `b43_nphy_aci_tick()`:

- Once a second wl reads the false CRSs (SHM 0x10e; the bad PLCPs at 0x10c do
  not count). A mean of 100 a second over 8 s asks for a scan, checked every
  2 s; so does a new channel, once.
- The scan tunes to the channels 4 below and 4 above, those that exist, and
  takes 100 wideband samples of each core (0x1c9, 0x1ca) at the RX gain
  0x24f. A mean square of 336^2 on either core is an interferer, 335^2 is
  not.
- With one, the 29 PHY registers, 4 table cells and 2 radio registers of
  `b43_nphy_aci_mitigate()` change, the same at every power (#1734290 in the
  capture). Then wl scans every 15 s, and puts them back at the fifth scan in
  a row that finds nothing. Off the channel they are back too.
- wl 7.14.89.14 as an AP, in the same mode, never scanned in 20 minutes at
  640 false CRSs a second, without a station: b43 scans as a station only.

In both bands and widths, `b43_nphy_noise_adapt()`:

- After the first calibration on a channel wl takes the microcode's noise
  samples for 8 ms with the carrier search off, and writes the low byte of
  0x27d, 0x280 and 0x283, at least 0x40: 8 log2(P) less 48 at 5 GHz and 40
  MHz, less 40 elsewhere, P the mean of the noisier core's 4 lowest samples.
  For more than 0x54 at 5 GHz and 20 MHz, 0x4c elsewhere, it leaves the
  init's.
- wl 7.14.89.14 as an AP writes the same values for the same noise at 5 GHz
  and at 2.4, and is the only one seen at 40 MHz there. The formula is one
  step above wl at some points (10000 and 20000).
- On the noise of the capture's five windows at 5 GHz and 40 MHz b43 writes
  wl's values: 0x43, 0x4c, 0x42, 0x49, 0x49 (flow `noise-crs`).
- wl loses the threshold at a scan's band init; b43 puts it back on the
  return to the channel.

Not copied: after the first association wl 6.30 also writes 0x020/0x021,
0x280/0x283 and table 7 at 0x106 with values it saved at an earlier init, and
the first scan undoes them; 7.14 does not. Not seen: the mitigation at 40 MHz
at 2.4 GHz.

## The BCM43228's radar detection

wl 7.14.89.14 as an AP on Revèrbd's `hp-182c-d6220`, with `spect 1` and
`radar 1`, and pulses written into the virtual chip's FIFOs. With
`B43_NEXT_DFS=y` b43 does the same (`b43_nphy_radar_arm()`,
`b43_nphy_radar_poll()`); the detector's sensitivity on the real chip is not
tested, nor is this a certified detector.

- The setup is 11 PHY writes, SHM 0x0066 = 0x0030 and host flag 0x2000, the
  same at 20 and 40 MHz. Without `radar 1` wl writes none of it.
- Every 150 ms wl reads the levels of the two FIFOs (0x0ef, 0x0f0) and all
  their words (0x0f1, 0x0f2). A level is the low 10 bits, in words; above 512
  it reads nothing.
- An entry is the AC-PHY's (`b43-next/radar.h`), its units those of the
  channel's width: widths up to 34.5 us are pulses at both widths.
- A radar is 5 pulses or more at one interval, from either FIFO. wl looks at
  no other field of an entry, but for the long pulses (FCC 5), which need w3
  bit 5 or w2 15:8 of 0x17 or more. b43 matches the pulses against the
  region's radar types (`b43-next/radar.c`), which ask for more pulses.
- During the availability check wl suspends the TX FIFOs, leaves
  `B43_MACCTL_AP` out and plays no tone; the calibrations run when it is over.

## wl's calibration at `up`, as measured

The same steps as brcmsmac's `wlc_phy_cal_perical_nphy_run()` (open source,
an older wl), on `cold-2g6-20`:

| wl | step |
|---|---|
| #10686-#10695 | the original power index from `C1/C2_TXPCTL_STAT` 0x1ed/0x1ee, the original TX gain from table 7 at 0x110 (0x101a on both cores) |
| #10873 | TX power control off (0x1e7 0xe019 -> 0x0019) |
| #10873-#13659 | **the TX gain pre-calibration** (`b43_nphy_precal_txgain()`) |
| #13660-#13841 | the power index read again, the TX power control |
| #13842-... | the TX I/Q-LO calibration at the gain the pre-calibration found: table 7 at 0x110 = 0x10fa on both cores (#13877) |
| ...-#31821 | the RX I/Q calibration and the save |

**The pre-calibration** is not brcmsmac's: for rev >= 7 brcmsmac sets a
fixed index, and its `wlc_phy_cal_txgainctrl_nphy()` estimates the power
from 0x1e9 and the TX power tables, which wl does not read here. wl 7.14,
in five rounds of one tone each (table 17, 160 samples):

1. the TSSI path set up as for the idle TSSI (radio 0x175-0x17c and
   0x195-0x19c, the RSSI select), the tone, one `RSSI1`/`RSSI2` read;
2. then per core, two rounds: the baseband multiplier of table 15 at 87
   (and 95) set to that core's byte only (0x4000 for core 1, 0x0040 for
   core 2, from 0x4040), the TX gain forced through `RFCTL_TXG1`/`TXG2`
   (0x07c/0x07f, enabled by bit 12 of 0x0e7/0x0ec), the tone, ten
   `RSSI1`/`RSSI2` reads.

The forced gains are a two-step search on the PAD field (rev 7 layout: txgm
14:12, pga 11:8, pad 7:3, ipa 2:0), the same on both cores:

| capture | first round | second round | result (table 7, 0x110) |
|---|---|---|---|
| 20 MHz, ch 1, 6, 11 and the hot sweep | 0x10c2 (pad 24) | 0x10fa (pad 31) | 0x10fa |
| 40 MHz, 6l | 0x109a (pad 19) | 0x10c2 (pad 24) | 0x10c2 |

**The rule**, fitted on all twelve cold runs and the 25 + 28 cycles of the hot
sweeps (`rounds.py`-style extraction: each round's forced gain, the core whose
multiplier is on, and the mean of its ten RSSI reads, 6-bit signed):

- idle: one read per core with no tone gain forced (-23/-24 at 20 MHz,
  -24/-25 at 40 MHz);
- delta = mean TSSI at the forced gain - that core's idle TSSI;
- first round per core: pad 24. If delta >= 20, the second round tries
  pad 19, otherwise pad 31 (every case, including the 40 MHz cycles where
  core 2 measured -5.0 against an idle -24, delta 19, and went up, and -5.0
  against -25, delta 20, and went down);
- the result, written to table 7 at 0x110 for both cores before the TX
  I/Q-LO calibration, is the pad whose delta is closest to 20: 31 at 20 MHz
  (deltas 14/20 and 13/19), 24 at 40 MHz (22/16, and on 1l core 2 19/26).
  The two cores' picks agree in every capture, so what wl does when they
  differ is not observable here.

| capture | core 1: pad 24 / second | core 2: pad 24 / second | result |
|---|---|---|---|
| cold-2g6-20 | 14 / 31: 20 | 13 / 31: 19 | pad 31 (0x10fa) |
| cold-2g6l-40 | 22 / 19: 16 | 20 / 19: 14 | pad 24 (0x10c2) |
| cold-2g1l-40 | 21 / 19: 15 | 19 / 31: 26 | pad 24 (0x10c2) |

**On the BCM43228** (radio 2057 rev 9) wl 6.30.223.248 and 7.14.89.14 run the
same search in both bands, and walk on until the TSSI reaches the target:

| radio, band | steps | from | target | table 8, 0x0b/0x1b and 0x0f/0x1f |
|---|---|---|---|---|
| rev 14, 2.4 GHz | pad 6, 8, 10, 12, 15, 19, 24, 31 | 24 | 20 | 0x019e, 0x0005 |
| rev 9, 2.4 GHz | the same, gain 0x6007 | 15 | 21 | 0x007c, 0x0001 |
| rev 9, 5 GHz | pga 6 to 14, gain 0x707f | 10 | 15 | 0x0070, 0x0004 |

At the first step a delta at or over the target means down. The walk ends at
the first step on or past the target, or at the end of the steps; of the last
two, the closer one stays, the last if they tie. The mean is truncated to an
integer before the idle TSSI comes off. Each core keeps its own gain. The rule
gives every step and choice of wl in the capture, in two runs over the
channels and in one with a TSSI made up to send it up and down (Revèrbd's
`hp-182c-d6220`): 160 of 160.
