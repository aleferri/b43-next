/* SPDX-License-Identifier: GPL-2.0 */
#ifndef B67_BOARD_H_
#define B67_BOARD_H_

#include <linux/types.h>

#include "phy_ax.h"

struct b67_wl;

/* PHY table 0x0a of each RF core, 2.4 GHz: the FEM's switch states */
#define B67_FEM_CELLS			32

/* The board's data: b67/<board>.txt (b67_board_load()), else the defaults */
struct b67_board {
	u16 fem_2g[B67_PHY_AX_CORES][B67_FEM_CELLS];
};

int b67_board_load(struct b67_wl *wl);

#endif /* B67_BOARD_H_ */
