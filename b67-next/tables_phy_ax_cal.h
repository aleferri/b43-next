/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef B67_TABLES_PHY_AX_CAL_H_
#define B67_TABLES_PHY_AX_CAL_H_

#include <linux/bits.h>
#include <linux/types.h>

/* Op lists of the PHY calibration. Registers are those of RF core 0. */
enum b67_phy_ax_cal_op_type {
	B67_CAL_PHY_RD,		/* for the read alone */
	B67_CAL_PHY_SAVE,	/* a read, the value kept for the OLD of reg */
	B67_CAL_PHY_OLD,
	B67_CAL_PHY_WR,
	B67_CAL_PHY_MOD,	/* mask: the bits that become val */
	B67_CAL_RADIO_SAVE,
	B67_CAL_RADIO_OLD,
	B67_CAL_RADIO_WR,
	B67_CAL_RADIO_MOD,
};

/* The chanspecs an op is for */
#define B67_CAL_5G20		BIT(0)
#define B67_CAL_5G40		BIT(1)
#define B67_CAL_5G80		BIT(2)
#define B67_CAL_2G20		BIT(3)
#define B67_CAL_2G40		BIT(4)

struct b67_phy_ax_cal_op {
	u8 type;
	u8 groups;
	u16 reg;
	u16 mask;
	u16 val;
};

enum b67_phy_ax_cal_list {
	B67_CAL_073E_ON,		/* of an RF core */
	B67_CAL_073E_OFF,		/* of an RF core */
	B67_CAL_073E_OLD,		/* of an RF core */
	B67_CAL_B2,
	B67_CAL_B2_RADIO,		/* of an RF core */
	B67_CAL_TXIQ_SAVE,
	B67_CAL_TXIQ_RADIO_SAVE,	/* of an RF core */
	B67_CAL_TXIQ_RADIO_1,		/* of an RF core */
	B67_CAL_TXIQ_RADIO_2,		/* of an RF core, pass 2 */
	B67_CAL_TXIQ_RADIO_3,		/* of an RF core */
	B67_CAL_TXIQ_SETUP,
	B67_CAL_TXIQ_CORE,		/* of an RF core */
	B67_CAL_TXIQ_GATE,
	B67_CAL_TXIQ_SET,
	B67_CAL_TXIQ_STOP,
	B67_CAL_TXIQ_CORE_OLD,		/* of an RF core */
	B67_CAL_TXIQ_OLD,
	B67_CAL_TXIQ_RADIO_OLD,		/* of an RF core */
	B67_CAL_TXIQ_END,
	B67_CAL_RXIQ_SAVE,
	B67_CAL_RXIQ_CORE_SAVE_1,	/* of an RF core */
	B67_CAL_RXIQ_CORE_SAVE_2,	/* of an RF core */
	B67_CAL_RXIQ_SETUP,
	B67_CAL_RXIQ_CORE,		/* of an RF core */
	B67_CAL_RXIQ_RADIO_SAVE,	/* of an RF core */
	B67_CAL_RXIQ_RADIO,		/* of an RF core */
	B67_CAL_RXIQ_RADIO_OLD,		/* of an RF core */
	B67_CAL_RXIQ_CORE_OLD,		/* of an RF core */
	B67_CAL_RXIQ_OLD,
	B67_CAL_RXIQ_END,
	B67_CAL_B5_START,
	B67_CAL_B5_SETUP,
	B67_CAL_B5_CORE,
	B67_CAL_B5_SAVE,		/* of an RF core */
	B67_CAL_B5_RADIO_SAVE,
	B67_CAL_B5_SET,			/* of an RF core */
	B67_CAL_B5_RADIO_OLD,
	B67_CAL_B5_OLD,			/* of an RF core */
	B67_CAL_B5_CORE_END,
	B67_CAL_B5_END,
	B67_CAL_B8,
	B67_CAL_B8_073E_ON,		/* of an RF core */
	B67_CAL_B8_073E_OFF,		/* of an RF core */
	B67_CAL_B8_END,
	B67_CAL_RF_RESET,
	B67_CAL_RF_RESET_RADIO,		/* of an RF core */
	B67_CAL_TX_OFF_RADIO,		/* of an RF core */
	B67_CAL_LISTS
};

struct b67_phy_ax_cal_ops {
	const struct b67_phy_ax_cal_op *ops;
	unsigned int n;
};

extern const struct b67_phy_ax_cal_ops b67_phy_ax_cal_lists[B67_CAL_LISTS];

#endif /* B67_TABLES_PHY_AX_CAL_H_ */
