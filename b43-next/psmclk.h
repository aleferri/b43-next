/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef B43_PSMCLK_H_
#define B43_PSMCLK_H_

struct b43_wldev;

/*
 * Measures the PSM's clock with a probe in place of the microcode, the PSM
 * stopped before and after: with psmclk=1 once per device, with psmclk=2 at
 * every call. Nonzero when the core init must stop there.
 */
int b43_psmclk_probe(struct b43_wldev *dev);

#endif /* B43_PSMCLK_H_ */
