/* SPDX-License-Identifier: GPL-2.0 */
#ifndef B67_PHY_AX_H_
#define B67_PHY_AX_H_

#include <linux/bitfield.h>

#include "phy_common.h"
#include "tables_phy_ax.h"

/*
 * The AX-PHY of the 802.11ax cores (rev 128 on). It is a core of its own on
 * the backplane, but its registers are reached through the 802.11 core as
 * the AC-PHY's are. The PHY version register reads type 0xd.
 */

#define B67_PHY_AX_VERSION			0x000	/* Reads as B67_MMIO_PHY_VER */
#define B67_PHY_AX_BBCFG			0x001
#define  B67_PHY_AX_BBCFG_RSTCCA		0x4000	/* Reset CCA */
#define B67_PHY_AX_CORECAP			0x00b
#define  B67_PHY_AX_CORECAP_CORES		0x0007	/* Number of RF cores */
#define B67_PHY_AX_TABLE_ID			0x00d
#define B67_PHY_AX_TABLE_OFFSET			0x00e
#define B67_PHY_AX_TABLE_DATA_LO		0x00f
#define B67_PHY_AX_TABLE_DATA_HI		0x010
#define B67_PHY_AX_TABLE_DATA_WIDE		0x011	/* 48 and 64-bit cells */
#define B67_PHY_AX_UNK_076			0x076
#define B67_PHY_AX_CLASSCTL			0x140
#define  B67_PHY_AX_CLASSCTL_OFF		0x0003	/* Clear: no CCK, no OFDM */
#define  B67_PHY_AX_CLASSCTL_EN			0x0007	/* CCK, OFDM, WAITED */
/* The RX cores' mask (phy/chains.md 8.3.1) */
#define B67_PHY_AX_RXCORES			0x160
#define  B67_PHY_AX_RXCORES_MASK		0x0007
#define B67_PHY_AX_UNK_16C			0x16c	/* Bit 15 set after a boot */
#define B67_PHY_AX_UNK_173			0x173
#define B67_PHY_AX_TBL_GATE			0x19e
/* Bit 0 of the table gate's register: not a gate of the tables */
#define  B67_PHY_AX_TBL_GATE_BIT0		0x0001
#define  B67_PHY_AX_TBL_GATE_LOCK		0x0002
/* The TX cores' mask, inferred (phy/chains.md 4) */
#define  B67_PHY_AX_TBL_GATE_TXCORES		0x1800
#define B67_PHY_AX_CCA_OFF			0x339	/* 0: off, 0xffff: on */
/* The carrier search of an RF core: CRS_EN set in all four when on */
#define B67_PHY_AX_CRS_167C			0x167c
#define B67_PHY_AX_CRS_167D			0x167d
#define B67_PHY_AX_CRS_167E			0x167e
#define B67_PHY_AX_CRS_167F			0x167f
#define  B67_PHY_AX_CRS_EN			0x0010
/* The clip detector of an RF core */
#define B67_PHY_AX_CLIP				0x6d4
#define  B67_PHY_AX_CLIP_DIS			0x4000
#define B67_PHY_AX_RFSEQ_MODE			0x400
#define  B67_PHY_AX_RFSEQ_MODE_CORES		0x0001	/* RF core override */
#define  B67_PHY_AX_RFSEQ_MODE_TROVER		0x0002	/* Trigger override */
#define B67_PHY_AX_RFSEQ_CORES			0x401
/* The cores of the RF sequencer (phy/chains.md 4, 8.3.1) */
#define  B67_PHY_AX_RFSEQ_CORES_TX		0x000f
#define  B67_PHY_AX_RFSEQ_CORES_RX		0x00f0
#define B67_PHY_AX_RFSEQ_TRIGGER		0x402
#define B67_PHY_AX_RFSEQ_STATUS			0x403	/* 0: idle */
/* Of B67_MMIO_WEPCTL, around a CCA reset and an RF sequence */
#define B67_WEPCTL_UNK_0002			0x0002
#define B67_WEPCTL_UNK_0004			0x0004
/* Set for one PHY access during the PHY reset release; unknown */
#define B67_WEPCTL_PHY_ACCESS			0x0080
#define B67_WEPCTL_UNK_8000			0x8000
/* The hardware's TX power loop, of core 0 (mac/tx.md 11.1.4) */
#define B67_PHY_AX_TPC				0x070
#define  B67_PHY_AX_TPC_ON			0xe000
#define B67_PHY_AX_TPC_EST			0x640	/* Read only */
#define  B67_PHY_AX_TPC_EST_VALID		0x8000
#define  B67_PHY_AX_TPC_EST_INDEX		0x7f00	/* The gain's */
#define  B67_PHY_AX_TPC_EST_POWER		0x00ff	/* In 0.25 dBm */
#define B67_PHY_AX_TPC_START			0x644
#define  B67_PHY_AX_TPC_START_SET		0x1000
#define  B67_PHY_AX_TPC_START_INDEX		0x007f
#define  B67_PHY_AX_TPC_START_CHANNEL		0x1032	/* Of a channel set */
#define B67_PHY_AX_TPC_TARGET			0x646	/* In 0.25 dBm */
#define  B67_PHY_AX_TPC_TARGET_POWER		0x00ff
#define B67_PHY_AX_TPC_CORE			0x678	/* Of an RF core */
#define  B67_PHY_AX_TPC_CORE_OFF		0x0004
/*
 * The TSSI of an RF core, measured: with TSSI_395_MEAS and TSSI_393_MEAS set
 * and TSSI_394 at 0x0110 + the core, after a pulse of TSSI_TRIG_GO it is in
 * TSSI_VAL's bits 9:0
 */
