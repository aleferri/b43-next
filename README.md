# b43-next

The `b43` driver for Broadcom's softmac 802.11 cores, out of tree, with its
own copies of the `ssb` and `bcma` buses: one module, `b43-next.ko`, that
loads next to the kernel's `ssb`, `bcma` and `b43` and shares no structure or
symbol with them, the way Broadcom's `wl` carries its own backplane code.

It starts from Linux 6.18's b43, bcma and ssb, and carries the AC-PHY port
for the BCM4352 and BCM4360 (radio 2069) developed in b43-ac-wip: see
[`docs/ac-phy.md`](docs/ac-phy.md). It adds the LCN40-PHY of the BCM43142
(radio 2065), which upstream does not have: see below.

## Building

```sh
make                       # against the running kernel
make KVER=6.18.0-1         # or another installed one
make KSRC=/path/to/build   # or a tree prepared with modules_prepare
make BUILD=/tmp/b43        # objects there rather than in build/; BUILD= in place
make B43_NEXT_PHYS=g,ac    # only the G-PHY and the AC-PHY
```

`B43_NEXT_PHYS` lists the PHY families to build, separated by commas or
spaces: `g`, `lp`, `n`, `ht`, `lcn`, `lcn40`, `ac`. By default all of them
(see [`docs/driver-status.md`](docs/driver-status.md)). The buses
follow: `g` and `lp` are on SSB, `ht`, `lcn`, `lcn40` and `ac` on BCMA, `n`
on both, and ssb-next or bcma-next is left out when no family built is on
it. So `B43_NEXT_PHYS=ac` or `lp` builds one bus, `lcn40,n` or `ht,n` both.

The kernel must be 6.18 or later and have PCI, mac80211 and the CORDIC
library; MMC adds the SDIO host, MAC80211_LEDS with LEDS_CLASS the LEDs,
HW_RANDOM the RNG, BMIPS_GENERIC with OF the host of the BCM6362's integrated
WLAN, and BCM47XX_NVRAM, on the Broadcom routers, the board data of boards
without a SROM. `B43_NEXT_DEBUG=y` builds debugfs and the debug
messages, and `B43_NEXT_CALSTAT=y` on top of it the calibration statistics:
`echo 1 > /sys/kernel/debug/b43_next/phy0/cal/enable` starts them, then
`cal/<calibration>/<entry>` holds what each calibration sampled, evaluated,
computed and read back, its last value or a ring of the last ones, and
`cal/all` every entry in the order it was reported. `B43_NEXT_DFS=y`, on a kernel with
CFG80211_CERTIFICATION_ONUS, lets an AP on the AC-PHY run on radar
channels (tested on the RT-AC66U B1 only, not a certified detector).
`B43_NEXT_KERNEL_BUS=y` builds the driver alone, on the kernel's bcma and
ssb instead of its own copies (bcma-next, ssb-next), for the buses the
kernel has: the cores then come from the kernel's bus, the SoC's own
included. The default families of a bus the kernel lacks are left out; a
family given in `B43_NEXT_PHYS` on such a bus stops the build. What the kernel's Kconfig decided for b43, ssb and bcma is
decided in [`Kbuild`](Kbuild).

Of the 6.18 stable kernels, 6.18.33 to 6.18.38 are not supported: their
typed allocators take a mandatory GFP and lack `kzalloc_flex()`.

## Installing

```sh
make install               # the module, then the modprobe and udev files
dkms add .                 # or through DKMS: dkms.conf builds the module
```

The firmware is b43's, in `/lib/firmware/b43/`, as `b43-fwcutter` writes it.

