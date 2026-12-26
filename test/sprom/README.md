# bcmn_sprom_extract_r11 — offline differential test harness

A userspace harness that compiles the tree's rev 11 extractor, cut out of
`bcma-next/sprom.c` by the Makefile, against a small kernel shim, and diffs every populated field against the matching NVRAM value. It
validates the parser without bringing up the radio. The comparison is between
two independent decoders of the same raw SROM: the open-source parser, and the
Broadcom decoder that produced `nvram_dump`.

## Build and run

```
$ make                     # builds ./test
$ make check               # $TRACES/dsl3580l/wl1_*.txt (raw mode)
$ make check-d6220         # $TRACES/d6220/wl1_*.txt (raw mode)
$ make check-bcm4360usb    # synth-mode round trip on vectors/bcm4360usb.nvram
$ make check-agcombo       # synth-mode round trip on $TRACES/vd625-agcombo/wl1_nvram.txt
$ make check-rtv1907       # rev 13: $TRACES/bcm43664-rev4/askey-rtv1907/srom/*_map.bin
```

Against another vector:

```
$ ./test path/to/srom_dump.txt path/to/nvram_dump.txt
$ ./test --synth path/to/nvram.txt
```

The output is one PASS/FAIL/INFO line per field, then a summary. The exit status
is 0 if nothing failed.

| vector | result | the INFO lines |
|---|---|---|
| DSL-3580L (raw) | 77 PASS / 0 FAIL / 7 INFO | `il0mac` and `country_code` differ between SROM and NVRAM; the NVRAM has no `rpcal` keys |
| D6220 (raw) | 82 PASS / 0 FAIL / 2 INFO | the same two |
| agcombo (synth) | 83 PASS / 0 FAIL / 1 INFO | `country_code` |
| bcm4360usb (synth) | 32 PASS / 0 FAIL / 52 INFO | keys missing from the minimal NVRAM template |
| RTV1907 rev 13 maps, all ten | 122 PASS / 0 FAIL / 6 INFO | `boardrev`, `boardflags`, `boardflags2`: not in the firmware's tables; `txchain`, `rxchain`: all ones, not emitted; `ccode` |

## Rev 13

The BCA boards keep their SROM as a map file; the RTV1907's, of the BCM4365,
BCM4366 and BCM43664, are rev 13, 590 words. Their CRC does not match, as on
the BCA boards' rev 11 maps. Rev 13 keeps every rev 11 field outside the
per-chain blocks where rev 11 has it; the blocks move to words 0x100, 0x148,
0x190 and 0x200, 0x48 words each, and the 5 GHz mid and high rx gains leave
them for words 0x1e3-0x1e5 and, for chain 3, 0x61.

The other decoder is the stock firmware's own tables: `srom_layout.py`
writes `srom13_layout.txt` from the variable tables of the RTV1907's
`rtecdc.bin` 10.10.122.309, with wl.ko 7.14.164's for the names the image
has in ROM, and `decode_r13.py` decodes a map with it into the raw words and
an NVRAM dump for `./test`. The chains' bases are not in the tables: they are
the four 0x48-word areas the rev 13 globals leave free, which hold the
blocks on every map.

## Synth mode

When no `wl srdump` is available but the board's NVRAM is (for example a
`defaultsromvars_*[]` string in a vendor's `bcmsrom.c`), `--synth` synthesises a
raw SROM image from the NVRAM using the extractor's offsets and encoding. It
then runs the extractor on it and diffs.

It checks:

- **structural completeness**: every NVRAM key the parser declares is
  recoverable;
- **encoding self-consistency**: bit packs survive the round trip on
  non-saturated values;
- **per-chain stride and per-band byte assignment**: a stride error fails at
  once.

It does **not** cross-check offsets against an external source, because synth
and parse share offsets by construction. For that, see `../cross_check.md`.

The two synth vectors:

- `vectors/bcm4360usb.nvram`: BCM4360 USB defaults from asuswrt-merlin /
  landonf `bhnd_nvram_fmt`, with non-saturated `triso=9` and `aa2g=3`;
- `$TRACES/vd625-agcombo/wl1_nvram.txt`: a real BCM4360 3×3 dual-band
  dump, which exercises chain 2 and the full 2.4 GHz PA chain.

## The NVRAM path