#define B67_PHY_AX_TSSI_393			0x393
#define  B67_PHY_AX_TSSI_393_MEAS		0x8000
#define B67_PHY_AX_TSSI_394			0x394
#define  B67_PHY_AX_TSSI_394_CORE0		0x0110
#define B67_PHY_AX_TSSI_395			0x395
#define  B67_PHY_AX_TSSI_395_MEAS		0x0004
#define B67_PHY_AX_TSSI_TRIG			0x6b4	/* Of an RF core */
#define  B67_PHY_AX_TSSI_TRIG_GO		0x0001
#define B67_PHY_AX_TSSI_VAL			0x648	/* Of an RF core */
/* The registers an RF core's idle TSSI goes to */
#define B67_PHY_AX_IDLE_TSSI_A			0x645
#define B67_PHY_AX_IDLE_TSSI_B			0x64c
#define B67_PHY_AX_IDLE_TSSI_C			0x6b6
#define  B67_PHY_AX_IDLE_TSSI_MASK		0x03ff
/*
 * The own BSS colour, in bits 5:0; bit 14 is set from the reset on, its use is
 * not known. The reset has colour 6 (sta-mode.md 6.2 H1.1 [M]).
 */
#define B67_PHY_AX_BSS_COLOR			0x1325
#define  B67_PHY_AX_BSS_COLOR_MASK		0x003f
#define  B67_PHY_AX_BSS_COLOR_RESET		6
/*
 * The colour of the BSS of the station interface, its AP's, in the same form;
 * the reset has colour 5 (sta-mode.md 6.2 "Stock session 6b" and H1.1 [M]).
 */
#define B67_PHY_AX_STA_COLOR			0x1324
#define  B67_PHY_AX_STA_COLOR_RESET		5
/*
 * Bit 5 goes with the own colour: a calibration's B9t sets it, 0x0021 with
 * every AP (calibration.md 5.7 [M]); bit 4 instead with the colour of the
 * station interface's AP, 0x0011 after stock's join (sta-mode.md 6.2 [M]).
 * It reads 0x0001 before the B9t. What the bits do is not known [U].
 */
#define B67_PHY_AX_COLOR_CTL			0x1320
#define  B67_PHY_AX_COLOR_CTL_STA		0x0010
#define  B67_PHY_AX_COLOR_CTL_OWN		0x0020
#define  B67_PHY_AX_COLOR_CTL_BITS		0x0030
/*
 * Spatial reuse's SRG partial BSSID and BSS colour bitmaps, 64 bits each in
 * four registers, bits 0-15 in the first (sr-twt.md 2.10 [M])
 */
