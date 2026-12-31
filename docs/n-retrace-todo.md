# N-PHY retrace: what is left

The gate is `test/phy_n/gates.sh --min-block 8 --gap-tol 2`, against the
RT-AC56U's cold captures (BCM43217, N-PHY rev 17, radio 2057 rev 14,
external PA and LNA; wl 7.14.164.18 under DD-WRT r66477); the scores are in
[`test/phy_n/README.md`](../test/phy_n/README.md). Operation numbers here
are from `cold-2g6-20`.

## Changed, to confirm

- A-MPDU members at least 4 us apart (`b43_ampdu_tx_density()`), from
  reverbd's A/B of wl and b43-next on the virtual 43217 only (#54). To
  confirm: a two-stream client's HT40 upload on the RT-AC56U, and wl's null
  delimiters in a capture of its TX headers at other rates and lengths.

- Radio 2057 rev 13, the BCM53572's (core rev 28, N-PHY rev 17, internal PA),
  on the Tenda AP4. No capture of wl on this chip exists yet. The radio's
  init values, the channel table and the TX gain and power offset tables are
  data of the board's wl 5.100.138; the R calibration and the TSSI setup are
  those of rev 14. To confirm: a capture of wl's attach and `up` on the AP4.

## Open

- The PAPD of radio 2057 rev 13: it is switched on, but only rev 9 fills its
  table, so the PA's predistortion uses what the RAM came up with.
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
- The radio registers: b43 reaches the radio through 0x3f6/0x3fa; wl, on
  core rev 30, through 0x3d8/0x3da (`B43_MMIO_RADIO24_*`).

## wl's calibration at `up`, as measured

The same steps as brcmsmac's `wlc_phy_cal_perical_nphy_run()` (open source,
an older wl), on `cold-2g6-20`:

| wl | step |
|---|---|
| #10686-#10695 | the original power index from `C1/C2_TXPCTL_STAT` 0x1ed/0x1ee, the original TX gain from table 7 at 0x110 (0x101a on both cores) |
| #10873 | TX power control off (0x1e7 0xe019 -> 0x0019) |
| #10873-#13659 | **the TX gain pre-calibration** (`b43_nphy_precal_txgain_2057_rev14_epa()`) |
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
