/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef B67_RADIO_20704_H_
#define B67_RADIO_20704_H_

#include <linux/types.h>

struct b67_phy_ax_gap;
struct b67_phy_ax_tune;
struct b67_wl;

#define B67_RADIO_AX_REV			0x000
#define B67_RADIO_AX_ID				0x001
#define B67_RADIO_AX_ID_20704			0x50e0
/* The PLL, as far as the init shows it */
#define B67_RADIO_AX_PLL_087A			0x087a
#define  B67_RADIO_AX_PLL_087A_MASK		0x003f
#define B67_RADIO_AX_PLL_087C			0x087c
#define  B67_RADIO_AX_PLL_087C_START		0x0001	/* 1 ms on: 0x00d3 */
#define B67_RADIO_AX_PLL_0882			0x0882
#define  B67_RADIO_AX_PLL_0882_MASK		0x001f
#define B67_RADIO_AX_PLL_088A			0x088a
#define  B67_RADIO_AX_PLL_088A_TUNED		0x0080	/* by A6, until power-off */

/* RC calibration engine (inference, from the sequence that uses it) */
#define B67_RADIO_AX_RCCAL_CTL			0x2ee
#define  B67_RADIO_AX_RCCAL_CTL_START		0x0001
#define B67_RADIO_AX_RCCAL_2EF			0x2ef	/* unknown */
#define B67_RADIO_AX_RCCAL_2F0			0x2f0	/* unknown */
#define B67_RADIO_AX_RCCAL_RES_2F2		0x2f2
#define B67_RADIO_AX_RCCAL_STAT			0x2f3
#define  B67_RADIO_AX_RCCAL_STAT_DONE		0x0001
#define B67_RADIO_AX_RCCAL_RES_2F4		0x2f4
/* Per core: what they do is unknown, they take the result */
#define B67_RADIO_AX_RCCAL_OUT_049		0x049
#define B67_RADIO_AX_RCCAL_OUT_04A		0x04a
#define B67_RADIO_AX_RCCAL_OUT_085		0x085

/*
 * Inference: low-pass filters of an RF core, as their field follows the
 * bandwidth, halving from 20 to 40 MHz
 */
#define B67_RADIO_AX_LPF_093			0x093
#define  B67_RADIO_AX_LPF_093_BW		0x7c00	/* 24, 12, 8 */
#define B67_RADIO_AX_LPF_094			0x094
#define  B67_RADIO_AX_LPF_094_BW		0x3c00	/* 12 (2G: 10), 6, 4 */
#define  B67_RADIO_AX_LPF_MODE			0x0018	/* Both: 0x0010 */

/* The PLL multiplies the channel frequency by pll_mult / 75. */
#define B67_RADIO_AX_PLL_DIV			75
#define B67_RADIO_AX_PLL_INT			0x81e
#define B67_RADIO_AX_PLL_FRAC			0x81f	/* in 1 / 65536 */
#define B67_RADIO_AX_FREQ			0x845	/* channel frequency, MHz */
/*
 * pll_mult is 9 or 8 times 4 at 2.4 GHz, times 2 at 5 GHz: these bits follow
 * the 9 or the 8 on every captured channel
 */
#define B67_RADIO_AX_PLL_0847			0x847
#define  B67_RADIO_AX_PLL_0847_X8_2G		0x0008
#define  B67_RADIO_AX_PLL_0847_X8_5G		0x0010
#define B67_RADIO_AX_PLL_0848			0x848
#define  B67_RADIO_AX_PLL_0848_X9		0x0029
#define B67_RADIO_AX_PLL_09F6			0x9f6
#define  B67_RADIO_AX_PLL_09F6_X9		0x2000
/*
 * A frequency, MHz, of the subband and the multiplier: 2442 or 2454 at
 * 2.4 GHz, 5070 or 5095, 5370 or 5397, 5700 or 5729 at 5 GHz, by 8 or 9
 */
#define B67_RADIO_AX_PLL_0849			0x849