#define B67_PHY_AX_SRG_BSSIDS			0x1332
#define B67_PHY_AX_SRG_COLORS			0x1336
#define B67_PHY_AX_SRG_REGS			4

/*
 * Two Farrow resamplers, A and B, each RF core's: the ratio of the
 * frequency to DIV, 26 bits, 15:0 in LO, 23:16 in HI and 25:24 in CTL (the
 * captures write DIV of core 0 alone). Which is RX and which TX is not
 * known.
 */
#define B67_PHY_AX_FARROW_A_CTL			0x199
#define  B67_PHY_AX_FARROW_CTL_RATIO		0x0180
#define  B67_PHY_AX_FARROW_CTL_BASE		0x0033	/* in every capture */
#define B67_PHY_AX_FARROW_A_LO			0x19a
#define B67_PHY_AX_FARROW_A_HI			0x19b
#define B67_PHY_AX_FARROW_A_DIV			0x19c
#define B67_PHY_AX_FARROW_B_CTL			0x1a0
#define B67_PHY_AX_FARROW_B_LO			0x1a1
#define B67_PHY_AX_FARROW_B_HI			0x1a2
#define B67_PHY_AX_FARROW_B_DIV			0x1a3
/* Two deltaphases, of 27 bits: 18:3 in LO, 2:0 and 26:19 in HI */
#define B67_PHY_AX_DPHASE_A_HI			0x602
#define  B67_PHY_AX_DPHASE_HI_LOW		0x0700
#define  B67_PHY_AX_DPHASE_HI_HIGH		0x00ff
#define B67_PHY_AX_DPHASE_A_LO			0x603
#define B67_PHY_AX_DPHASE_B_HI			0x606
#define B67_PHY_AX_DPHASE_B_LO			0x607

/* In a register write: write the register of both RF cores. */
#define B67_PHY_AX_BOTH_CORES			0x4000
/* Per RF core register and radio register blocks */
#define B67_PHY_AX_CORE_STRIDE			0x200
#define B67_RADIO_AX_CORE_STRIDE		0x200
#define B67_PHY_AX_CORES			2
/* Of the RF cores in a mask, bit 0 of core 0: both */
#define B67_PHY_AX_CORE_MASK			(BIT(B67_PHY_AX_CORES) - 1)

/* Tables written by the up sequence itself */
#define B67_PHY_AX_TAB_VASIP_CTL		0x29
#define  B67_PHY_AX_VASIP_CTL_LOAD_END		0x038
#define  B67_PHY_AX_VASIP_CTL_LOAD_START	0x039
#define B67_PHY_AX_TAB_SMC			0x2f

/* An estimator of the received signal, runs over a count of samples */
#define B67_PHY_AX_IQEST_CMD			0x270
#define  B67_PHY_AX_IQEST_CMD_START		0x0001	/* Until it has ended */
#define B67_PHY_AX_IQEST_WAIT			0x271
#define  B67_PHY_AX_IQEST_WAIT_VAL		0x0020
#define B67_PHY_AX_IQEST_SAMPS			0x272
/* Of core 0, the high halfword first: I and Q powers, their product */
#define B67_PHY_AX_IQEST_II			0x6c2
#define B67_PHY_AX_IQEST_QQ			0x6c4
#define B67_PHY_AX_IQEST_IQ			0x6c0
#define B67_PHY_AX_IQ_COMP			0x6a0	/* a, then b */
#define B67_PHY_AX_IQ_COMP_MASK			0x03ff

