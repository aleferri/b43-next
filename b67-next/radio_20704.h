/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef B67_RADIO_20704_H_
#define B67_RADIO_20704_H_

#include <linux/types.h>

struct b67_wl;

/* RC calibration engine (inference, from the sequence that uses it) */
#define B67_RADIO_AX_RCCAL_CTL			0x2ee
#define  B67_RADIO_AX_RCCAL_CTL_START		0x0001
#define B67_RADIO_AX_RCCAL_2EF			0x2ef	/* unknown */
#define B67_RADIO_AX_RCCAL_2F0			0x2f0	/* unknown */
#define B67_RADIO_AX_RCCAL_RES_2F2		0x2f2
#define B67_RADIO_AX_RCCAL_STAT			0x2f3
#define  B67_RADIO_AX_RCCAL_STAT_DONE		0x0001
#define B67_RADIO_AX_RCCAL_RES_2F4		0x2f4

/* The PLL multiplies the channel frequency by pll_mult / 75. */
#define B67_RADIO_AX_PLL_DIV			75
#define B67_RADIO_AX_PLL_INT			0x81e
#define B67_RADIO_AX_PLL_FRAC			0x81f	/* in 1 / 65536 */
#define B67_RADIO_AX_FREQ			0x845	/* channel frequency, MHz */

/*
 * The radio registers that differ between channels, by their addresses:
 * their meaning is unknown.
 */
struct b67_radio_20704_chan {
	u16 freq;		/* MHz */
	u8 pll_mult;
	u16 radio_02d;
	u16 radio_06e;
	u16 radio_1c6;
	u16 radio_1f4;
	u16 radio_81b;
	u16 radio_821;
	u16 radio_822;
	u16 radio_823;
	u16 radio_824;
	u16 radio_826;
	u16 radio_847;
	u16 radio_848;
	u16 radio_849;
	u16 radio_84a;
	u16 radio_84b;
	u16 radio_84c;
	u16 radio_84d;
	u16 radio_854;
	u16 radio_85a;
	u16 radio_9f5;
	u16 radio_9f6;
};

const struct b67_radio_20704_chan *b67_radio_20704_find(u16 freq);

void b67_radio_20704_upload_inittabs(struct b67_wl *wl, bool is_5g);

struct b67_radio_20704_mod {
	u16 mask;
	u16 set;
};

/* What differs between the passes of the RC calibration */
struct b67_radio_20704_rccal {
	struct b67_radio_20704_mod mod_2f0[2];
	struct b67_radio_20704_mod mod_2ee;
	struct b67_radio_20704_mod mod_2ef;
	/* In microseconds, for 5 and 2.4 GHz: */
	u16 start_us[2];	/* to the first poll */
	u16 poll_us[2];		/* between polls */
	u16 done_us[2];		/* after the last poll */
};

extern const struct b67_radio_20704_rccal b67_radio_20704_rccal_passes[2];

#endif /* B67_RADIO_20704_H_ */
