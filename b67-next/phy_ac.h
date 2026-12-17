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

#define B67_PHY_AC_BBCFG			0x001
#define  B67_PHY_AC_BBCFG_RSTCCA		0x4000	/* Reset CCA */
#define B67_PHY_AC_BANDCTL			0x003
#define  B67_PHY_AC_BANDCTL_5GHZ		0x0100
#define B67_PHY_AC_CORECAP			0x00b
#define  B67_PHY_AC_CORECAP_CORES		0x0007	/* Number of RF cores */
#define B67_PHY_AC_TABLE_ID			0x00d
#define B67_PHY_AC_TABLE_OFFSET			0x00e
#define B67_PHY_AC_TABLE_DATA_LO		0x00f
#define B67_PHY_AC_TABLE_DATA_HI		0x010
#define B67_PHY_AC_TABLE_DATA_WIDE		0x011	/* 48-bit cells */
#define B67_PHY_AC_TPC				0x070
#define  B67_PHY_AC_TPC_ON			0xe000
#define B67_PHY_AC_CLASSCTL			0x140	/* As b43's */
#define  B67_PHY_AC_CLASSCTL_CCKEN		0x0001
#define  B67_PHY_AC_CLASSCTL_OFDMEN		0x0002
#define  B67_PHY_AC_CLASSCTL_BW20		0x0800
#define B67_PHY_AC_RXCORES			0x160
#define B67_PHY_AC_UNK_16C			0x16c
#define B67_PHY_AC_UNK_173			0x173
#define B67_PHY_AC_TBL_GATE			0x19e
#define  B67_PHY_AC_TBL_GATE_BIT0		0x0001	/* Of an RF sequence, of a switch */
#define  B67_PHY_AC_TBL_GATE_LOCK		0x0002
#define B67_PHY_AC_CCA_OFF			0x339	/* 0: off, 0x0fff: on */
#define B67_PHY_AC_RFSEQ_MODE			0x400
#define  B67_PHY_AC_RFSEQ_MODE_CORES		0x0001	/* RF core override */
#define  B67_PHY_AC_RFSEQ_MODE_TROVER		0x0002	/* Trigger override */
#define B67_PHY_AC_RFSEQ_CORES			0x401
#define  B67_PHY_AC_RFSEQ_CORES_TX		0x000f
#define B67_PHY_AC_RFSEQ_TRIGGER		0x402
#define  B67_PHY_AC_RFSEQ_RX2TX			0x0001
#define  B67_PHY_AC_RFSEQ_TX2RX			0x0002
#define  B67_PHY_AC_RFSEQ_RESET2RX		0x0020
#define B67_PHY_AC_RFSEQ_STATUS			0x403	/* The trigger's bits, until done */
#define B67_PHY_AC_RFCTL_CMD			0x408	/* As b43's B43_PHY_AC_RFCTL_CMD */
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
#define  B67_PHY_AC_TPC_START_INIT		0x0032	/* The index of an init */
#define B67_PHY_AC_TPC_TARGET			0x646
#define B67_PHY_AC_CLIP				0x6d4	/* Of core 0, as b43's */
#define  B67_PHY_AC_CLIP_OFF			0x4000

#define B67_PHY_AC_CORE_STRIDE			0x200
#define B67_PHY_AC_ALL_CORES			0x4000	/* Of a write, for every core */
#define B67_PHY_AC_CORES			4

/*
 * The radio: a block of registers per RF core from 0x000, at the PHY's
 * stride, and one per pair of cores from 0x800, of their PLL
 */
#define B67_RADIO_AC_CORE_STRIDE		0x200
#define B67_RADIO_AC_PLLS			2

/* Inference: the RC calibration's engine, as b43's of the radio 2069 */
#define B67_RADIO_AC_RCCAL_CFG0			0x87a
#define  B67_RADIO_AC_RCCAL_CFG0_EN		0x0001
#define B67_RADIO_AC_RCCAL_CFG1			0x87b
#define  B67_RADIO_AC_RCCAL_CFG1_START		0x0001
#define B67_RADIO_AC_RCCAL_CFG2			0x87c
#define B67_RADIO_AC_RCCAL_STAT			0x87d
#define  B67_RADIO_AC_RCCAL_STAT_DONE		0x0001
#define B67_RADIO_AC_RCCAL_RES			0x87e	/* And on, one a register */
#define B67_RADIO_AC_VCOCAL_STAT		0x94e
#define  B67_RADIO_AC_VCOCAL_DONE		0x0001

/*
 * The 802.11 core rev 65's register of the PHY's clock on the MAC's side,
 * where rev 129 has B67_MMIO_WEPCTL's bits (b43's B43_MMIO_PSM_PHY_HDR)
 */
#define B67_MMIO_PSM_PHY_HDR			0x492
#define  B67_PSM_PHY_HDR_CLOCK_EN		0x0002
#define  B67_PSM_PHY_HDR_FORCE_CLK		0x0004
#define  B67_PSM_PHY_HDR_UNK_8000		0x8000