#define B67_PHY_AX_TXCAL_CMD			0x380
#define  B67_PHY_AX_TXCAL_CMD_BUSY		0x8000	/* Set to start it */
#define  B67_PHY_AX_TXCAL_CMD_CORE		0x1000
#define B67_PHY_AX_TXCAL_CTL			0x382
#define  B67_PHY_AX_TXCAL_CTL_TONE		0x8000
/* The sample player: it plays table 0x0e */
#define B67_PHY_AX_SAMP_CTL			0x460
#define  B67_PHY_AX_SAMP_CTL_START		0x0001
#define  B67_PHY_AX_SAMP_CTL_STOP		0x0002
#define  B67_PHY_AX_SAMP_CTL_0200		0x0200
#define B67_PHY_AX_SAMP_LOOPS			0x461
#define B67_PHY_AX_SAMP_WAIT			0x462
#define B67_PHY_AX_SAMP_LAST			0x463	/* Cells, less one */
#define B67_PHY_AX_SAMP_STATUS			0x464
#define  B67_PHY_AX_SAMP_PLAYING		0x0001
#define  B67_PHY_AX_SAMP_TXCAL			0x0002	/* The TX cal's tone */

#define B67_PHY_AX_TAB_RFSEQ			0x07
#define  B67_PHY_AX_RFSEQ_TXGAIN		0x100	/* Core 0, +3, +6 */
#define  B67_PHY_AX_RFSEQ_TXGAIN_HI		0x17e	/* Core 1's: + 0x10 */
#define  B67_PHY_AX_RFSEQ_TXGAIN_HI_CORE	0x10
#define B67_PHY_AX_TAB_SAMP			0x0e
#define B67_PHY_AX_TAB_TXCAL			0x32
#define  B67_PHY_AX_TXCAL_LADDER_LO		0x000
#define  B67_PHY_AX_TXCAL_LADDER_IQ		0x020
/* Where the commands begin, and where they leave their results */
#define  B67_PHY_AX_TXCAL_START_IQ		0x040
#define  B67_PHY_AX_TXCAL_START_LO		0x043
#define  B67_PHY_AX_TXCAL_START_CORE		0x008
#define  B67_PHY_AX_TXCAL_RES_IQ		0x080
#define  B67_PHY_AX_TXCAL_RES_LO		0x083
#define  B67_PHY_AX_TXCAL_RES_CORE		0x007
/* Each of them twice, and for each RF core */
#define  B67_PHY_AX_TXCAL_IQ			0x060
#define  B67_PHY_AX_TXCAL_LO			0x062
#define  B67_PHY_AX_TXCAL_COPY			0x010
#define  B67_PHY_AX_TXCAL_CORE			0x004
#define  B67_PHY_AX_TXCAL_BBMULT		0x063
#define B67_PHY_AX_TAB_TXGAIN			0x70

/* A chanspec, with the centre channel in its low byte */
#define B67_CHANSPEC_CHAN		0x00FF
#define B67_CHANSPEC_SB			0x0700	/* Control channel, from the lowest */
#define B67_CHANSPEC_BW			0x3800
#define  B67_CHANSPEC_BW_20		2
#define  B67_CHANSPEC_BW_40		3
#define  B67_CHANSPEC_BW_80		4
#define  B67_CHANSPEC_BW_160		5
#define B67_CHANSPEC_BAND		0xC000
#define  B67_CHANSPEC_BAND_2G		0x0000
#define  B67_CHANSPEC_BAND_5G		0xC000

/* The bandwidth of @chanspec as struct b67_phy_ax's, which counts from 0 */
static inline unsigned int b67_chanspec_bw(u16 chanspec)
{
	return FIELD_GET(B67_CHANSPEC_BW, chanspec) - B67_CHANSPEC_BW_20;
}

/* The bbmult cell of an RF core in table 0x32, or its copy */
static inline u16 b67_phy_ax_txcal_bbmult(unsigned int core, bool copy)
{
	return B67_PHY_AX_TXCAL_BBMULT + core * B67_PHY_AX_TXCAL_CORE +
	       (copy ? B67_PHY_AX_TXCAL_COPY : 0);
}

static inline bool b67_chanspec_2g(u16 chanspec)
{
	return (chanspec & B67_CHANSPEC_BAND) == B67_CHANSPEC_BAND_2G;
}

static inline bool b67_chanspec_5g(u16 chanspec)
{
	return (chanspec & B67_CHANSPEC_BAND) == B67_CHANSPEC_BAND_5G;
}

