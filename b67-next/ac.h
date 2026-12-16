/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef B67_AC_H_
#define B67_AC_H_

struct b67_chip;
struct bcmn_device;

/* The probe and remove of a chip with the AC-PHY (ac.c) */
int b67_ac_probe(struct bcmn_device *core, const struct b67_chip *chip);
void b67_ac_remove(struct bcmn_device *core);

#endif /* B67_AC_H_ */
