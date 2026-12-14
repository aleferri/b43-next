/* SPDX-License-Identifier: GPL-2.0 */
#ifndef B67_PHY_AC_H_
#define B67_PHY_AC_H_

#include <linux/types.h>

#include "phy_common.h"

/*
 * The AC-PHY of the BCM4366c0 (802.11 core rev 65): PHY type 0xb, rev 33,
 * four RF cores, radio ID 0x03eb rev 0x21. Its registers are reached through
 * the 802.11 core as the AX-PHY's are, with the same per-core stride and bit
 * 14 of a write for every core.
 */

#define B67_PHY_AC_TABLE_ID			0x00d
#define B67_PHY_AC_TABLE_OFFSET			0x00e
#define B67_PHY_AC_TABLE_DATA_LO		0x00f
#define B67_PHY_AC_TABLE_DATA_HI		0x010
#define B67_PHY_AC_TABLE_DATA_WIDE		0x011	/* 48-bit cells */
#define B67_PHY_AC_TBL_GATE			0x19e
#define  B67_PHY_AC_TBL_GATE_LOCK		0x0002
/*
 * The hardware's TX power loop of core 0, the others' at the core stride,
 * as the AX-PHY's (phy_ax.h): its estimate, and the index it starts from,
 * which a channel switch writes from the estimate
 */
#define B67_PHY_AC_TPC_EST			0x640	/* Read only */
#define  B67_PHY_AC_TPC_EST_INDEX		0x7f00
#define B67_PHY_AC_TPC_START			0x644
#define  B67_PHY_AC_TPC_START_SET		0x1000
#define  B67_PHY_AC_TPC_START_INDEX		0x007f

#define B67_PHY_AC_CORE_STRIDE			0x200
#define B67_PHY_AC_CORES			4

/*
 * The radio: a block of registers per RF core from 0x000, at the PHY's
 * stride, and one per pair of cores from 0x800, of their PLL
 */
#define B67_RADIO_AC_CORE_STRIDE		0x200
#define B67_RADIO_AC_PLLS			2

struct b67_wl;

struct b67_phy_ac {
	/* Of the polls, since the probe */
	unsigned int timeouts;
};

int b67_phy_ac_init_chanspec(struct b67_wl *wl, u16 chanspec);
int b67_phy_ac_switch_chanspec(struct b67_wl *wl, u16 chanspec);

#endif /* B67_PHY_AC_H_ */