/*
 * The upper 5 GHz subband, by the centre frequency: the TX gain set of a
 * channel switch (T 07:103/104/106/107, T 32:063/067/073/077) and the
 * nominal gain index the calibration ends with are those of 149-165 from
 * 5500 MHz on, those of 36-48 to 5290 MHz (phy/channels.md "Addendum
 * 2026-12-05"; calibration.md 5.3a). No centre in between is listed.
 */
static inline bool b67_phy_ax_5g_hi(u16 chanspec)
{
	/* 5500 MHz: centre channel 100 */
	return b67_chanspec_5g(chanspec) &&
	       FIELD_GET(B67_CHANSPEC_CHAN, chanspec) >= 100;
}

/* Of struct b67_phy_ax, which counts from 0, 20 MHz */
#define B67_PHY_AX_BW_UNKNOWN		0xFF

/* A read of a PHY register, and a write of what it read */
static inline void b67_phy_ax_rewrite(struct b67_wl *wl, u16 reg)
{
	b67_phy_rmw(wl, reg, 0, 0);
}

/* The same, of a radio register */
static inline void b67_radio_ax_rewrite(struct b67_wl *wl, u16 reg)
{
	b67_radio_rmw(wl, reg, 0, 0);
}

/*
 * Software mirror of the gate bits that the PHY's sequences depend on, with
 * the bit assignments of the AC-PHY's (b43-next/phy_ac.h). Each write of a
 * tracked bit updates it in the same path: b67_phy_ax_classctl_write(),
 * b67_phy_ax_carrier_regs(). B67_PHY_AX_REQUIRE_RET() checks it; a failed
 * check sets STATE_FAULTED, which every guarded function then fails on until
 * the next init. MAC_EN is read at check time from struct b67_wl's
 * mac_enabled.
 */
#define B67_PHY_AX_STATE_MAC_EN		0x0001	/* MACCTL's ENABLED */
#define B67_PHY_AX_STATE_RX_CCK		0x0002	/* CLASSCTL bit 0 */
#define B67_PHY_AX_STATE_RX_OFDM	0x0004	/* CLASSCTL bit 1 */
#define B67_PHY_AX_STATE_RX_WAITED	0x0008	/* CLASSCTL bit 2 */
#define B67_PHY_AX_STATE_RX_ANY		(B67_PHY_AX_STATE_RX_CCK  | \
					 B67_PHY_AX_STATE_RX_OFDM | \
					 B67_PHY_AX_STATE_RX_WAITED)
#define B67_PHY_AX_STATE_CLIP_C0_DIS	0x0010	/* P 0x06d4 bit 14 */
#define B67_PHY_AX_STATE_CLIP_C1_DIS	0x0020	/* P 0x08d4 bit 14 */
#define B67_PHY_AX_STATE_CLIP_ALL_DIS	(B67_PHY_AX_STATE_CLIP_C0_DIS | \
					 B67_PHY_AX_STATE_CLIP_C1_DIS)
#define B67_PHY_AX_STATE_FAULTED	0x8000
/* The carrier search off (b67_phy_ax_carrier_regs()), and on */
#define B67_PHY_AX_STATE_HELD		(B67_PHY_AX_STATE_RX_WAITED | \
					 B67_PHY_AX_STATE_CLIP_ALL_DIS)
#define B67_PHY_AX_STATE_HELD_FORBID	(B67_PHY_AX_STATE_RX_CCK | \
					 B67_PHY_AX_STATE_RX_OFDM)
#define B67_PHY_AX_STATE_RUN		(B67_PHY_AX_STATE_RX_WAITED | \
					 B67_PHY_AX_STATE_RX_OFDM)

#define b67_phy_ax_status(wl)						\
	((wl)->ax.status | ((wl)->mac_enabled ? B67_PHY_AX_STATE_MAC_EN : 0))

bool b67_phy_ax_require_failed(struct b67_wl *wl, u16 want, u16 forbid,
			       const char *func);

#define B67_PHY_AX_REQUIRE_RET(wl, want, forbid, ret) do {		\
	if (b67_phy_ax_require_failed((wl), (want), (forbid), __func__)) \
		return (ret);						\
} while (0)

