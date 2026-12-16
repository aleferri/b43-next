/* SPDX-License-Identifier: GPL-2.0 */
#ifndef B67_PHY_AX_NVRAM_H_
#define B67_PHY_AX_NVRAM_H_

#include <linux/types.h>

#include "phy_ax.h"

struct b67_wl;

/* PHY table 0x0a of each RF core: the FEM's switch states */
#define B67_FEM_CELLS			32
/* Av 4, Vmid 80: the board b67 was traced on, on both bands */
#define B67_AVVMID_DEFAULT		0x0284
/* AvVmid_cN's pairs: 2.4 GHz, then 5 GHz from 36, 52, 100 and 149 */
#define B67_AVVMID_PAIRS		5
/* PHY tables 0x40 and 0x60: the estimated power by TSSI, 0.25 dBm */
#define B67_EST_CELLS			128
/* Of the PAs and the TX power: 2.4 GHz, or 5 GHz from 36, 52, 100, 120, 149 */
#define B67_SUBBANDS			5
/* Of the RX gains: 2.4 GHz, or 5 GHz from 36, 100 and 132 */
#define B67_RX_SUBBANDS			3
/* PHY table 0x71's cells of the PD offsets: 0 to 9, of CCK 0x10 to 0x12 */
#define B67_PDOFFSET_CELLS		0x13
/* 20, 40 and 80 MHz */
#define B67_BWS				3

/* The rates of b67_phy_ax_nvram_power: MCS 0..11; CCK 1..11, OFDM 6..54 */
#define B67_POWER_MCS			12
#define B67_POWER_LEGACY		12
#define B67_POWER_CCK_1			0
#define B67_POWER_OFDM_6		4
#define B67_POWER_SHM_2958		54

/*
 * The channel sets of a subband: at 20 and 40 MHz, at 80 MHz with the
 * control channel at an edge and inside
 */
#define B67_POWER_SETS			4

/* PHY table 0x46 of each RF core: the AGC's gain codes */
#define B67_RXGAIN_LADDER		11
/* P 0x06de to 0x06e5: four clip gains, an A and a B code each */
#define B67_RXGAIN_CLIPS		4

/*
 * The RX gain of an RF core. The initial gain of the first pass of an init,
 * then of the second and of a switch; of the ladder and P 0x06ee, those of
 * each bandwidth.
 */
struct b67_phy_ax_nvram_rxgain {
	u16 elna;			/* T 0x44 cells 0 and 1, in dB */
	u16 init[2];			/* P 0x06dd */
	u16 t07_f6[2];			/* T 0x07 cell 0xf6 + core */
	u16 t07_f9[2];			/* T 0x07 cell 0xf9 + core */
	u16 clip[B67_RXGAIN_CLIPS][2];
	u16 trloss;			/* P 0x06f9 bits 13:9 */
	u16 p06ee[B67_BWS];		/* P 0x06ee bits 3:0, the last write's */
	u32 ladder[B67_BWS][B67_RXGAIN_LADDER];
};

/*
 * The TX power of a channel set: the targets in 0.25 dBm, the rates' bytes
 * in 0.25 dB below them, of each bandwidth up to the set's
 */
struct b67_phy_ax_nvram_power {
	bool valid;
	u16 target[B67_PHY_AX_CORES];	/* P 0x0646, 0x0846 */
	u8 mcs[B67_BWS][B67_POWER_MCS];	/* T 0x30's groups, the PSM-X words */
	u8 legacy[B67_BWS][B67_POWER_LEGACY];	/* The response words */
	u16 shm_0190;			/* The beacon's */
	u16 shm_2958[B67_POWER_SHM_2958];
};

/*
 * The board's data of the core's band, from its NVRAM
 * (b67_phy_ax_nvram_load()), else the defaults. At 2.4 GHz each subband
 * array has its first alone.
 */
struct b67_phy_ax_nvram {
	u16 fem[B67_PHY_AX_CORES][B67_FEM_CELLS];
	u16 avvmid[B67_AVVMID_PAIRS][B67_PHY_AX_CORES];
	bool est_valid;
	u32 est[B67_SUBBANDS][B67_PHY_AX_CORES][B67_EST_CELLS];
	struct b67_phy_ax_nvram_power power[B67_SUBBANDS][B67_POWER_SETS];
	bool rxgain_valid;
	struct b67_phy_ax_nvram_rxgain rxgain[B67_RX_SUBBANDS][B67_PHY_AX_CORES];
	u16 rxgain_shm[B67_RX_SUBBANDS][3];	/* SHM 0x02f2, 0x02f4, 0x02f6 */
	bool pdoffset_valid;
	u32 pdoffset[B67_SUBBANDS][B67_PDOFFSET_CELLS];
};

unsigned int b67_phy_ax_nvram_subband(u16 chanspec);
unsigned int b67_phy_ax_nvram_rx_subband(u16 chanspec);
unsigned int b67_phy_ax_nvram_avvmid_pair(u16 chanspec);
const struct b67_phy_ax_nvram_power *
b67_phy_ax_nvram_power_set(const struct b67_phy_ax_nvram *b, u16 chanspec);
int b67_phy_ax_nvram_load(struct b67_wl *wl);

#endif /* B67_PHY_AX_NVRAM_H_ */
