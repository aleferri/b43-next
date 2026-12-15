# b67's AC-PHY against the BCM4366c0's firmware

`b67-next/phy_ac.c` and `tables_phy_ac.c` compiled as they are, against the
kernel headers (as `../integration`, with `K` and `KG`), on a bus that logs
every access of the 802.11 core's window and answers each read with the
value the capture read at the same register, in order. The capture is
`$TRACES/bcm43664-rev4/askey-rtv1907/traces/efw-full`: the accesses of the
chip's own ARM, its firmware 10.10.122.309, from the boot to a scan of the
5 GHz channels at 20 MHz.

```sh
test/linked.sh TRACES bcm43664-rev4/askey-rtv1907/traces/efw-full
make -C test/b67_phy_ac check   # each segment scored
make -C test/b67_phy_ac gen     # the generated tables, again
```

A segment is the up's PHY init on channel 36, or a switch of the scan, each
from its chanspec's shared memory write to the MAC's enable after it. The
score is how many of the capture's ops the harness emits, in order
(`trace.py score`, a diff); `check` fails under 89.6% for the init and 99.9%
for a switch.

| segment | ops | score |
|---|---|---|
| init, 36 | 42607 | 89.69% |
| switches, 24 of the scan | 21324-21329 | 19 at 100%, 5 at 99.98% |
| way back to 36 | 21329 | 99.96% |

The init leaves out the up's calibration, 4348 ops. Four ops of five
switches are the second start index of the TX power loops (`phy_ac.c`, "Not
here"); the way back reads the TSF twice elsewhere, in between.

`gen.py` derives `tables_phy_ac.[ch]` from the capture, the tables and
each chanspec's row: see its header. Its accessor PCs are those of this
firmware build. `phy_ac.c` is written by hand, its phases named, and
`check` holds it to the capture.
