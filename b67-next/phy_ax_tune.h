/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef B67_PHY_AX_TUNE_H_
#define B67_PHY_AX_TUNE_H_

/*
 * The AX-PHY's init and channel switch, as phy_ax.c and the radio's
 * sequences (radio_20704.c) share them
 */

#include <linux/delay.h>
#include <linux/types.h>

#include "phy_ax.h"
#include "tables_phy_ax.h"

struct b67_phy_ax_chanspec;
struct b67_radio_20704_chan;
struct b67_radio_20704_chan_fields;
struct b67_wl;

/* The channel an init or a channel switch is for */
struct b67_phy_ax_tune {
	const struct b67_phy_ax_chanspec *cs;
	const struct b67_radio_20704_chan *e;
	const struct b67_radio_20704_chan_fields *cf;
	u16 freq;	/* MHz */
	bool is_5g;
	bool hi;	/* b67_phy_ax_5g_hi() */
	bool sw;	/* a channel switch: no reset went before */
	bool bw_set;	/* an init, or a switch to another bandwidth */
	unsigned int bw;	/* 0, 1 and 2: 20, 40 and 80 MHz */
	unsigned int sb;	/* The sideband: the primary 20 MHz */
	u16 up;		/* ~0 in an init: bits that only an init changes */
	u16 wide;	/* ~0 with 40 or 80 MHz, or a switch from them */
};

/* The value of a bandwidth of b67_chanspec_bw() */
static inline u16 b67_phy_ax_bw_of(unsigned int bw, u16 v20, u16 v40,
				   u16 v80)
{
	return bw == 2 ? v80 : bw ? v40 : v20;
}

/* The value of the bandwidth */
static inline u16 b67_phy_ax_bw(const struct b67_phy_ax_tune *t, u16 v20,
				u16 v40, u16 v80)
{
	return b67_phy_ax_bw_of(t->bw, v20, v40, v80);
}

/* The bits that the bandwidth changes, if it is or was over 20 MHz */
static inline u16 b67_phy_ax_bw_mask(const struct b67_phy_ax_tune *t,
				     u16 v20, u16 v40, u16 v80)
{
	return t->wide & ((v20 ^ v40) | (v20 ^ v80));
}

/* The value of the init or the channel switch of the band */
static inline u16 b67_phy_ax_sel(const struct b67_phy_ax_tune *t,
				 u16 init_5g, u16 init_2g, u16 switch_5g,
				 u16 switch_2g)
{
	if (t->sw)
		return t->is_5g ? switch_5g : switch_2g;
	return t->is_5g ? init_5g : init_2g;
}

/*
 * A pause that the captures show between two accesses, in microseconds.
 * Which of the pauses the hardware needs is unknown.
 */
static inline void b67_phy_ax_pause(unsigned int us)
{
	if (us)
		fsleep(us);
}

static inline void b67_phy_ax_gap(const struct b67_phy_ax_tune *t,
				  u16 init_5g, u16 init_2g, u16 switch_5g,
				  u16 switch_2g)
{
	b67_phy_ax_pause(b67_phy_ax_sel(t, init_5g, init_2g, switch_5g,
					switch_2g));
}

/* Every register of the list in turn, of the RF core at offset co */
static inline void
__b67_radio_ax_rewrite_list(struct b67_wl *wl, u16 co, const u16 *regs,
			    unsigned int n, const struct b67_phy_ax_gap *gaps)
{
	unsigned int i;

	for (i = 0; i < n; i++) {
		gaps = b67_phy_ax_gap_at(gaps, i);
		b67_radio_ax_rewrite(wl, regs[i] + co);
	}
}

static inline void b67_radio_ax_rewrite_list(struct b67_wl *wl, u16 co,
					     const u16 *regs, unsigned int n)
{
	__b67_radio_ax_rewrite_list(wl, co, regs, n, NULL);
}

static inline void b67_radio_ax_mod(struct b67_wl *wl, u16 reg, u16 mask,
				    u16 val)
{
	b67_radio_rmw(wl, reg, mask, val & mask);
}

int __b67_phy_ax_poll(struct b67_wl *wl, const char *space,
		      u32 (*read)(struct b67_wl *wl, u16 reg),
		      u16 reg, u32 mask, u32 val, unsigned int us);

#endif /* B67_PHY_AX_TUNE_H_ */
