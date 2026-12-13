// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Broadcom 802.11ax wireless driver
 * AX-PHY: op lists of the calibration
 *
 * In the order of the stock driver's. A NOP is a modify of its that no
 * capture shows to change a bit, so what it sets is not known.
 */

#include <linux/kernel.h>

#include "tables_phy_ax_cal.h"

#define B67_CAL_ALL		0x1f
#define B67_CAL_5G		(B67_CAL_5G20 | B67_CAL_5G40 | \
				 B67_CAL_5G80)
#define B67_CAL_2G		(B67_CAL_2G20 | B67_CAL_2G40)
#define B67_CAL_20		(B67_CAL_5G20 | B67_CAL_2G20)
#define B67_CAL_40		(B67_CAL_5G40 | B67_CAL_2G40)
#define B67_CAL_80		B67_CAL_5G80

#define PHY_RD(reg)		{ B67_CAL_PHY_RD, B67_CAL_ALL, reg }
#define PHY_SAVE(reg)		{ B67_CAL_PHY_SAVE, B67_CAL_ALL, reg }
#define PHY_OLD(reg)		{ B67_CAL_PHY_OLD, B67_CAL_ALL, reg }
#define PHY_WR(reg, val)	{ B67_CAL_PHY_WR, B67_CAL_ALL, reg, 0, val }
#define PHY_MOD(reg, mask, val)	{ B67_CAL_PHY_MOD, B67_CAL_ALL, reg, mask, val }
#define PHY_SET(reg, bits)	PHY_MOD(reg, bits, bits)
#define PHY_CLR(reg, bits)	PHY_MOD(reg, bits, 0)
#define PHY_NOP(reg)		PHY_MOD(reg, 0, 0)
#define PHY_MOD_ON(on, reg, mask, val)	\
	{ B67_CAL_PHY_MOD, B67_CAL_##on, reg, mask, val }
#define PHY_CLR_ON(on, reg, bits)	PHY_MOD_ON(on, reg, bits, 0)
#define RADIO_SAVE(reg)		{ B67_CAL_RADIO_SAVE, B67_CAL_ALL, reg }
#define RADIO_OLD(reg)		{ B67_CAL_RADIO_OLD, B67_CAL_ALL, reg }
#define RADIO_WR(reg, val)	{ B67_CAL_RADIO_WR, B67_CAL_ALL, reg, 0, val }
#define RADIO_MOD(reg, mask, val)	{ B67_CAL_RADIO_MOD, B67_CAL_ALL, reg, mask, val }
#define RADIO_SET(reg, bits)	RADIO_MOD(reg, bits, bits)
#define RADIO_CLR(reg, bits)	RADIO_MOD(reg, bits, 0)
#define RADIO_NOP(reg)		RADIO_MOD(reg, 0, 0)

#define RADIO_MOD_ON(on, reg, mask, val)	\
	{ B67_CAL_RADIO_MOD, B67_CAL_##on, reg, mask, val }
#define RADIO_SET_ON(on, reg, bits)	RADIO_MOD_ON(on, reg, bits, bits)
#define RADIO_CLR_ON(on, reg, bits)	RADIO_MOD_ON(on, reg, bits, 0)
#define RADIO_NOP_ON(on, reg)		RADIO_MOD_ON(on, reg, 0, 0)

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_073e_on[] = {
	PHY_SAVE(0x73e), PHY_RD(0x73e), PHY_SET(0x73e, 0x1000),
	PHY_NOP(0x73e), PHY_NOP(0x73e), PHY_SET(0x73e, 0x0080),
	PHY_SET(0x73e, 0x0400),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_073e_off[] = {
	PHY_NOP(0x73e), PHY_CLR(0x73e, 0x1000), PHY_NOP(0x73e),
	PHY_CLR(0x73e, 0x0080), PHY_CLR(0x73e, 0x0400),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_073e_old[] = {
	PHY_OLD(0x73e),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_b2[] = {
	PHY_CLR(0x725, 0x0001), PHY_CLR(0x725, 0x0200), PHY_CLR(0x725, 0x0040),
	PHY_CLR(0x925, 0x0001), PHY_CLR(0x925, 0x0200), PHY_CLR(0x925, 0x0040),
	PHY_CLR(0x601, 0x0100), PHY_CLR(0x601, 0x0400), PHY_CLR(0x601, 0x0800),
	PHY_CLR(0x801, 0x0100), PHY_CLR(0x801, 0x0400), PHY_CLR(0x801, 0x0800),
	PHY_CLR(0x173, 0x0010), PHY_CLR(0x173, 0x0020), PHY_CLR(0x173, 0x0080),
	PHY_CLR(0x173, 0x0400), PHY_CLR(0x173, 0x0200), PHY_NOP(0x173),
	PHY_SET(0x601, 0x1000), PHY_SET(0x601, 0x0080), PHY_SET(0x801, 0x1000),
	PHY_SET(0x801, 0x0080), PHY_CLR(0x173, 0x0040), PHY_NOP(0x46a),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_b2_radio[] = {
	RADIO_CLR(0x088, 0x0002), RADIO_NOP(0x1f5), RADIO_CLR(0x088, 0x0100),
	RADIO_NOP(0x1f5), RADIO_CLR(0x088, 0x0400), RADIO_NOP(0x1f5),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_txiq_save[] = {
	PHY_SAVE(0x678), PHY_NOP(0x678), PHY_SAVE(0x878), PHY_NOP(0x878),
	PHY_RD(0x140), PHY_SAVE(0x140), PHY_OLD(0x140),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_txiq_radio_save[] = {
	RADIO_SAVE(0x063), RADIO_SAVE(0x05a), RADIO_SAVE(0x060),
	RADIO_SAVE(0x061), RADIO_SAVE(0x05f), RADIO_SAVE(0x05e),
	RADIO_SAVE(0x04c), RADIO_SAVE(0x04d), RADIO_SAVE(0x043),
	RADIO_SAVE(0x1fc), RADIO_SAVE(0x02a), RADIO_SAVE(0x028),
	RADIO_SAVE(0x050), RADIO_SAVE(0x04e), RADIO_SAVE(0x052),
	RADIO_SAVE(0x051), RADIO_SAVE(0x09f), RADIO_SAVE(0x0a0),
	RADIO_SAVE(0x1fb), RADIO_SAVE(0x1f1), RADIO_SAVE(0x1f6),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_txiq_radio_1[] = {
	RADIO_NOP(0x1fb), RADIO_NOP(0x061), RADIO_NOP(0x063), RADIO_NOP(0x05a),
	RADIO_NOP(0x063), RADIO_SET(0x05a, 0x0002), RADIO_SET(0x061, 0x0008),
	RADIO_CLR(0x043, 0x0080), RADIO_SET(0x04c, 0x0400), RADIO_NOP(0x043),
	RADIO_SET(0x04d, 0x0001), RADIO_SET(0x043, 0x0002),
	RADIO_SET(0x04d, 0x0004),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_txiq_radio_2[] = {
	RADIO_NOP(0x043), RADIO_SET(0x04c, 0x0800), RADIO_NOP(0x043),
	RADIO_SET(0x04c, 0x1000), RADIO_SET(0x043, 0x0010),
	RADIO_SET(0x04c, 0x2000), RADIO_NOP(0x043), RADIO_SET(0x04d, 0x0002),
	RADIO_NOP_ON(5G, 0x1f1), RADIO_SET_ON(5G, 0x1f6, 0x1000),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_txiq_radio_3[] = {
	RADIO_SET(0x028, 0x5800), RADIO_SET(0x1fc, 0x0040),
	RADIO_SET(0x02a, 0x0004), RADIO_MOD(0x05a, 0x00b0, 0x00a0),
	RADIO_NOP(0x028), RADIO_SET(0x02a, 0x0002), RADIO_NOP(0x028),
	RADIO_SET(0x02a, 0x0008), RADIO_CLR(0x05a, 0x0004), RADIO_NOP(0x05a),
	RADIO_CLR(0x04e, 0x0001), RADIO_NOP(0x050), RADIO_CLR(0x04e, 0x0004),
	RADIO_NOP(0x050), RADIO_SET(0x060, 0x0002), RADIO_CLR(0x060, 0x0001),
	RADIO_CLR(0x051, 0x0001), RADIO_NOP(0x052), RADIO_OLD(0x05f),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_txiq_setup[] = {
	PHY_SAVE(0x40f), PHY_SAVE(0x460), PHY_SAVE(0x401), PHY_SAVE(0x16b),
	PHY_SET(0x1a5, 0x0001), PHY_SET(0x1aa, 0x4000), PHY_SET(0x072, 0x0004),
	PHY_NOP(0x40f),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_txiq_core[] = {
	PHY_SAVE(0x73e), PHY_OLD(0x73e), PHY_NOP(0x73e), PHY_NOP(0x73e),
	PHY_NOP(0x73e), PHY_NOP(0x73e), PHY_SET(0x73e, 0x1000),
	PHY_SET(0x73e, 0x0400), PHY_SAVE(0x725), PHY_SAVE(0x739),
	PHY_SAVE(0x73a), PHY_SAVE(0x721), PHY_SAVE(0x729), PHY_SAVE(0x720),
	PHY_SAVE(0x728), PHY_SAVE(0x724), PHY_SAVE(0x736), PHY_SAVE(0x723),
	PHY_SAVE(0x735), PHY_SAVE(0x737), PHY_SAVE(0x738), PHY_SAVE(0x727),
	PHY_SAVE(0x73c), PHY_SET(0x728, 0x0002), PHY_SET(0x720, 0x0002),
	PHY_SET(0x721, 0x0040), PHY_NOP(0x729), PHY_SET(0x721, 0x0080),
	PHY_NOP(0x729), PHY_SET(0x721, 0x0020), PHY_NOP(0x729),
	PHY_SET(0x721, 0x2000), PHY_NOP(0x729), PHY_SET(0x721, 0x0800),
	PHY_NOP(0x729), PHY_SET(0x721, 0x0400), PHY_NOP(0x729),
	PHY_SET(0x721, 0x4000), PHY_NOP(0x728), PHY_SET(0x721, 0x1000),
	PHY_NOP(0x729), PHY_SET(0x721, 0x0100), PHY_SET(0x729, 0x0100),
	PHY_SET(0x727, 0x0004), PHY_SET(0x73c, 0x0010), PHY_SET(0x723, 0x0001),
	PHY_NOP(0x735), PHY_SET(0x723, 0x0020), PHY_NOP(0x735),
	PHY_SET(0x723, 0x0002), PHY_SET(0x735, 0x0008),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_txiq_gate[] = {
	PHY_SAVE(0x19e), PHY_SET(0x19e, 0x0100), PHY_SET(0x19e, 0x0400),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_txiq_set[] = {
	PHY_WR(0x060, 0x0051), PHY_WR(0x061, 0x0051), PHY_WR(0x062, 0x0051),
	PHY_WR(0x063, 0x0051), PHY_WR(0x064, 0x0051), PHY_WR(0x382, 0x8706),
	PHY_SET(0x16b, 0x01e0),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_txiq_stop[] = {
	RADIO_CLR(0x088, 0x0078), RADIO_CLR(0x288, 0x0078),
	PHY_CLR(0x072, 0x0004),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_txiq_core_old[] = {
	PHY_OLD(0x73e), PHY_OLD(0x721), PHY_OLD(0x729), PHY_OLD(0x720),
	PHY_OLD(0x728), PHY_OLD(0x724), PHY_OLD(0x736), PHY_OLD(0x723),
	PHY_OLD(0x735), PHY_OLD(0x737), PHY_OLD(0x738), PHY_OLD(0x727),
	PHY_OLD(0x73c), PHY_OLD(0x725), PHY_OLD(0x739), PHY_OLD(0x73a),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_txiq_old[] = {
	PHY_OLD(0x19e), PHY_OLD(0x40f), PHY_OLD(0x460), PHY_OLD(0x16b),
	PHY_OLD(0x401),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_txiq_radio_old[] = {
	RADIO_OLD(0x063), RADIO_OLD(0x05a), RADIO_OLD(0x060), RADIO_OLD(0x061),
	RADIO_OLD(0x05f), RADIO_OLD(0x05e), RADIO_OLD(0x04c), RADIO_OLD(0x04d),
	RADIO_OLD(0x043), RADIO_OLD(0x1fc), RADIO_OLD(0x02a), RADIO_OLD(0x028),
	RADIO_OLD(0x050), RADIO_OLD(0x04e), RADIO_OLD(0x052), RADIO_OLD(0x051),
	RADIO_OLD(0x09f), RADIO_OLD(0x0a0), RADIO_OLD(0x1fb), RADIO_OLD(0x1f1),
	RADIO_OLD(0x1f6),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_txiq_end[] = {
	PHY_OLD(0x140), PHY_OLD(0x678), PHY_OLD(0x878),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_b5_start[] = {
	PHY_SET(0x7ce, 0x0080), PHY_SET(0x9ce, 0x0080), PHY_SAVE(0x5ab),
	PHY_SET(0x5ab, 0x4000), PHY_SET(0x5ab, 0x8000),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_b5_setup[] = {
	PHY_NOP(0x1a5), PHY_SAVE(0x1aa), PHY_RD(0x1a5), PHY_NOP(0x1aa),
	PHY_OLD(0x5ab), PHY_SAVE(0x401), PHY_NOP(0x401), PHY_NOP(0x401),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_b5_core[] = {
	PHY_SAVE(0x40f), PHY_NOP(0x40f), PHY_SAVE(0x394), PHY_SAVE(0x393),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_b5_save[] = {
	PHY_SAVE(0x747), PHY_SAVE(0x732), PHY_SAVE(0x733), PHY_SAVE(0x734),
	PHY_SAVE(0x722), PHY_SAVE(0x727), PHY_SAVE(0x73c),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_b5_radio_save[] = {
	PHY_SET(0x072, 0x0004),
	RADIO_SAVE(0x088), RADIO_SAVE(0x094), RADIO_SAVE(0x093),
	RADIO_SAVE(0x288), RADIO_SAVE(0x294), RADIO_SAVE(0x293),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_b5_set[] = {
	PHY_WR(0x732, 0x0000), PHY_WR(0x733, 0x0000), PHY_WR(0x747, 0x0000),
	PHY_NOP(0x734), PHY_SET(0x722, 0x0001), PHY_SET(0x722, 0x0008),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_b5_radio_old[] = {
	RADIO_OLD(0x088), RADIO_OLD(0x094), RADIO_OLD(0x093),
	RADIO_OLD(0x288), RADIO_OLD(0x294), RADIO_OLD(0x293),
	PHY_CLR(0x072, 0x0004),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_b5_old[] = {
	PHY_OLD(0x732), PHY_OLD(0x733), PHY_OLD(0x747), PHY_OLD(0x722),
	PHY_OLD(0x734), PHY_OLD(0x727), PHY_OLD(0x73c),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_b5_core_end[] = {
	PHY_OLD(0x394), PHY_OLD(0x393), PHY_NOP(0x40f),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_b5_end[] = {
	PHY_OLD(0x401), PHY_CLR(0x1a5, 0x0001), PHY_OLD(0x1aa),
	PHY_CLR(0x7ce, 0x0080), PHY_CLR(0x9ce, 0x0080), PHY_RD(0x645),
	PHY_RD(0x845), PHY_RD(0x640), PHY_RD(0x840),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_b8[] = {
	PHY_NOP(0x401), PHY_NOP(0x739), PHY_NOP(0x73a), PHY_NOP(0x73a),
	PHY_SET(0x725, 0x0001), PHY_SET(0x725, 0x0200), PHY_SET(0x725, 0x0040),
	PHY_NOP(0x939), PHY_NOP(0x93a), PHY_NOP(0x93a), PHY_SET(0x925, 0x0001),
	PHY_SET(0x925, 0x0200), PHY_SET(0x925, 0x0040),
	PHY_WR(0x73e, 0x1c00), PHY_WR(0x93e, 0x1c00),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_b8_073e_on[] = {
	PHY_RD(0x73e), PHY_RD(0x73e), PHY_NOP(0x73e), PHY_NOP(0x73e),
	PHY_NOP(0x73e), PHY_SET(0x73e, 0x0080), PHY_NOP(0x73e),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_b8_073e_off[] = {
	PHY_NOP(0x73e), PHY_NOP(0x73e), PHY_NOP(0x73e),
	PHY_CLR(0x73e, 0x0080), PHY_CLR(0x73e, 0x0400),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_b8_end[] = {
	PHY_SET(0x16b, 0x0020), PHY_SET(0x601, 0x0100), PHY_SET(0x601, 0x0400),
	PHY_SET(0x601, 0x0800), PHY_SET(0x801, 0x0100), PHY_SET(0x801, 0x0400),
	PHY_SET(0x801, 0x0800), PHY_SET(0x173, 0x0010), PHY_SET(0x173, 0x0020),
	PHY_SET(0x173, 0x0080), PHY_SET(0x173, 0x0400), PHY_SET(0x173, 0x0200),
	PHY_NOP(0x173), PHY_CLR(0x601, 0x1000), PHY_CLR(0x601, 0x0080),
	PHY_CLR(0x801, 0x1000), PHY_CLR(0x801, 0x0080), PHY_SET(0x173, 0x0040),
	PHY_NOP(0x46a),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_rf_reset[] = {
	PHY_SET(0x072, 0x0004), PHY_CLR(0x072, 0x0004), PHY_NOP(0x168),
	PHY_NOP(0x1a5), PHY_SET(0x1a5, 0x0001), PHY_SET(0x727, 0x0004),
	PHY_NOP(0x73c), PHY_CLR(0x727, 0x0004), PHY_SET(0x072, 0x0004),
	PHY_CLR(0x072, 0x0004), PHY_NOP(0x168), PHY_NOP(0x1a5), PHY_NOP(0x1a5),
	PHY_SET(0x927, 0x0004), PHY_NOP(0x93c), PHY_CLR(0x927, 0x0004),
};

/* 0x04e bits 8 and 9 read back as 0 */
static const struct b67_phy_ax_cal_op b67_phy_ax_cal_rf_reset_radio[] = {
	RADIO_NOP(0x063), RADIO_NOP(0x05a), RADIO_NOP(0x05a), RADIO_NOP(0x05a),
	RADIO_NOP(0x060), RADIO_NOP(0x05a), RADIO_NOP(0x060), RADIO_NOP(0x060),
	RADIO_NOP(0x052), RADIO_NOP(0x051), RADIO_NOP(0x052), RADIO_NOP(0x051),
	RADIO_NOP(0x050), RADIO_NOP(0x04e), RADIO_NOP(0x050),
	RADIO_SET(0x04e, 0x0300), RADIO_NOP(0x050), RADIO_WR(0x04f, 0x0000),
	RADIO_NOP(0x050), RADIO_NOP(0x04e), RADIO_NOP(0x05a), RADIO_NOP(0x05b),
	RADIO_NOP(0x05d), RADIO_NOP(0x061), RADIO_NOP(0x063), RADIO_NOP(0x061),
	RADIO_NOP(0x061), RADIO_NOP(0x061), RADIO_NOP(0x062), RADIO_NOP(0x062),
	RADIO_NOP(0x044),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_tx_off_radio[] = {
	RADIO_SAVE(0x088), RADIO_SAVE(0x002), RADIO_CLR(0x002, 0x0001),
	RADIO_NOP(0x094), RADIO_NOP(0x094), RADIO_NOP(0x093), RADIO_NOP(0x093),
	RADIO_WR(0x088, 0x0078), RADIO_OLD(0x002),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_rxiq_save[] = {
	PHY_SAVE(0x40f), PHY_NOP(0x40f),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_rxiq_core_save_1[] = {
	PHY_SAVE(0x720), PHY_SAVE(0x721), PHY_SAVE(0x722), PHY_SAVE(0x723),
	PHY_SAVE(0x724), PHY_SAVE(0x725), PHY_SAVE(0x726), PHY_SAVE(0x727),
	PHY_SAVE(0x728), PHY_SAVE(0x729), PHY_SAVE(0x732), PHY_SAVE(0x733),
	PHY_SAVE(0x730), PHY_SAVE(0x731), PHY_SAVE(0x734), PHY_SAVE(0x735),
	PHY_SAVE(0x737), PHY_SAVE(0x738), PHY_SAVE(0x736), PHY_SAVE(0x739),
	PHY_SAVE(0x73a), PHY_SAVE(0x73b), PHY_SAVE(0x73c), PHY_SAVE(0x73d),
	PHY_SAVE(0x747),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_rxiq_core_save_2[] = {
	PHY_SAVE(0x73e),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_rxiq_setup[] = {
	PHY_SAVE(0x401), PHY_SAVE(0x25a), PHY_CLR(0x25a, 0x0001),
	PHY_SET(0x401, 0x000c), PHY_CLR(0x401, 0x3000),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_rxiq_core[] = {
	PHY_NOP(0x73e), PHY_NOP(0x73e), PHY_SET(0x73e, 0x1000),
	PHY_SET(0x721, 0x0001), PHY_NOP(0x729),
	PHY_MOD_ON(5G, 0x721, 0x0018, 0x0010),
	PHY_MOD_ON(2G, 0x721, 0x0018, 0x0008),
	PHY_MOD_ON(5G, 0x729, 0x0018, 0x0010),
	PHY_MOD_ON(2G, 0x729, 0x0018, 0x0008), PHY_SET(0x721, 0x0004),
	PHY_SET(0x729, 0x0002), PHY_NOP(0x729), PHY_SET(0x721, 0x0020),
	PHY_NOP(0x729), PHY_SET(0x721, 0x0040), PHY_NOP(0x729),
	PHY_SET(0x721, 0x1000), PHY_NOP(0x729), PHY_SET(0x721, 0x2000),
	PHY_NOP(0x728), PHY_SET(0x721, 0x4000), PHY_NOP(0x729),
	PHY_MOD_ON(5G, 0x721, 0x0c00, 0x0400),
	PHY_MOD_ON(2G, 0x721, 0x0c00, 0x0800), PHY_SET(0x728, 0x0002),
	PHY_SET(0x720, 0x0002), PHY_SET(0x729, 0x0020), PHY_SET(0x729, 0x0200),
	PHY_SET(0x721, 0x0200), PHY_CLR_ON(20, 0x735, 0x0300),
	PHY_MOD_ON(40, 0x735, 0x0300, 0x0100),
	PHY_MOD_ON(80, 0x735, 0x0300, 0x0200), PHY_SET(0x723, 0x0008),
	PHY_CLR_ON(20, 0x735, 0x0c00), PHY_MOD_ON(40, 0x735, 0x0c00, 0x0400),
	PHY_MOD_ON(80, 0x735, 0x0c00, 0x0800), PHY_SET(0x723, 0x0010),
	PHY_SET(0x735, 0x0001), PHY_SET(0x723, 0x0001), PHY_SET(0x729, 0x0100),
	PHY_SET(0x721, 0x0100), PHY_NOP(0x735), PHY_SET(0x723, 0x0020),
	PHY_SAVE(0x678), PHY_NOP(0x678), PHY_SAVE(0x690), PHY_NOP(0x690),
	PHY_NOP(0x690),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_rxiq_radio_save[] = {
	RADIO_SAVE(0x04c), RADIO_SAVE(0x04d), RADIO_SAVE(0x043),
	RADIO_SAVE(0x07e), RADIO_SAVE(0x086), RADIO_SAVE(0x076),
	RADIO_SAVE(0x06c), RADIO_SAVE(0x1f6), RADIO_SAVE(0x1f1),
	RADIO_SAVE(0x02e), RADIO_SAVE(0x072), RADIO_SAVE(0x06f),
	RADIO_SAVE(0x074), RADIO_SAVE(0x06e), RADIO_SAVE(0x06a),
	RADIO_SAVE(0x09f), RADIO_SAVE(0x0a0), RADIO_SAVE(0x1fb),
	RADIO_SAVE(0x042), RADIO_SAVE(0x029), RADIO_SAVE(0x1df),
	RADIO_SAVE(0x018), RADIO_SAVE(0x01b),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_rxiq_radio[] = {
	RADIO_NOP(0x1fb), RADIO_NOP(0x042), RADIO_SET(0x04d, 0x0008),
	RADIO_NOP(0x043), RADIO_SET(0x04c, 0x0400), RADIO_NOP(0x043),
	RADIO_SET(0x04c, 0x0800), RADIO_NOP(0x043), RADIO_SET(0x04c, 0x1000),
	RADIO_SET(0x043, 0x0010), RADIO_SET(0x04c, 0x2000), RADIO_NOP(0x043),
	RADIO_SET(0x04d, 0x0001), RADIO_NOP(0x043), RADIO_SET(0x04d, 0x0002),
	RADIO_NOP(0x043), RADIO_SET(0x04d, 0x0004), RADIO_NOP(0x07e),
	RADIO_SET(0x086, 0x0001), RADIO_NOP(0x07e), RADIO_SET(0x086, 0x0002),
	RADIO_NOP(0x072), RADIO_SET(0x076, 0x1000), RADIO_NOP(0x072),
	RADIO_SET(0x076, 0x0100), RADIO_NOP(0x073), RADIO_SET(0x076, 0x0020),
	RADIO_NOP(0x1f1), RADIO_NOP(0x1f6), RADIO_SET_ON(5G, 0x1f1, 0x1000),
	RADIO_CLR_ON(2G, 0x1f1, 0x1000), RADIO_SET(0x1f6, 0x2000),
	RADIO_NOP(0x1f1), RADIO_NOP(0x1f6), RADIO_NOP(0x1f1),
	RADIO_SET(0x1f6, 0x1000), RADIO_CLR_ON(2G, 0x02e, 0x0004),
	RADIO_SET_ON(2G, 0x029, 0x0001), RADIO_CLR_ON(2G, 0x1df, 0x1000),
	RADIO_SET_ON(2G, 0x018, 0x0008), RADIO_SET(0x01b, 0x0004),
	RADIO_NOP(0x01b), RADIO_SET(0x072, 0x8000), RADIO_NOP(0x072),
	RADIO_NOP(0x06f), RADIO_NOP_ON(5G, 0x073), RADIO_NOP_ON(2G, 0x074),
	RADIO_SET(0x072, 0x2000), RADIO_NOP(0x072),
	RADIO_CLR_ON(5G, 0x06e, 0x0800), RADIO_CLR_ON(2G, 0x06a, 0x0020),
	RADIO_SET_ON(5G, 0x076, 0x2000), RADIO_SET_ON(2G, 0x076, 0x0004),
	RADIO_CLR(0x06e, 0x0020), RADIO_SET(0x076, 0x0001), RADIO_NOP(0x06e),
	RADIO_SET(0x076, 0x0002), RADIO_NOP_ON(5G, 0x06e),
	RADIO_SET_ON(5G, 0x076, 0x0010), RADIO_NOP_ON(2G, 0x06f),
	RADIO_SET_ON(2G, 0x06c, 0x0001), RADIO_NOP_ON(5G, 0x06e),
	RADIO_CLR_ON(2G, 0x06e, 0x0380), RADIO_SET(0x076, 0x0040),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_rxiq_radio_old[] = {
	RADIO_OLD(0x04c), RADIO_OLD(0x04d), RADIO_OLD(0x043), RADIO_OLD(0x07e),
	RADIO_OLD(0x086), RADIO_OLD(0x076), RADIO_OLD(0x06c), RADIO_OLD(0x1f6),
	RADIO_OLD(0x1f1), RADIO_OLD(0x02e), RADIO_OLD(0x072), RADIO_OLD(0x06f),
	RADIO_OLD(0x074), RADIO_OLD(0x06e), RADIO_OLD(0x06a), RADIO_OLD(0x09f),
	RADIO_OLD(0x0a0), RADIO_OLD(0x1fb), RADIO_OLD(0x042), RADIO_OLD(0x029),
	RADIO_OLD(0x1df), RADIO_OLD(0x018), RADIO_OLD(0x01b),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_rxiq_core_old[] = {
	PHY_OLD(0x73e), PHY_OLD(0x678), PHY_OLD(0x720), PHY_OLD(0x721),
	PHY_OLD(0x722), PHY_OLD(0x723), PHY_OLD(0x724), PHY_OLD(0x725),
	PHY_OLD(0x727), PHY_OLD(0x726), PHY_OLD(0x728), PHY_OLD(0x729),
	PHY_OLD(0x732), PHY_OLD(0x733), PHY_OLD(0x730), PHY_OLD(0x731),
	PHY_OLD(0x734), PHY_OLD(0x735), PHY_OLD(0x737), PHY_OLD(0x738),
	PHY_OLD(0x736), PHY_OLD(0x739), PHY_OLD(0x73a), PHY_OLD(0x73b),
	PHY_OLD(0x73c), PHY_OLD(0x73d), PHY_OLD(0x747),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_rxiq_old[] = {
	PHY_OLD(0x401),
};

static const struct b67_phy_ax_cal_op b67_phy_ax_cal_rxiq_end[] = {
	PHY_OLD(0x690), PHY_OLD(0x890), PHY_OLD(0x40f), PHY_OLD(0x25a),
};

#define OPS(list)	{ list, ARRAY_SIZE(list) }

const struct b67_phy_ax_cal_ops b67_phy_ax_cal_lists[B67_CAL_LISTS] = {
	[B67_CAL_073E_ON] = OPS(b67_phy_ax_cal_073e_on),
	[B67_CAL_073E_OFF] = OPS(b67_phy_ax_cal_073e_off),
	[B67_CAL_073E_OLD] = OPS(b67_phy_ax_cal_073e_old),
	[B67_CAL_B2] = OPS(b67_phy_ax_cal_b2),
	[B67_CAL_B2_RADIO] = OPS(b67_phy_ax_cal_b2_radio),
	[B67_CAL_TXIQ_SAVE] = OPS(b67_phy_ax_cal_txiq_save),
	[B67_CAL_TXIQ_RADIO_SAVE] = OPS(b67_phy_ax_cal_txiq_radio_save),
	[B67_CAL_TXIQ_RADIO_1] = OPS(b67_phy_ax_cal_txiq_radio_1),
	[B67_CAL_TXIQ_RADIO_2] = OPS(b67_phy_ax_cal_txiq_radio_2),
	[B67_CAL_TXIQ_RADIO_3] = OPS(b67_phy_ax_cal_txiq_radio_3),
	[B67_CAL_TXIQ_SETUP] = OPS(b67_phy_ax_cal_txiq_setup),
	[B67_CAL_TXIQ_CORE] = OPS(b67_phy_ax_cal_txiq_core),
	[B67_CAL_TXIQ_GATE] = OPS(b67_phy_ax_cal_txiq_gate),
	[B67_CAL_TXIQ_SET] = OPS(b67_phy_ax_cal_txiq_set),
	[B67_CAL_TXIQ_STOP] = OPS(b67_phy_ax_cal_txiq_stop),
	[B67_CAL_TXIQ_CORE_OLD] = OPS(b67_phy_ax_cal_txiq_core_old),
	[B67_CAL_TXIQ_OLD] = OPS(b67_phy_ax_cal_txiq_old),
	[B67_CAL_TXIQ_RADIO_OLD] = OPS(b67_phy_ax_cal_txiq_radio_old),
	[B67_CAL_TXIQ_END] = OPS(b67_phy_ax_cal_txiq_end),
	[B67_CAL_RXIQ_SAVE] = OPS(b67_phy_ax_cal_rxiq_save),
	[B67_CAL_RXIQ_CORE_SAVE_1] = OPS(b67_phy_ax_cal_rxiq_core_save_1),
	[B67_CAL_RXIQ_CORE_SAVE_2] = OPS(b67_phy_ax_cal_rxiq_core_save_2),
	[B67_CAL_RXIQ_SETUP] = OPS(b67_phy_ax_cal_rxiq_setup),
	[B67_CAL_RXIQ_CORE] = OPS(b67_phy_ax_cal_rxiq_core),
	[B67_CAL_RXIQ_RADIO_SAVE] = OPS(b67_phy_ax_cal_rxiq_radio_save),
	[B67_CAL_RXIQ_RADIO] = OPS(b67_phy_ax_cal_rxiq_radio),
	[B67_CAL_RXIQ_RADIO_OLD] = OPS(b67_phy_ax_cal_rxiq_radio_old),
	[B67_CAL_RXIQ_CORE_OLD] = OPS(b67_phy_ax_cal_rxiq_core_old),
	[B67_CAL_RXIQ_OLD] = OPS(b67_phy_ax_cal_rxiq_old),
	[B67_CAL_RXIQ_END] = OPS(b67_phy_ax_cal_rxiq_end),
	[B67_CAL_B5_START] = OPS(b67_phy_ax_cal_b5_start),
	[B67_CAL_B5_SETUP] = OPS(b67_phy_ax_cal_b5_setup),
	[B67_CAL_B5_CORE] = OPS(b67_phy_ax_cal_b5_core),
	[B67_CAL_B5_SAVE] = OPS(b67_phy_ax_cal_b5_save),
	[B67_CAL_B5_RADIO_SAVE] = OPS(b67_phy_ax_cal_b5_radio_save),
	[B67_CAL_B5_SET] = OPS(b67_phy_ax_cal_b5_set),
	[B67_CAL_B5_RADIO_OLD] = OPS(b67_phy_ax_cal_b5_radio_old),
	[B67_CAL_B5_OLD] = OPS(b67_phy_ax_cal_b5_old),
	[B67_CAL_B5_CORE_END] = OPS(b67_phy_ax_cal_b5_core_end),
	[B67_CAL_B5_END] = OPS(b67_phy_ax_cal_b5_end),
	[B67_CAL_B8] = OPS(b67_phy_ax_cal_b8),
	[B67_CAL_B8_073E_ON] = OPS(b67_phy_ax_cal_b8_073e_on),
	[B67_CAL_B8_073E_OFF] = OPS(b67_phy_ax_cal_b8_073e_off),
	[B67_CAL_B8_END] = OPS(b67_phy_ax_cal_b8_end),
	[B67_CAL_RF_RESET] = OPS(b67_phy_ax_cal_rf_reset),
	[B67_CAL_RF_RESET_RADIO] = OPS(b67_phy_ax_cal_rf_reset_radio),
	[B67_CAL_TX_OFF_RADIO] = OPS(b67_phy_ax_cal_tx_off_radio),
};
