# Provenance

What this tree adds to Linux 6.18's b43, bcma and ssb (the AC-PHY port,
the LCN40-PHY, the LP-, LCN-, N- and HT-PHY retraces, b67) is derived from
what Broadcom's drivers do on the hardware: the accesses `wl`, and `dhd` with
its firmware on the BCA boards, make to the chip, captured on real boards
and on b43-tools' simulated one, and the tables and ucode read out of the
`wl` objects. The captures and the tools that took and decode them are
public. The BCM43602 format and symbol references are listed below.

## BCM43602 (core rev 49)

The reference for the SROM is Broadcom's 43602 tree at
[afeng11/43602, ccf6c7adde7f218242dcb312d6a0f09247e2a221](https://github.com/afeng11/43602/tree/ccf6c7adde7f218242dcb312d6a0f09247e2a221/43602/src).
Paths below are relative to `43602/src`. The three files named here carry
an ISC permission notice.

- `include/bcmsrom_fmt.h` and `include/bcmsrom_tbl.h` give word offsets,
  masks and field order. Rev 12 has 512 words. Paths start at 256, 328
  and 400. Words 81–83 hold agbg0–2 and aga0–2, high byte first.
  Path words 6 and 7 hold maxp5gb0a through maxp5gb3a, low byte first.
  Word 0 holds maxp2ga and maxp5gb4a. The extractor keeps b4 separate.
  It reads the 5 GHz PA tables of 20, 40 and 80 MHz, four words for each of
  five sub-bands. Words 483-485 hold the 5gm and 5gh RX gains of each chain.
  The vendor table's per-path entries for them are commented out.
  Path words 1 to 4 hold pa2ga (`SROM12_2GB0_PA_W0` to `_W3`). Word 472
  holds pdoffsetcck (`SROM12_PDOFF_2G_CCK`). Words 473-477, 478-482 and
  488-492 hold pdoffset20in40m5g, pdoffset40in80m5g and pdoffset20in80m5g,
  a word for each 5 GHz sub-band.
- `shared/bcmsrom.c` handles `SRFL_ETHADDR` high byte first in words
  72–74. The synthetic vector (`make -C test/sprom check-r12`) checks
  this order. The [public MacBook capture](https://github.com/aleferri/b43-next-traces/tree/main/bcm43602-rev1/macbook-pro-2015#redaction)
  zeros those words, so matching the card's address remains unverified.

The driver requests `ucode49.fw`, `ac9initvals49.fw` and `ac9bsinitvals49.fw`
for core rev 49. The symbol table of `wl.ko` in FreshTomato's
[2026.5 release for the R7000](https://freshtomato.org/downloads/freshtomato-arm/2026/2026.5/)
(`freshtomato-R7000-K26ARM-2026.5-AIO-64K.zip`) lists `d11ucode49`,
`d11ac9initvals49` and `d11ac9bsinitvals49`. The sha256 of the zip file is
`2eb8d01181fc2c920c849d209de2e8bf0727b7523e3121bca45ed5a0ba27ec4a`, the value
in the `SHA256SUM` file of the release. The sha256 of `wl.ko` is
`324566bcb7b34823a590acf76b77b8c4095edc47c74308bae9d0af02e8112a3c`.
The module is the source of the names only. They establish neither
availability nor successful loading.

The MAC setup of this core takes its values from the macOS captures: the
buffer memory, the TX frame ID and the flag of the BSSID row. The code names
the capture next to them, and follows b43's own setup of core rev 42.

The tests of this core run microcode 937 as the macOS driver uploads it,
rebuilt from a bus capture with `b43trace fw-from-capture`. The published
captures leave out the contents of the upload.

All sources of this section are public and open without a login: the 43602 tree
on GitHub, the FreshTomato release and the macOS captures.

## Captures

[aleferri/b43-next-traces](https://github.com/aleferri/b43-next-traces),
one directory per chip and board (`bcmNNNN-revN/<board>/`): the board's
SROM, NVRAM or OTP, `wl revinfo`, and the captures under `traces/`. Each
set's README or log names the driver, the tool with its version and the
command lines.

| sets | what | taken with |
|---|---|---|
| `mmio-*` | `wl`'s BAR0 accesses | `wl-mmio-trap` on the routers, the kernel's mmiotrace on x86 |
| `vfio-attach` | `wl` in a QEMU guest on the card passed through | QEMU's VFIO trace events |
| `vfio-<phase>-redacted-ops` (`bcm43602-rev1/macbook-pro-2015`) | the stock macOS driver of the MacBook Pro (Early 2015) in a QEMU Recovery guest, the BCM43602 passed through; four cells of channel and width, six phases each | QEMU's VFIO trace events, decoded by `b43trace mmio2ops --format qemu-vfio` |
| `cold-*`, `hot-*`, `sta-*`, `txrx-*` | `wl` at its hardware accessors | `wl-diag`, `wl-capture-scripts` |
| `efw-*`, `bpdump` | the BCM43664's firmware and backplane | trace-tools' `efw-*` |
| `read-perturbation` | which of `wl`'s writes follow which read | b43-tools' `pmap` |
| `ucode784-rx-5g36`, `hardware-ccmp`, ... | the d11 core's registers around each frame | b43-tools' `capture/` on b43-next |

The AC-PHY port's earlier captures are in b43-ac-wip's `router-data/`, which
the source's `[capture-ref: …]` comments name.

## Tools

- [aleferri/b43-next-trace-tools](https://github.com/aleferri/b43-next-trace-tools):
  what runs on the device (`device/`: `wl-diag`, `wl-mmio-trap`,
  `mmiotrace.sh`, `wl-cc-dump`, the capture scripts; `src/efw-*` for the
  BCA firmware), and the `b43trace` package that decodes the captures
  (`mmio2ops`, `decode-wl-diag`, `decode-wl-mmio`, `ops-fold`,
  `fw-from-capture`), analyses them against the driver and extracts ucode
  and tables from the `wl` objects.
- [aleferri/b43-tools](https://github.com/aleferri/b43-tools/tree/vchip),
  branch `vchip`: QEMU's `bcm-board` (`qemu/`) and `interpreter/boardd.py`,
  which run `wl` on a capture's replay or on the virtual chip
  (`interpreter/vchipd.py`); `pmap/`, the perturbation maps; `capture/`, the
  register timelines of the real chip; the firmware assembler,
  disassembler and fwcutter.

The tests run against the three repositories: `test/README.md` says where
they are looked for (`TRACES`, `TRACE_TOOLS`, `B43_TOOLS`), and
`test/linked.sh` fetches the parts a suite reads.
