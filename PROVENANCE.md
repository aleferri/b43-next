# Provenance

What this tree adds to Linux 6.18's b43, bcma and ssb (the AC-PHY port,
the LCN40-PHY, the LP-, LCN-, N- and HT-PHY retraces, b67) is derived from
what Broadcom's drivers do on the hardware: the accesses `wl`, and `dhd` with
its firmware on the BCA boards, make to the chip, captured on real boards
and on b43-tools' simulated one, and the tables and ucode read out of the
`wl` objects. No Broadcom source code was used. The captures and the tools
that took and decode them are public.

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