/* Held, and none of the @forbid bits set either */
#define B67_PHY_AX_REQUIRE_HELD_RET(wl, forbid, ret)			\
	B67_PHY_AX_REQUIRE_RET(wl, B67_PHY_AX_STATE_HELD,		\
			       B67_PHY_AX_STATE_HELD_FORBID | (forbid), ret)

struct b67_phy_ax_cal;
struct b67_phy_ax_chanspec;
struct seq_file;

struct b67_phy_ax {
	/* The PHY's revision, and the radio's ID and revision (b67_identify()) */
	u8 phy_rev;
	u16 radio_id;
	u8 radio_rev;
	/* B67_PHY_AX_STATE_*, but MAC_EN */
	u16 status;
	/* Nesting depth of the table gate */
	unsigned int tbl_gate_depth;
	/* Of an init or a switch, for the log */
	const char *block;
	/*
	 * The bandwidth of the last init or switch, and whether registers can
	 * have values of one over 20 MHz
	 */
	unsigned int bw;
	bool wide;
	/* What the last init calibrates, and the results, one a chanspec */
	int cal_level;
	struct b67_phy_ax_cal *cal;
	/* The calibrations run, for job 4's reset at a switch with one */
	unsigned int cal_runs;
	/*
	 * The TX power setting in force: none (the tables of the last init or
	 * switch), or one below the chanspec's target, in 0.25 dBm. Stale
	 * after a change that failed: the next one writes it all.
	 */
	bool power_limited;
	bool power_stale;
	u8 power_setting;
	/*
	 * The target and the loop's start registers of both cores as the
	 * first change after the init or switch found them, for the next
	 * switch: B67_PHY_AX_TPC_TARGET of core 1 and 0, B67_PHY_AX_TPC_START
	 * of core 0 and 1
	 */
	bool power_saved;
	u16 power_regs[4];
	/* Of the last change, for the log: the target, and per core */
	u8 power_target;
	u16 power_est[B67_PHY_AX_CORES];	/* B67_PHY_AX_TPC_EST read */
	u16 power_start[B67_PHY_AX_CORES];	/* B67_PHY_AX_TPC_START written */
	/*
	 * The RF cores that transmit and those that receive, masks: what an
	 * init and each switch set up. Set while the PHY is down.
	 */
	u8 txchain;
	u8 rxchain;
	/*
	 * Since the init or switch (mac/tx.md 11.1.9 PW10): the loop's word of
	 * each core at the start of a change, under a target that it had
	 * reached, and that target (0: none); whether the index was seen
	 * moved to the least target.
	 */
	u16 power_ref[B67_PHY_AX_CORES];
	u8 power_ref_target;
	bool power_floor;
	/*
	 * The own BSS colour, for B67_PHY_AX_BSS_COLOR: the reset's from the
	 * init, then that of the BSS. That of the station interface's AP, for
	 * B67_PHY_AX_STA_COLOR, while sta_color_on. With color_off (debugfs
	 * bss_color) the resets' are written instead.
	 */
	u8 color;
	u8 sta_color;
	bool sta_color_on;
	bool color_off;
	/* Of B67_PHY_AX_COLOR_CTL, its two bits as before sta_color_on */
	u16 color_ctl;
	/*
	 * The home's loop for the way back from a scan's visits: the word of
	 * each TX core at the first visit, its chanspec and the target in
	 * force then (0: none); kept until a switch to another home or an
	 * init. Whether the loop starts from its index (debugfs loop_home,
	 * true at the probe), and how often it did: at a way back and at a
	 * change.
	 */
	u16 power_home[B67_PHY_AX_CORES];
	u16 power_home_cs;
	u8 power_home_target;
	bool power_home_on;
	unsigned int power_home_starts;
	unsigned int power_home_sets;
};

void b67_phy_ax_defaults(struct b67_phy_ax *ax);
void b67_phy_ax_switch_analog(struct b67_wl *wl, bool on);