`test_nvram` covers the other source of the same fields: a board without a
SROM, whose NVRAM says `sromrev=11` and holds the radio's variables under a
device prefix, as on the Northstar routers. It compiles
`nvram/bcm47xx_sprom.c` as it is, against the tree's `struct ssbn_sprom`,
which the Makefile cuts out of `include/ssb-next/ssbn.h`; `nvram_shim/` stands
in for the kernel and bus headers. A dump is served under the prefix `0:`, `bcm47xx_fill_sprom()` runs
on it, and every rev 11 field, and the older ones the AC-PHY reads, is
compared with the dump; a variable missing from the dump is SKIP.

```
$ make check-nvram         # the four boards' wl1_nvram.txt and bcm4360usb.nvram
$ ./test_nvram path/to/nvram.txt
```

| vector | result |
|---|---|
| DSL-3580L | 116 PASS / 0 FAIL / 7 SKIP (no `tssifloor*`, no `rpcal*`) |
| D6220, agcombo, TG789vac v2 | 123 PASS / 0 FAIL / 0 SKIP each |
| bcm4360usb | 30 PASS / 0 FAIL / 93 SKIP |

## Contributing a vector

On a router with Broadcom's `wl` tool:

```
$ wl -i wl1 srdump     > srom_<board>.txt
$ wl -i wl1 nvram_dump > nvram_<board>.txt
$ ./test srom_<board>.txt nvram_<board>.txt
```

On a router without a SROM, the radio's variables are in NVRAM under its
prefix, `0:` or `1:` (the one whose `devpathN` names its PCIe slot); strip it
and run the NVRAM path on them:

```
$ nvram show | sed -n 's/^0://p' > nvram_<board>.txt
$ ./test_nvram nvram_<board>.txt
```

The most useful boards have:

- non-zero values in the `0x190`–`0x1B0` region;
- non-saturated rxgains;
- a chip other than the BCM4352.

## Rev 8 SROMs as an nvram

`decode_r8` runs `bcmn_sprom_extract_r8()`, cut out of `bcma-next/sprom.c`
the same way (`extract_r8_gen.c`), on a rev 8-10 SROM dump and prints what it
extracts as an nvram, one `name=value` a line under the stock driver's names:
the board values of a PHY harness for a board that has a SROM and no nvram.
It reads `wl srdump`'s rows and rows of bare words after a byte offset
(`0x0b0: 0000 7800 ...`).

```
$ make decode_r8
$ ./decode_r8 $TRACES/bcm4313-rev1/compaq-cq57/srom.txt
```

The CQ57's `srom.txt` is the 220 words wl reads at the attach, from word 0x18
of the OTP on.

`decode_r9` and `decode_r10` print, from the same extractor, what their
revision adds: rev 9 the power per rate that replaced rev 8's power offsets,
which rev 10 keeps, and rev 10 `cckPwrOffset` and `swctrlmap_2g`. A rev 10
SROM's nvram is the three outputs in a row:

```
$ make decode_r8 decode_r9 decode_r10
$ S=$TRACES/bcm43142-rev1/hp-2230/srom.txt
$ { ./decode_r8 $S; ./decode_r9 $S; ./decode_r10 $S; }
```

## Files

- `extract_r11.c`: `bcmn_sprom_extract_r11()` of `bcma-next/sprom.c`, with the
  SPOFF/SPEX macros and the rxgains helper, as the Makefile cuts them out
  (`extract_r11_gen.c`), behind a function `test.c` calls.
- `extract_r8.c`, `decode_r8.c`: `bcmn_sprom_extract_r8()` the same way, and
  its output as an nvram; `decode_r9.c`, `decode_r10.c`: what rev 9 and rev 10
  add to it.
- `synth_srom.{h,c}`: the encoder counterpart, used by `--synth`, at the
  offsets of `include/ssb-next/ssbn_regs.h`.
- `kernel_shim.h`: typedefs, `cpu_to_be16`, `BUILD_BUG_ON`, `ARRAY_SIZE`.
- `ssbn_sprom.h`: the tree's `struct ssbn_sprom` (`ssbn_sprom_gen.h`) and the
  one member of `struct bcmn_bus` the extractor fills.
- `data_load.{h,c}`: text parsers for the two dump files.
- `test.c`: the table of field checks and the diff/summary driver.
- `test_nvram.c`, `nvram_backend.{h,c}`, `nvram_shim.h`, `nvram_shim/`: the
  NVRAM path's test, the dump as `bcm47xx_nvram_getenv()`, and the kernel
  shim it is compiled with.
- `vectors/`: NVRAM-only test vectors.