/*
 * The radio registers that differ between channels and that the channel's
 * fields do not give, by their addresses: their meaning is unknown.
 */
struct b67_radio_20704_chan {
	u16 freq;		/* MHz */
	u8 pll_mult;		/* 9 or 8, times 4 or 2 (5 GHz) */
	u16 radio_81b;
	u16 radio_821;
	u16 radio_822;
	u16 radio_823;
	u16 radio_824;
	u16 radio_826;
	u16 radio_849;		/* MHz */
	u16 radio_84a;
	u16 radio_84b;
	u16 radio_84c;
	u16 radio_84d;
	u16 radio_854;
	u16 radio_85a;
};

/*
 * A channel's fields: the channel, its frequency and twelve small values,
 * as the rows of wl's tables have them. Where the fields go, as the captures
 * show them (radio register of core 0, bits):
 *
 *   field   2.4 GHz         5 GHz
 *   0       0x9f5 3:0       0x9f5 3:0
 *   1, 2    -               0x1f4 3:0
 *   3, 4    0x1f4 3:0       0x06e 15:12
 *   5, 6    0x02d 3:0       -
 *   7, 8    0x1c6 6:3       0x02d 2:0
 *   9, 10   -               0x1c6 5:3
 *   11      -               -
 *
 * The two fields of a pair are equal in every row: b67 writes the first to
 * core 0 and the second to core 1. At 5 GHz fields 7 to 10 are equal too,
 * and which pair goes to 0x02d is not known. The fields that reach no
 * register in the captures are the same in every row of their band: 15 (1,
 * 2) and 1 (9, 10) at 2.4 GHz, 3 (5, 6) at 5 GHz, 0 (11).
 */
#define B67_RADIO_20704_CF_FIELDS		12
#define B67_RADIO_20704_CF_9F5			0
#define B67_RADIO_20704_CF_1F4_5G		1
#define B67_RADIO_20704_CF_06E_5G		3
#define B67_RADIO_20704_CF_1F4_2G		3
#define B67_RADIO_20704_CF_02D_2G		5
#define B67_RADIO_20704_CF_1C6_2G		7
#define B67_RADIO_20704_CF_02D_5G		7
#define B67_RADIO_20704_CF_1C6_5G		9

struct b67_radio_20704_chan_fields {
	u16 chan;
	u16 freq;		/* MHz */
	u8 v[B67_RADIO_20704_CF_FIELDS];
};

const struct b67_radio_20704_chan_fields *
b67_radio_20704_chan_fields_find(u16 freq);

const struct b67_radio_20704_chan *b67_radio_20704_find(u16 freq);

void b67_radio_20704_upload_prefregs(struct b67_wl *wl, bool is_5g);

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

int b67_radio_20704_init(struct b67_wl *wl, const struct b67_phy_ax_tune *t);
void b67_radio_20704_channel_setup(struct b67_wl *wl,
				   const struct b67_phy_ax_tune *t);
void b67_radio_20704_00a2_cal(struct b67_wl *wl,
			      const struct b67_phy_ax_tune *t,
			      unsigned int core);
u16 b67_radio_20704_lpf_093(const struct b67_phy_ax_tune *t);
u16 b67_radio_20704_lpf_094(const struct b67_phy_ax_tune *t);
void b67_radio_20704_0002_setup(struct b67_wl *wl,
				const struct b67_phy_ax_tune *t,
				unsigned int core, u16 up);
void __b67_radio_20704_txset(struct b67_wl *wl,
			     const struct b67_phy_ax_tune *t, u16 co,
			     u16 up, const struct b67_phy_ax_gap *gaps);
void b67_radio_20704_txset(struct b67_wl *wl,
			   const struct b67_phy_ax_tune *t, u16 co);
void b67_radio_20704_txseq_begin(struct b67_wl *wl, u16 co);
void b67_radio_20704_txseq_end(struct b67_wl *wl, u16 co, unsigned int us);

#endif /* B67_RADIO_20704_H_ */
