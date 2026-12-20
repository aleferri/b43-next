# The PSM's clock

Measured with the `psmclk` probe (#148): before the microcode, the PSM runs
a loop of five instructions, then the same loop with 32 `add`s more, while
the host times both. The difference gives the time of one `add`. Module
built from 0321addb, 784.2 loaded after the probe.

| chip | board | band | core rev | ns per `add` | PSM clock |
|---|---|---|---|---|---|
| BCM43217 | ASUS RT-AC56U | 2.4 GHz | 30 | 8.333 | 120 MHz |
| BCM4352 | ASUS RT-AC56U | 5 GHz | 42 | 6.249 | 160 MHz |
| BCM4360 | ASUS RT-AC66U B1 | 2.4 / 5 GHz | 42 | 6.249 | 160 MHz |
| BCM4360 | Linksys EA6900 | 2.4 / 5 GHz | 42 | 6.249 | 160 MHz |
| BCM4360 | Netgear R6400 v1 | 5 GHz | 42 | 6.250 | 160 MHz |
| BCM4331 | Netgear R6400 v1 | 2.4 GHz | 29 | 6.250 | 160 MHz |

The RT-AC56U and RT-AC66U B1 rows are from
[our test](https://github.com/aleferri/b43-next/pull/148): two readings per
radio on the AC56U and three on the B1, the same to the nanosecond in each.
The EA6900 and R6400 rows are egc112's, on the same PR.

**One instruction per cycle.** The plain loop (`add.`, `addc`, two `mov`s
to shared memory and a `jmp`) takes five cycles at both clocks: 41.666 ns
at 120 MHz, 31.249 ns at 160 MHz. The jump and the shared memory writes
take one cycle each, like the `add`.

**The TSF clock agrees.** On corerev 42 b43-next writes `TSF_CLK_FRAC`
0x66662 after the microcode upload. As 2^26 / MHz, that is 160.0016 MHz.
During the probe the register still holds its reset value (0x0A2E8) and the
TSF does not count yet.

**Why it matters.** At 120 MHz the BCM43217's PSM has three quarters of the
cycles of the 160 MHz cores for the same air time. In #54 the BCM43217's
two-stream HT40 uploads with a short guard interval stalled because its
ucode fetched the next A-MPDU member too late. aleferri's reading on #148 is
that the clock is why the HT and AC cores don't hit that bug.
