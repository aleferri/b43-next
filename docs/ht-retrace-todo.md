# HT-PHY retrace: what is left

Against the R6400 v1's captures (BCM4331, wl 7.14.164.18), with
`test/phy_ht`: `gates.sh` on the cold ones, `hot.sh` on the hot ones; the
scores are in `test/phy_ht/README.md`. Operation numbers here are from
`cold-2g6-20`.

## Changed, to confirm

- The CCK detection threshold, the low byte of PHY 0x0541 on 2.4 GHz: wl
  writes 0x46 in all six cold captures, b43-next writes 0x90 on purpose
  (`B43_PHY_HT_CCK_THRESHOLD`, #221, #227), so every window of the gate has
  one operation with the wrong value. Do not set it back to wl's value. With
  0x46 the PHY receives the 1 Mbit/s beacons of neighbours down to about
  -88 dBm and misses frames of its own BSS meanwhile. On an R6400 v1, channel
  11, about 7 neighbouring BSSIDs, the register switched every 20 or 30 s
  within one connection:

  | | 0x46 (wl) | 0x90 | CCK off |
  |---|---|---|---|
  | station: broadcasts lost | 6.4 % | 2.4 % | 0.5 % |
  | AP: frames the client repeated | 11.2 % | 4.5 % | 4.0 % |
  | station on an AP at -80 dBm, all in CCK: broadcasts lost | 9.1 % | 10.4 % | not tested |
  | weakest CCK frames received | about -88 dBm | about -84 dBm | none |

  To confirm: the same comparison on a second BCM4331 board.

## The core

`test/integration/r6400.sh` runs b43's core with the HT-PHY against the
cold captures, from the probe to the BSS's start; its scores are in
[`test/integration/README.md`](../test/integration/README.md). What is
left of the PHY's, the radio's and the MAC's operations on `cold-2g6-20`,
in operations of the larger side (2026-11-13):

| ops | what | needs |
|---|---|---|
| 565 | the temperature turns: wl measures at its timer's ticks, b43 at its own, which the harness does not place | the harness |
| 88 | the BSS start: wl's core down and up, its resets and the radio's power | a decision on a core reset at the BSS start |
| 71 | the probe and the core's init: b43's attach, which the capture has not, and its first reset with G mode in the I/O control, where wl's has it after | an attach capture |

Of the MAC's operations b43's are wl's but for:

- the core resets: on `cold-2g6-20` wl's I/O control goes through a reset
  (0x07, 0x05, 0x4d, 0x43, 0x45) four times in the first 17 ms of `up`
  (#7-#219) and three in the first 9 ms of `ssid` (#20627-#20780). b43
  resets three times in the whole run, all before its PHY work: twice at
  the probe, once at the core's init, and not at the BSS's start;
- the MAC suspend: wl reads MACINTSTATUS before it writes MACCTL, b43 after;
- the RX ring's index, whose value is b43's ring's, not wl's.

## The hot cycle

After a `wl down; wl up` wl initialises the PHY again with the BSS; b43
does not, as on the AC-PHY ([`retrace-todo.md`](retrace-todo.md),
"`do_full_init` after a down"): a down and up takes the first init, a
later one is a retune's (`b43_phy_recycle()`), and the calibrations wl
runs after it are `channel_calibrate`'s. `test/phy_ht/hot.sh` scores that
later init on every hot window.

## The watchdog's CRS minimum power

`b43_phy_ht_crsmin_update()` keeps 0x280 and 0x283 by a rule inferred
from the captures; it writes wl's values on all 76 turns of the cold
windows and on 99 of the 125 of the hot ones. Open:

- on `hot-2g-20` the last three turns of ch 6, which no other count or
  threshold of the four counters gives either (wl goes down to 0x4f where
  the rule raises to 0x5b);
- at 40 MHz, in standby, 6l, 9u and 11u, where wl writes 0x45 at the
  second turn and 0x44 two later after turns with a handful of counts, and
  2l, 4l, 5l, 7u and 8u.

## 802.11n

wl's HT capabilities, from its beacon template in the cold captures:

| width | capabilities | A-MPDU | RX MCS |
|---|---|---|---|
| 20 | 0x083d: LDPC, SM power save off, greenfield, short GI 20, A-MSDU 7935 | 0x17: 64 KiB, 4 us | 0-23 |
| 40 | 0x187f: as at 20, and 20/40, short GI 40, DSSS/CCK at 40 | 0x17 | 0-23, 32 |

b43 announces the same but A-MSDU 3839, sends and receives A-MPDUs and
joins received A-MSDUs. On hardware, as AP and station, both bands, up to
MCS 15 at 40 MHz (21f17db). Open:

- A-MSDUs over 3839 bytes: wl announces 7935 and writes `MAXRXFRMLEN`
  0x0800. b43 now advertises `IEEE80211_HT_CAP_MAX_AMSDU` and sets
  `MAXRXFRMLEN` to `B43_DMA_RX_MAX_FRAME_LEN` (0x1f3d) for the HT-PHY as
  for the other HT-capable PHYs in `b43_wireless_core_init()`; the units
  of wl's 0x0800 value are not established, and the DMA maximum covers a
  7935-byte A-MSDU.
- wl sends MCS 23 with the short GI and LDPC, MCS 20 with LDPC. b43 now
  sets bit 0x40 of PHY register 0x217 in `b43_phy_ht_op_init()` (RX LDPC,
  as wl's `wlc_phy_init_htphy()` -> `wlc_phy_update_rxldpc_htphy()`) and
  carries LDPC in HT-SIG byte 3 for the HT-PHY (`b43_tx_rate_get()`), with
  `test/txhdr` MCS 8/15/16/20/23 LDPC cases.
- The mixed-mode length of the first header of an A-MPDU (Erik's
  `txh-ch11` capture, 2026-11-16, not in the traces repository yet): wl
  computes it without the short GI and with a long training field per
  stream (the first of a 1554-byte pair 114 where b43 writes 108), the
  others with it, as brcmsmac's `ampdu.c` rebuilds the rate from the PLCP.