On OpenWrt, which has no udev, the `kmod-b43-next` package
([openwrt/openwrt#26717](https://github.com/openwrt/openwrt/pull/26717))
installs the module and the firmware, and its init script hands the cards to
b43-next at boot.

## Next to the kernel's drivers

The buses are `ssb-next` and `bcma-next`, their PCI bridges
`ssb-next-pci-bridge` and `bcma-next-pci-bridge`; the module's PCI aliases
are the union of the kernel's two bridges' tables, so it is loaded for the
same devices. Which driver gets a device is decided by
`udev/b43-next-bind`, run for every Broadcom PCI device before the kernel's
bus module is loaded for it: if the module's aliases match the device, it
sets the device's `driver_override` to one of the two bridges, unbinding the
kernel's first if it holds the device already (built in, or loaded for
another one).

`modprobe.d/b43-next.conf` blacklists `b43`: b43-next takes every chip b43
takes, and both would register the same SDIO driver. The chips brcmsmac
also drives, the BCM4313 and the BCM4322x, are handed to b43-next too, and
b43-next drives them whether the kernel has brcmsmac or not
(`allhwsupport=1`).

## Layout

```
b43-next/            b43
bcma-next/           the bcma files a PCI or BCM6362 host needs, renamed
ssb-next/            the ssb files a PCI or SDIO host needs, renamed
nvram/               the SPROM from the board's NVRAM, for both buses
include/             the two buses' headers
compat/compat.h      included before every source: kernel version differences
Kbuild, Makefile     the build; dkms.conf, modprobe.d/, udev/ the installation
scripts/             rename-upstream.sh, for upstream sources and patches
test/                the test suites; test/README.md
docs/                technical notes; ac-phy.md for the AC-PHY port
```

Upstream fixes come through `scripts/rename-upstream.sh`, which translates a
patch against `drivers/bcma`, `drivers/ssb`, `drivers/net/wireless/broadcom/b43`
and their headers into this tree's names and paths.

## The LCN40-PHY

The BCM43142's (core rev 33, LCN40-PHY rev 3, radio 2065), on 2.4 GHz, from
wl's bus traffic on the HP 2230 and from b43-tools' virtual chip. Its init,
channel switch, watchdog and down follow wl's on that board op for op, and
its calibrations work (RC, temperature and TSSI senses, TX I/Q-LO, PAPD):
see [`test/phy_lcn40/README.md`](test/phy_lcn40/README.md) and the HP 2230's
part of [`test/integration/README.md`](test/integration/README.md).

| | 20 MHz | 40 MHz |
|---|---|---|
| RX | works | to be tested |
| TX | to be tested | to be tested |

- TX A-MPDUs are not built yet: b43 refuses the TX block ack sessions. RX
  ones are accepted, mac80211 reorders.
- The board's values: a SPROM of rev 9 or 10; the TX power limits are
  Linux's regulatory, not wl's locale; a warning on the SROM values b43
  does not follow (`test/phy_lcn40/README.md`).
- No Bluetooth coexistence, as on the AC cores.

## Elsewhere

- **b43-next-trace-tools**: the capture tools for the stock driver and the
  decoders the tests use.
- **b43-next-traces**: the captures and dumps, by family, chip and board.
- **b43-tools**, branch `vchip`: the virtual chip the integration suite can
  run the 802.11 core on, and the simulation the LCN40-PHY's work leans on:
  QEMU's `bcm-board` (`qemu/`), which runs `wl` on a capture's replay, and
  pmap (`pmap/`), the perturbation maps of wl's writes.

## Not yet

- The 802.11 cores built into a SoC (BCM5352/5354, BCM4716/4718,
  BCM5357/5358): their bus is the kernel's, built in. They need a host in the
  two buses that binds to the kernel's core device and leaves ChipCommon,
  PMU and GPIO to the kernel, as OpenWrt's `wl_glue` does for `wl`.
- The LCN-PHY's init as wl's (`test/phy_lcn/README.md`).
- The LCN40-PHY's TX A-MPDUs.
- The cores of `b43legacy` (revisions 2 and 4), and the ssb PCMCIA host.

## License

GPL-2.0, as the kernel sources it comes from; see [`LICENSE`](LICENSE).