/* The offset of each RF core in turn, of the PHY's registers and the radio's */
#define for_each_core(co) \
	for ((co) = 0; (co) < B67_PHY_AC_CORES * B67_PHY_AC_CORE_STRIDE; \
	     (co) += B67_PHY_AC_CORE_STRIDE)

struct b67_wl;

struct b67_phy_ac {
	/* Of the polls, since the probe */
	unsigned int timeouts;
	/* The last one programmed, 0 before the first */
	u16 chanspec;
	/* The radar detector armed once: an up keeps it so */
	bool radar;
	/*
	 * The entry of table 0x70 the TX gains were last taken from: a switch
	 * takes the nominal one of the chanspec before it, as the calibration
	 * after it
	 */
	u16 txgain_index;
	/* Each RF core's TSSI with nothing transmitted, of the last init */
	u16 idle_tssi[B67_PHY_AC_CORES];
	/* B67_PHY_AC_STATE_*: the mirror the entry points check */
	u16 status;
};

/*
 * A mirror of the hardware's state that the sequences need, as b43's AC-PHY
 * status_mask: the code that changes the state changes it (ac.c, mac_ac.c,
 * phy_ac.c), the entry points check it with B67_PHY_AC_REQUIRE(). A failed
 * check sets FAULTED, which stays until the next up, and every checked entry
 * point then returns without touching the hardware. The firmware's order:
 * the PHY's init, a switch and a calibration with the MAC suspended, the
 * temperature with it enabled or not.
 */
#define B67_PHY_AC_STATE_CLOCKED	0x0001	/* The core out of reset, the PHY clocked */
#define B67_PHY_AC_STATE_UCODE		0x0002	/* Both PSMs running, the MAC initialised */
#define B67_PHY_AC_STATE_MAC_EN		0x0004	/* MACCTL bit 0: the main PSM enabled */
#define B67_PHY_AC_STATE_TUNED		0x0008	/* The PHY programmed on ac.chanspec */
#define B67_PHY_AC_STATE_FAULTED	0x8000	/* Sticky: a precondition failed */
#define B67_PHY_AC_STATE_RUNNING	(B67_PHY_AC_STATE_UCODE | \
					 B67_PHY_AC_STATE_TUNED)

bool b67_phy_ac_require_failed(struct b67_wl *wl, u16 want, u16 forbid,
			       const char *func);

#define B67_PHY_AC_REQUIRE(wl, want, forbid) do {			\
	if (b67_phy_ac_require_failed((wl), (want), (forbid), __func__)) \
		return;							\
} while (0)

#define B67_PHY_AC_REQUIRE_RET(wl, want, forbid, ret) do {		\
	if (b67_phy_ac_require_failed((wl), (want), (forbid), __func__)) \
		return (ret);						\
} while (0)

int b67_phy_ac_init_chanspec(struct b67_wl *wl, u16 chanspec);
int b67_phy_ac_switch_chanspec(struct b67_wl *wl, u16 chanspec);

/* phy_ac.c's, for phy_ac_cal.c */
int b67_phy_ac_poll(struct b67_wl *wl, u16 reg, u16 mask, u16 val);
void b67_phy_ac_mac_check(struct b67_wl *wl);
void b67_phy_ac_reset_cca(struct b67_wl *wl);
void b67_phy_ac_rewrite(struct b67_wl *wl, u16 reg);
void b67_radio_ac_rewrite(struct b67_wl *wl, u16 reg);
void b67_phy_ac_write_list(struct b67_wl *wl, u16 co, const u16 (*list)[2],
			   unsigned int n);
void b67_phy_ac_rewrite_list(struct b67_wl *wl, u16 co, const u16 *regs,
			     unsigned int n);
void b67_radio_ac_rewrite_list(struct b67_wl *wl, u16 co, const u16 *regs,
			       unsigned int n);
void b67_phy_ac_carrier_search(struct b67_wl *wl, bool on);
int b67_phy_ac_rfseq(struct b67_wl *wl, u16 trigger);
void b67_phy_ac_override_clear(struct b67_wl *wl);
void b67_phy_ac_override_set(struct b67_wl *wl);
void b67_phy_ac_06ba_pulse(struct b67_wl *wl);

/* A TX gain: table 0x07's words of an RF core, and its multiplier */
struct b67_phy_ac_gain {
	u16 rf[3];
	u16 bbmult;
};

/* phy_ac_cal.c */
void b67_phy_ac_txgain_load(struct b67_wl *wl, unsigned int core, u16 index);
void b67_phy_ac_txgain_set(struct b67_wl *wl, unsigned int core, u16 index,
			   const struct b67_phy_ac_gain *gain);
u16 b67_phy_ac_txgain_nominal(u16 chanspec);
void b67_phy_ac_idle_tssi(struct b67_wl *wl);
void b67_phy_ac_tempsense(struct b67_wl *wl, u32 *sum);
int b67_phy_ac_calibrate(struct b67_wl *wl);

#endif /* B67_PHY_AC_H_ */