const struct b67_phy_ax_chanspec *b67_phy_ax_find(u16 chanspec);
int b67_phy_ax_power_cck(const struct b67_wl *wl, u16 chanspec, int limit);
int b67_phy_ax_power_mcs(const struct b67_wl *wl, u16 chanspec,
			 unsigned int bw, unsigned int mcs, int limit, u8 cores);
bool b67_phy_ax_power_changes(struct b67_wl *wl, u16 chanspec, int limit);
int b67_phy_ax_power_set(struct b67_wl *wl, u16 chanspec, int limit);
/* The level of the least TX power target, in dBm (mac/tx.md 11.1.3 rule 1) */
#define B67_PHY_AX_POWER_FLOOR		10
int b67_phy_ax_power_dbm(const struct b67_wl *wl, u16 chanspec, int limit,
			 int *dbm);
int b67_phy_ax_power_target(const struct b67_wl *wl, u16 chanspec, int limit,
			    int *qdbm);
bool b67_phy_ax_power_staged(struct b67_wl *wl, u16 chanspec, int limit);
int b67_phy_ax_power_cut(struct b67_wl *wl, u16 chanspec, int limit);
bool b67_phy_ax_power_settled(struct b67_wl *wl, u16 *loop);
void b67_phy_ax_power_loop(struct b67_wl *wl, u16 *est);
void b67_phy_ax_power_home(struct b67_wl *wl, u16 chanspec);
void b67_phy_ax_power_resume(struct b67_wl *wl, u16 chanspec, bool home);
void b67_phy_ax_dump(struct b67_wl *wl, struct seq_file *s);
void b67_phy_ax_cores_regs(struct b67_wl *wl, u16 *regs);
void b67_shm_txcores(struct b67_wl *wl);
void b67_beacon_phyctl(struct b67_wl *wl, u16 phyctl, u16 subband);
u32 b67_phy_ax_ioctl_bw(u16 chanspec);
u16 b67_phy_ax_primary(u16 chanspec);
void b67_phy_ax_classctl_write(struct b67_wl *wl, u16 val);
void b67_phy_ax_carrier_regs(struct b67_wl *wl, bool on, unsigned int us5);
int b67_phy_ax_init_chanspec(struct b67_wl *wl, u16 chanspec);
int b67_phy_ax_umsched(struct b67_wl *wl, u16 chanspec, const u16 *list);
/* What a channel switch does about the calibration (calibration.md 8) */
enum b67_phy_ax_switch {
	B67_PHY_AX_SWITCH_STORE,	/* The stored results, or a calibration */
	B67_PHY_AX_SWITCH_VISIT,	/* Nothing: a visit of a scan */
	B67_PHY_AX_SWITCH_MOVE,		/* A move's results, or a calibration */
};

int b67_phy_ax_switch_chanspec(struct b67_wl *wl, u16 chanspec,
			       enum b67_phy_ax_switch how);
void b67_phy_ax_frontend(struct b67_wl *wl, bool on, u16 clear);

int b67_phy_ax_cal_start(struct b67_wl *wl);
void b67_phy_ax_cal_init(struct b67_wl *wl,
			 const struct b67_phy_ax_chanspec *cs);
void b67_phy_ax_cal_switch(struct b67_wl *wl,
			   const struct b67_phy_ax_chanspec *cs, bool bw_set);
void b67_phy_ax_cal_move(struct b67_wl *wl,
			 const struct b67_phy_ax_chanspec *cs, bool bw_set);
bool b67_phy_ax_cal_done(struct b67_wl *wl, u16 chanspec);
void b67_phy_ax_bss_color_write(struct b67_wl *wl);
void b67_phy_ax_bss_color(struct b67_wl *wl, u8 color);
void b67_phy_ax_bss_color_change(struct b67_wl *wl, u8 color);
void b67_phy_ax_sta_color(struct b67_wl *wl, int color);
void b67_phy_ax_radar_fields(struct b67_wl *wl, u16 chanspec);
bool b67_phy_ax_radar_extra(struct b67_wl *wl, u16 chanspec);

#endif /* B67_PHY_AX_H_ */
