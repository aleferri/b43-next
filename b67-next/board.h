/* SPDX-License-Identifier: GPL-2.0 */
#ifndef B67_BOARD_H_
#define B67_BOARD_H_

#include <linux/types.h>

#include "phy_ax.h"

struct b67_wl;

/* PHY table 0x0a of each RF core, 2.4 GHz: the FEM's switch states */
#define B67_FEM_CELLS			32
/* Av 4, Vmid 80: the board b67 was traced on, on both bands */
#define B67_AVVMID_DEFAULT		0x0284
/* PHY tables 0x40 and 0x60: the estimated power by TSSI, 0.25 dBm */
#define B67_EST_CELLS			128
/* The rates of b67_board_power: MCS 0 to 11; CCK 1 to 11, OFDM 6 to 54 */
#define B67_POWER_MCS			12
#define B67_POWER_LEGACY		12
#define B67_POWER_CCK_1			0
#define B67_POWER_OFDM_6		4
#define B67_POWER_SHM_2958		46

/*
 * The TX power of the channel set at 2.4 GHz, of every 20 MHz chanspec: the
 * targets in 0.25 dBm, the rates' bytes in 0.25 dB below them
 */
struct b67_board_power {
	u16 target[B67_PHY_AX_CORES];	/* P 0x0646, 0x0846 */
	u8 mcs[B67_POWER_MCS];		/* T 0x30 and the PSM-X words */
	u8 legacy[B67_POWER_LEGACY];	/* The response words */
	u16 shm_2958[B67_POWER_SHM_2958];
};

/* The board's data: b67/<board>.txt (b67_board_load()), else the defaults */
struct b67_board {
	u16 fem_2g[B67_PHY_AX_CORES][B67_FEM_CELLS];
	u16 avvmid_2g[B67_PHY_AX_CORES];
	bool est_2g_valid;
	u32 est_2g[B67_PHY_AX_CORES][B67_EST_CELLS];
	bool power_2g_valid;
	struct b67_board_power power_2g;
};

int b67_board_load(struct b67_wl *wl);

#endif /* B67_BOARD_H_ */
