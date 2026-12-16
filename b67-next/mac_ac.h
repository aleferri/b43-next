/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef B67_MAC_AC_H_
#define B67_MAC_AC_H_

#include <linux/types.h>

struct b67_wl;
struct b67_chip;
struct bcmn_device;

#define B67_AC_TX_FIFOS		18
#define B67_AC_RX_FIFOS		3

/*
 * The bus addresses of the BCM4366c0's DMA rings: each transmit FIFO's and
 * its AQM's, each receive FIFO's and its last descriptor's
 */
struct b67_ac_rings {
	u64 tx[B67_AC_TX_FIFOS];
	u64 aqm[B67_AC_TX_FIFOS];
	u64 rx[B67_AC_RX_FIFOS];
	u64 rx_last[B67_AC_RX_FIFOS];
};

int b67_ac_mac_reset(struct b67_wl *wl);
int b67_ac_mac_coreinit(struct b67_wl *wl, const struct b67_ac_rings *rings);
int b67_ac_firmware(struct b67_wl *wl, const struct b67_ac_rings *rings);
void b67_ac_mac_enable(struct b67_wl *wl);
void b67_ac_mac_stop(struct b67_wl *wl);
int b67_ac_mac_suspend(struct b67_wl *wl);
void b67_ac_mac_resume(struct b67_wl *wl);

/* ac.c */
int b67_ac_probe(struct bcmn_device *core, const struct b67_chip *chip);
void b67_ac_remove(struct bcmn_device *core);

#endif
