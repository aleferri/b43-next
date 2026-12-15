// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Broadcom 802.11ax wireless driver
 * The AC-PHY of the BCM4366c0
 *
 * The init of an up and the channel switch, on 5 GHz at 20 MHz, for the
 * chanspecs of b67_phy_ac_chans[]: 36 to 64, 100 to 144, 149 to 165. They
 * follow the accesses of the chip's own firmware one by one, in its order
 * (b43-next-traces bcm43664-rev4/askey-rtv1907, traces/efw-full).
 *
 * The steps between the gen.py markers are generated from that capture by
 * test/b67_phy_ac/gen.py, which also scores them against it: s01... are
 * the init's and the switch's, w01... the switch's alone, i01... the
 * init's alone. A value is a constant where every chanspec has the same,
 * otherwise a field of the chanspec's row; where the init has its own, it
 * is b67_phy_ac_sel()'s. The mask of a read-modify-write has the bits that
 * some capture changes; a rewrite is one that changes none anywhere. Where
 * the meaning of a register or a value is not known, it stays a number.
 *
 * Not here:
 *
 * - the up's calibration, whose results are measured: the init leaves the
 *   PHY uncalibrated;
 * - what the firmware does on chipcommon and the PMU meanwhile: the capture
 *   watched the 802.11 core's window alone;
 * - where the second write of each core's TX power loop start index comes
 *   from: it is the estimate's, as the first one, where on 6 of the 25
 *   switches of the capture the firmware writes another index.
 */

#include <linux/bitfield.h>
#include <linux/delay.h>

#include "b67.h"
#include "main.h"
#include "phy_ac.h"
#include "tables_phy_ac.h"

#define B67_PHY_AC_POLL_LIMIT	1000

#define for_each_core(co) \
	for ((co) = 0; (co) < B67_PHY_AC_CORES * B67_PHY_AC_CORE_STRIDE; \
	     (co) += B67_PHY_AC_CORE_STRIDE)
#define for_each_pll(co) \
	for ((co) = 0; (co) < B67_RADIO_AC_PLLS * B67_RADIO_AC_CORE_STRIDE; \
	     (co) += B67_RADIO_AC_CORE_STRIDE)

/* The channel an init or a channel switch is for */
struct b67_phy_ac_tune {
	const struct b67_phy_ac_chan *c;
	bool sw;	/* a channel switch: no init went before */
	/* What the PLL's calibration reads, for the shared memory */
	u16 radio_94d[3];
	/* Each core's B67_PHY_AC_TPC_EST, for the loop's start */
	u16 tpc_est[B67_PHY_AC_CORES];
};

/* The value of the init, or of a switch */
#define b67_phy_ac_sel(t, at_init, at_switch) \
	((t)->sw ? (at_switch) : (at_init))

static int __b67_phy_ac_poll(struct b67_wl *wl, const char *space,
			     u16 (*read)(struct b67_wl *wl, u16 reg),
			     u16 reg, u16 mask, u16 val)
{
	unsigned int n;
	u16 v = 0;

	for (n = 0; n < B67_PHY_AC_POLL_LIMIT; n++) {
		v = read(wl, reg);
		if ((v & mask) == val)
			return 0;
		udelay(10);
	}
	dev_err(&wl->core->dev, "%s 0x%04x still 0x%04x after %u reads (until 0x%04x under 0x%04x)\n",
		space, reg, v, B67_PHY_AC_POLL_LIMIT, val, mask);
	wl->ac.timeouts++;
	return -ETIMEDOUT;
}

static int b67_phy_ac_poll(struct b67_wl *wl, u16 reg, u16 mask, u16 val)
{
	return __b67_phy_ac_poll(wl, "PHY", b67_phy_read, reg, mask, val);
}

static int b67_radio_ac_poll(struct b67_wl *wl, u16 reg, u16 mask, u16 val)
{
	return __b67_phy_ac_poll(wl, "radio", b67_radio_read, reg, mask, val);
}

/*
 * The firmware reads MACCTL before each step that needs the MAC suspended:
 * so does this, and says when it is not.
 */
static void b67_phy_ac_mac_check(struct b67_wl *wl)
{
	if (b67_read32(wl, B67_MMIO_MACCTL) & B67_MACCTL_ENABLED)
		dev_warn_once(&wl->core->dev, "AC-PHY: programmed with the MAC enabled\n");
}

/*
 * The CCA's reset, with the PHY's clock forced on from the MAC's side: as
 * b43's on the AC-PHY rev 1 and b67_phy_ax_reset_cca(), whose forced gated
 * clock of the core is outside the window the capture watched. The RF
 * sequencer's mode is read back and written with @rfseq_clear cleared.
 */
static void __b67_phy_ac_reset_cca(struct b67_wl *wl, u16 rfseq_clear)
{
	b67_maskset16(wl, B67_MMIO_PSM_PHY_HDR,
		      (u16)~(B67_PSM_PHY_HDR_UNK_8000 |
			     B67_PSM_PHY_HDR_FORCE_CLK),
		      B67_PSM_PHY_HDR_FORCE_CLK);
	b67_phy_set(wl, B67_PHY_AC_BBCFG, B67_PHY_AC_BBCFG_RSTCCA);
	b67_phy_clear(wl, B67_PHY_AC_BBCFG, B67_PHY_AC_BBCFG_RSTCCA);
	b67_write16(wl, B67_MMIO_PSM_PHY_HDR, B67_PSM_PHY_HDR_CLOCK_EN);
	b67_write16(wl, B67_MMIO_PSM_PHY_HDR,
		    B67_PSM_PHY_HDR_UNK_8000 | B67_PSM_PHY_HDR_CLOCK_EN);
	b67_phy_clear(wl, B67_PHY_AC_RFSEQ_MODE, rfseq_clear);
}

static void b67_phy_ac_reset_cca(struct b67_wl *wl)
{
	__b67_phy_ac_reset_cca(wl, 0);
}

/*
 * One RF sequence of @trigger, forced with the sequencer's overrides and bit
 * 0 of the table gate, both put back as they were: b43's
 * b43_phy_ac_force_rf_sequence() on the AC-PHY rev 1.
 */
static int b67_phy_ac_rfseq(struct b67_wl *wl, u16 trigger)
{
	u16 mode = b67_phy_read(wl, B67_PHY_AC_RFSEQ_MODE);
	u16 gate = b67_phy_read(wl, B67_PHY_AC_TBL_GATE);
	int err;

	b67_phy_set(wl, B67_PHY_AC_TBL_GATE, B67_PHY_AC_TBL_GATE_BIT0);
	b67_phy_set(wl, B67_PHY_AC_RFSEQ_MODE, B67_PHY_AC_RFSEQ_MODE_CORES |
		    B67_PHY_AC_RFSEQ_MODE_TROVER);
	b67_phy_set(wl, B67_PHY_AC_RFSEQ_TRIGGER, trigger);
	err = b67_phy_ac_poll(wl, B67_PHY_AC_RFSEQ_STATUS, trigger, 0);
	b67_phy_write(wl, B67_PHY_AC_RFSEQ_MODE, mode);
	b67_phy_write(wl, B67_PHY_AC_TBL_GATE, gate);

	return err;
}

/* The index a core's TX power loop starts from: that of its estimate */
static u16 b67_phy_ac_tpc_start(const struct b67_phy_ac_tune *t,
				unsigned int core)
{
	return B67_PHY_AC_TPC_START_SET |
	       FIELD_PREP(B67_PHY_AC_TPC_START_INDEX,
			  FIELD_GET(B67_PHY_AC_TPC_EST_INDEX, t->tpc_est[core]));
}

/* A read of a register, and a write of what it read */
static void b67_phy_ac_rewrite(struct b67_wl *wl, u16 reg)
{
	b67_phy_rmw(wl, reg, 0, 0);
}

static void b67_radio_ac_rewrite(struct b67_wl *wl, u16 reg)
{
	b67_radio_rmw(wl, reg, 0, 0);
}

/* The writes of @list in turn, each {register, value}, at offset co */
static void b67_phy_ac_write_list(struct b67_wl *wl, u16 co,
				  const u16 (*list)[2], unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		b67_phy_write(wl, list[i][0] + co, list[i][1]);
}

static void b67_radio_ac_write_list(struct b67_wl *wl, u16 co,
				    const u16 (*list)[2], unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		b67_radio_write(wl, list[i][0] + co, list[i][1]);
}

static void b67_phy_ac_rewrite_list(struct b67_wl *wl, u16 co,
				    const u16 *regs, unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		b67_phy_ac_rewrite(wl, regs[i] + co);
}

static void b67_radio_ac_rewrite_list(struct b67_wl *wl, u16 co,
				      const u16 *regs, unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		b67_radio_ac_rewrite(wl, regs[i] + co);
}

/* gen.py: begin */
/*
 * The radio's reset through the PHY's RF control, as the AX-PHY's in
 * b67_phy_ax_afe_up() and b43's in b43_radio_2069_init(): both hold the
 * command at 7 for about a millisecond, which the capture, without times,
 * cannot say of this chip.
 */
static void b67_radio_ac_reset(struct b67_wl *wl)
{
	b67_phy_ac_mac_check(wl);
	b67_write16(wl, B67_MMIO_PHY0, 0x0000);
	b67_phy_write(wl, B67_PHY_AC_ALL_CORES | 0x0728, 0x0000);
	b67_phy_write(wl, B67_PHY_AC_ALL_CORES | 0x0720, 0x03ff);
	b67_phy_write(wl, 0x0415, 0x0000);
	b67_phy_write(wl, 0x040e, 0x0000);
	b67_phy_write(wl, 0x040c, 0x2000);
	b67_phy_write(wl, B67_PHY_AC_RFCTL_CMD, 0x0000);
	b67_phy_write(wl, 0x0417, 0x0000);
	b67_phy_write(wl, 0x0416, 0x000d);
	b67_phy_write(wl, B67_PHY_AC_RFCTL_CMD, 0x0007);
	fsleep(1000);
	b67_phy_write(wl, B67_PHY_AC_RFCTL_CMD, 0x0006);
}

/* The radio's values after its reset: each RF core's, each PLL's */
static void b67_radio_ac_prefregs(struct b67_wl *wl)
{
	static const u16 core_regs[][2] = {
		{ 0x02f, 0x0008 }, { 0x04b, 0x0e00 }, { 0x04e, 0x010e },
		{ 0x059, 0x0b0b }, { 0x05e, 0x0d0f }, { 0x060, 0x010e },
		{ 0x081, 0x0200 }, { 0x08d, 0x2000 }, { 0x0b1, 0x0007 },
		{ 0x0b2, 0x381c }, { 0x0b3, 0x07c0 }, { 0x0b4, 0x000f },
		{ 0x0bb, 0x0250 }, { 0x0bd, 0x0200 }, { 0x0c0, 0x0018 },
		{ 0x0c1, 0x4008 }, { 0x0c2, 0x0044 }, { 0x0c3, 0x0008 },
		{ 0x0c5, 0x0090 }, { 0x0c8, 0x000c }, { 0x0ca, 0x0068 },
		{ 0x0cc, 0x0004 }, { 0x0f6, 0x00ff },
	};
	static const u16 pll_regs[][2] = {
		{ 0x803, 0x0033 }, { 0x804, 0x2100 }, { 0x808, 0x01c8 },
		{ 0x812, 0x0066 }, { 0x821, 0x0004 }, { 0x822, 0x0048 },
		{ 0x894, 0x0014 }, { 0x895, 0x001d }, { 0x89c, 0x0007 },
		{ 0x89e, 0x0099 }, { 0x8a1, 0x0ee6 }, { 0x8a2, 0x1dc4 },
		{ 0x8a3, 0x003b }, { 0x8a4, 0x003b }, { 0x8a7, 0xc924 },
		{ 0x8a9, 0xc924 }, { 0x8ab, 0xc924 }, { 0x8ad, 0xc924 },
		{ 0x8ae, 0x0080 }, { 0x8f8, 0x00ff }, { 0x987, 0x000f },
	};
	u16 co;

	for_each_core(co)
		b67_radio_ac_write_list(wl, co, core_regs,
					ARRAY_SIZE(core_regs));
	for_each_pll(co)
		b67_radio_ac_write_list(wl, co, pll_regs, ARRAY_SIZE(pll_regs));
}

/*
 * Inference: the calibration of each RF core's PMU LDOs (wl's minipmu
 * calibration of the radios of its family): started on every core, polled
 * on core 0 and read once on the others.
 */
static void b67_radio_ac_minipmu_cal(struct b67_wl *wl)
{
	unsigned int core;
	u16 co;

	for_each_core(co)
		b67_radio_set(wl, 0x08b + co, 0x00fc);
	for_each_core(co) {
		b67_radio_set(wl, 0x084 + co, 0x0080);
		b67_radio_set(wl, 0x084 + co, 0x0008);
	}
	/* Each core's enable and a PLL's: core 0's the first, the others the second */
	for (core = 0; core < B67_PHY_AC_CORES; core++) {
		co = core * B67_RADIO_AC_CORE_STRIDE;
		b67_radio_set(wl, 0x081 + co, 0x0001);
		b67_radio_set(wl, 0x873 + (core ? B67_RADIO_AC_CORE_STRIDE : 0),
			      0x0001);
	}
	for_each_core(co) {
		b67_radio_set(wl, 0x084 + co, 0x0010);
		b67_radio_set(wl, 0x084 + co, 0x0004);
		b67_radio_set(wl, 0x084 + co, 0x0002);
		b67_radio_set(wl, 0x088 + co, 0x0010);
	}
	for_each_core(co) {
		b67_radio_clear(wl, 0x084 + co, 0x0010);
		b67_radio_clear(wl, 0x084 + co, 0x0004);
		b67_radio_clear(wl, 0x084 + co, 0x0002);
		b67_radio_clear(wl, 0x088 + co, 0x0010);
	}
	for_each_core(co) {
		b67_radio_ac_rewrite(wl, 0x087 + co);
		b67_radio_set(wl, 0x084 + co, 0x8000);
		b67_radio_ac_rewrite(wl, 0x086 + co);
		b67_radio_ac_rewrite(wl, 0x083 + co);
	}
	for_each_core(co)
		b67_radio_set(wl, 0x084 + co, 0x4000);
	for_each_core(co)
		b67_radio_clear(wl, 0x084 + co, 0x4000);
	for_each_core(co)
		b67_radio_set(wl, 0x083 + co, 0x0002);
	for_each_core(co)
		b67_radio_set(wl, 0x084 + co, 0x4000);
	for_each_core(co) {
		if (co)
			b67_radio_read(wl, 0x083 + co);
		else
			b67_radio_ac_poll(wl, 0x083, 0x0001, 0x0001);
		b67_radio_clear(wl, 0x084 + co, 0x4000);
	}
	for_each_core(co)
		b67_radio_clear(wl, 0x083 + co, 0x0002);
	for_each_core(co) {
		b67_radio_set(wl, 0x084 + co, 0x0010);
		b67_radio_set(wl, 0x084 + co, 0x0004);
		b67_radio_set(wl, 0x084 + co, 0x0002);
		b67_radio_set(wl, 0x088 + co, 0x0010);
	}
}

/*
 * Inference: the resistor calibration (wl's rcal): enabled, two reads of
 * its status, its result read and the trim written. The trim's write is
 * of the value it had in the capture: which field takes the result is not
 * known.
 */
static void b67_radio_ac_rcal(struct b67_wl *wl)
{
	b67_radio_set(wl, 0x878, 0x0001);
	b67_radio_set(wl, 0x803, 0x0300);
	b67_radio_ac_rewrite(wl, 0xc6d);
	b67_radio_ac_rewrite(wl, 0xc6e);
	b67_radio_ac_rewrite(wl, 0x070);
	b67_radio_ac_rewrite(wl, 0x071);
	b67_radio_set(wl, 0x072, 0x0001);
	b67_radio_ac_rewrite(wl, 0x878);
	b67_radio_read(wl, 0x878);
	b67_radio_read(wl, 0x878);
	b67_radio_ac_rewrite(wl, 0x877);
	b67_radio_ac_rewrite(wl, 0x877);
	b67_radio_ac_rewrite(wl, 0xc6f);
	b67_radio_clear(wl, 0x072, 0x0001);
	b67_radio_clear(wl, 0x878, 0x0001);
	b67_radio_clear(wl, 0x803, 0x0300);
}

/* What runs between the resistor and the RC calibrations, of the PLLs */
static void b67_radio_ac_pll_pwron(struct b67_wl *wl)
{
	static const u16 regs_82e[] = {
		0x82e, 0x82e, 0x82e, 0x82e, 0x82e, 0x82e,
	};

	b67_radio_set(wl, 0x803, 0x03c0);
	b67_radio_ac_rewrite_list(wl, 0, regs_82e, ARRAY_SIZE(regs_82e));
	b67_radio_set(wl, 0x81b, 0x0200);
	b67_radio_set(wl, 0x80a, 0x2000);
	b67_radio_set(wl, 0x81b, 0x0100);
	b67_radio_set(wl, 0x81b, 0x0800);
	b67_radio_ac_rewrite(wl, 0x81b);
	b67_radio_ac_rewrite(wl, 0x817);
	b67_radio_set(wl, 0x828, 0x0020);
	b67_radio_set(wl, 0x828, 0x0010);
	b67_radio_ac_rewrite(wl, 0x81b);
	b67_radio_ac_rewrite(wl, 0x82e);
	b67_radio_set(wl, 0x96a, 0x0004);
	b67_radio_set(wl, 0x82e, 0x0400);
	b67_radio_set(wl, 0x82e, 0x0200);
	b67_radio_clear(wl, 0x81c, 0x0001);
	b67_radio_clear(wl, 0x94f, 0x0080);
	b67_radio_set(wl, 0x828, 0x0100);
	b67_radio_set(wl, 0x828, 0x0080);
	b67_radio_set(wl, 0x81c, 0x0001);
	b67_radio_set(wl, 0x94f, 0x0080);
	b67_radio_clear(wl, 0x828, 0x0100);
	b67_radio_clear(wl, 0x828, 0x0080);
	b67_radio_clear(wl, 0x803, 0x01c0);
}

/*
 * One run of the RC calibration's engine, set up by the caller: started,
 * polled, stopped, and @n of its results read. The engine stays enabled.
 */
static void b67_radio_ac_rccal_run(struct b67_wl *wl, unsigned int n)
{
	unsigned int i;

	b67_radio_ac_rewrite(wl, B67_RADIO_AC_RCCAL_CFG0);
	b67_radio_set(wl, B67_RADIO_AC_RCCAL_CFG0, B67_RADIO_AC_RCCAL_CFG0_EN);
	b67_radio_set(wl, B67_RADIO_AC_RCCAL_CFG1,
		      B67_RADIO_AC_RCCAL_CFG1_START);
	b67_radio_ac_poll(wl, B67_RADIO_AC_RCCAL_STAT,
			  B67_RADIO_AC_RCCAL_STAT_DONE,
			  B67_RADIO_AC_RCCAL_STAT_DONE);
	b67_radio_clear(wl, B67_RADIO_AC_RCCAL_CFG1,
			B67_RADIO_AC_RCCAL_CFG1_START);
	for (i = 0; i < n; i++)
		b67_radio_read(wl, B67_RADIO_AC_RCCAL_RES + i);
}

/*
 * Inference: the RC calibration, three runs with two results each and a
 * third of the last, as b43's of the radio 2069 (the LPF's, the ADC's and
 * the DAC buffer's). What takes the results is not known: the capture's
 * later writes are constants.
 */
static void b67_radio_ac_rccal(struct b67_wl *wl)
{
	b67_radio_set(wl, B67_RADIO_AC_RCCAL_CFG0, 0x0020);
	b67_radio_ac_rewrite(wl, B67_RADIO_AC_RCCAL_CFG0);
	b67_radio_rmw(wl, B67_RADIO_AC_RCCAL_CFG1, 0x1300, 0x1000);
	b67_radio_set(wl, B67_RADIO_AC_RCCAL_CFG2, 0x022d);
	b67_radio_ac_rccal_run(wl, 2);
	b67_radio_clear(wl, B67_RADIO_AC_RCCAL_CFG0, B67_RADIO_AC_RCCAL_CFG0_EN);

	b67_radio_ac_rewrite(wl, B67_RADIO_AC_RCCAL_CFG0);
	b67_radio_set(wl, B67_RADIO_AC_RCCAL_CFG0, 0x0010);
	b67_radio_rmw(wl, B67_RADIO_AC_RCCAL_CFG1, 0x6c00, 0x6000);
	b67_radio_rmw(wl, B67_RADIO_AC_RCCAL_CFG2, 0x02dd, 0x00d0);
	b67_radio_ac_rccal_run(wl, 2);
	b67_radio_clear(wl, B67_RADIO_AC_RCCAL_CFG0, B67_RADIO_AC_RCCAL_CFG0_EN);

	b67_radio_clear(wl, B67_RADIO_AC_RCCAL_CFG0, 0x0020);
	b67_radio_rmw(wl, B67_RADIO_AC_RCCAL_CFG0, 0x0018, 0x0008);
	b67_radio_rmw(wl, B67_RADIO_AC_RCCAL_CFG1, 0x1800, 0x0800);
	b67_radio_rmw(wl, B67_RADIO_AC_RCCAL_CFG2, 0x01c4, 0x0104);
	b67_radio_ac_rewrite(wl, 0xc31);
	b67_radio_set(wl, 0xc3e, 0x0008);
	b67_radio_ac_rccal_run(wl, 3);
	b67_radio_clear(wl, 0xc3e, 0x0008);
	b67_radio_clear(wl, B67_RADIO_AC_RCCAL_CFG0, B67_RADIO_AC_RCCAL_CFG0_EN);
}

/*
 * The radio from its reset to its calibrations, as the AX-PHY's
 * b67_radio_20704_init()
 */
static void b67_radio_ac_pwron(struct b67_wl *wl)
{
	b67_radio_ac_reset(wl);
	b67_radio_ac_prefregs(wl);
	/* The RF control back to the sequencer, as after the AX's radio init */
	b67_phy_write(wl, 0x0417, 0x000d);
	b67_phy_write(wl, B67_PHY_AC_RFCTL_CMD, 0x0002);
	b67_phy_write(wl, 0x0728, 0x0180);
	b67_phy_write(wl, 0x0417, 0x0004);
	b67_phy_write(wl, B67_PHY_AC_ALL_CORES | 0x0728, 0x0080);
	b67_phy_write(wl, B67_PHY_AC_ALL_CORES | 0x0720, 0x0180);

	b67_radio_ac_minipmu_cal(wl);
	b67_radio_ac_rcal(wl);
	b67_radio_ac_pll_pwron(wl);
	b67_radio_ac_rccal(wl);
	b67_radio_clear(wl, 0x803, 0x0200);
}

/*
 * The RF controls' overrides off, as the AX-PHY's b67_phy_ax_override_init(),
 * after a look at the PHY's state
 */
static void b67_phy_ac_rfctl_reset(struct b67_wl *wl)
{
	static const u16 regs[][2] = {
		{ 0x073e, 0x0000 }, { 0x0725, 0x0000 }, { 0x0722, 0x0000 },
		{ 0x0723, 0x0000 }, { 0x0724, 0x0000 }, { 0x0725, 0x0000 },
		{ 0x0726, 0x0000 }, { 0x0727, 0x0000 }, { 0x0750, 0x0000 },
		{ 0x0728, 0x0080 }, { 0x0720, 0x0180 }, { 0x0729, 0x0000 },
		{ 0x0721, 0x5000 },
	};

	b67_shm_read16(wl, B67_SHM_SHARED, 0x008a);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_TBL_GATE);
	b67_phy_ac_rewrite(wl, 0x01b0);
	b67_phy_read(wl, 0x0000);
	b67_phy_write(wl, 0x0410, 0x0077);
	b67_phy_ac_write_list(wl, B67_PHY_AC_ALL_CORES, regs, ARRAY_SIZE(regs));
	b67_phy_read(wl, 0x073a);
	b67_phy_write(wl, B67_PHY_AC_ALL_CORES | 0x073a, 0x0100);
	b67_phy_read(wl, 0x0725);
	b67_phy_write(wl, B67_PHY_AC_ALL_CORES | 0x0725, 0x0400);
}

/* The PHY's tables that an up loads once, the same for every chanspec */
static void b67_phy_ac_static_tables(struct b67_wl *wl)
{
	unsigned int core;

	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x01, 0x000, 16, 128, b67_actab_01_000);
	b67_actab_write_bulk_locked(wl, 0x02, 0x000, 16, 38, b67_actab_02_000);
	b67_actab_write_bulk_locked(wl, 0x19, 0x000, 32, 256, b67_actab_19_000);
	b67_actab_write_bulk_locked(wl, 0x05, 0x000, 32, 22, b67_actab_05_000);
	b67_actab_write_bulk_locked(wl, 0x06, 0x000, 32, 18, b67_actab_06_000);
	for (core = 0; core < B67_PHY_AC_CORES; core++)
		b67_actab_write_bulk_locked(wl, B67_ACTAB_ESTPWR(core), 0x000,
					    16, 256, b67_actab_40_000);
	b67_actab_write_bulk_locked(wl, 0x25, 0x000, 32, 48, b67_actab_25_000);
	b67_actab_write_bulk_locked(wl, 0x0b, 0x000, 32, 22, b67_actab_05_000);
	b67_actab_write_cells(wl, 0x04, 0x000, 16, 256, b67_actab_04_000);
	b67_actab_write_cells(wl, 0x03, 0x000, 32, 256, b67_actab_03_000);
	for (core = 0; core < B67_PHY_AC_CORES; core++)
		b67_actab_write_cells(wl, B67_ACTAB_IQCOEFF(core), 0x000, 32,
				      128, b67_actab_41_000);
	for (core = 0; core < B67_PHY_AC_CORES; core++)
		b67_actab_write_cells(wl, B67_ACTAB_LOFT(core), 0x000, 16, 128,
				      b67_actab_42_000);
	b67_phy_ac_tbl_unlock(wl);
}

/* What only the init of an up has, before the chanspec */
static void b67_phy_ac_up_begin(struct b67_wl *wl)
{
	u16 co;

	b67_radio_ac_pwron(wl);
	b67_phy_ac_rfctl_reset(wl);
	b67_phy_ac_static_tables(wl);
	b67_phy_write(wl, B67_PHY_AC_ALL_CORES | 0x0645, 0x025c);
	b67_phy_write(wl, B67_PHY_AC_ALL_CORES | 0x064c, 0x025c);
	b67_phy_write(wl, B67_PHY_AC_ALL_CORES | 0x06b6, 0x025c);
	for_each_core(co) {
		b67_phy_ac_rewrite(wl, 0x0729 + co);
		b67_phy_set(wl, 0x0721 + co, 0x0001);
	}
}

static void b67_phy_ac_w01(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_shm_write16(wl, B67_SHM_SHARED, 0x00a0, t->c->chanspec);
}

static void b67_phy_ac_s01(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0024, 0xffff);
	b67_phy_read(wl, 0x000b);
}

static void b67_phy_ac_i02(struct b67_wl *wl)
{
	static const u16 list1[][2] = {
		{ 0x1688, 0x043f }, { 0x1689, 0x043f }, { 0x168a, 0x043f },
		{ 0x168b, 0x043f }, { 0x168c, 0x043f }, { 0x168d, 0x043f },
		{ 0x168e, 0x043f }, { 0x168f, 0x043f }, { 0x1690, 0x03bf },
		{ 0x1691, 0x03bf }, { 0x1692, 0x03bf }, { 0x1693, 0x03bf },
		{ 0x1694, 0x03bf }, { 0x1695, 0x03bf }, { 0x1696, 0x03bf },
		{ 0x1697, 0x03bf },
	};
	u16 co;

	b67_phy_rmw(wl, 0x040a, 0x0200, 0x0200);
	for_each_core(co) {
		b67_phy_ac_write_list(wl, co, list1, ARRAY_SIZE(list1));
	}
}

static void b67_phy_ac_s02(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	u16 co;

	b67_phy_ac_mac_check(wl);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x0725 + co, 0x0001, 0x0000);
		b67_phy_rmw(wl, 0x0725 + co, 0x0200, 0x0000);
		b67_phy_rmw(wl, 0x0725 + co, 0x0040, 0x0000);
	}
	for_each_core(co) {
		b67_phy_rmw(wl, 0x0601 + co, 0x0100, 0x0000);
		b67_phy_rmw(wl, 0x0601 + co, 0x0400, 0x0000);
		b67_phy_rmw(wl, 0x0601 + co, 0x0800, 0x0000);
	}
	b67_phy_rmw(wl, 0x0173, 0x0010, 0x0000);
	b67_phy_rmw(wl, 0x0173, 0x0020, 0x0000);
	b67_phy_rmw(wl, 0x0173, 0x0080, 0x0000);
	b67_phy_rmw(wl, 0x0173, 0x0400, 0x0000);
	b67_phy_rmw(wl, 0x0173, 0x0200, 0x0000);
	b67_phy_ac_rewrite(wl, 0x0173);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x0601 + co, 0x1000, 0x1000);
	}
	b67_phy_rmw(wl, 0x0173, 0x0040, 0x0000);
	b67_phy_rmw(wl, 0x046a, 0x001e, 0x001e);
	b67_phy_ac_tbl_lock(wl);
	__b67_phy_ac_reset_cca(wl, B67_PHY_AC_RFSEQ_MODE_TROVER);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_read(wl, 0x019e);
	b67_phy_rmw(wl, 0x019e, 0x0001, 0x0001);
	b67_phy_rmw(wl, 0x0003, 0x0100, 0x0100);
	b67_phy_read(wl, 0x0140);
	b67_phy_write(wl, 0x0140, 0x0df4);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x167d + co, 0x0010, 0x0000);
		b67_phy_rmw(wl, 0x167c + co, 0x0010, 0x0000);
		b67_phy_rmw(wl, 0x167f + co, 0x0010, 0x0000);
		b67_phy_rmw(wl, 0x167e + co, 0x0010, 0x0000);
	}
	for_each_core(co) {
		b67_phy_set(wl, 0x06d4 + co, 0x4000);
	}
	b67_phy_write(wl, 0x0339, 0x0000);
	b67_phy_ac_reset_cca(wl);
}

static void b67_phy_ac_w02(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	u16 co;

	for_each_core(co) {
		t->tpc_est[co / B67_PHY_AC_CORE_STRIDE] = b67_phy_read(wl, 0x0640 + co);
		b67_phy_read(wl, 0x0646 + co);
	}
	b67_phy_ac_rewrite(wl, 0x0071);
	b67_phy_ac_rewrite(wl, 0x0074);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x00e0);
}

static void b67_phy_ac_s03(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_phy_rmw(wl, 0x0070, 0x1000, 0x1000);
	b67_phy_rmw(wl, 0x0070, 0x1000, 0x0000);
}

static void b67_phy_ac_i03(struct b67_wl *wl)
{
	b67_radio_rmw(wl, 0x8a5, 0x0001, 0x0001);
	b67_radio_rmw(wl, 0x8a5, 0x0001, 0x0000);
}

static void b67_phy_ac_s04(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	static const u16 list1[][2] = {
		{ 0x805, 0x1525 }, { 0x960, 0x0050 }, { 0x951, 0x0190 },
		{ 0x952, 0x0014 }, { 0x955, 0x3078 }, { 0x956, 0x0000 },
	};
	static const u16 list2[][2] = {
		{ 0x95f, 0x0000 }, { 0x95d, 0x0000 }, { 0x950, 0x0000 },
		{ 0x966, 0x01b3 }, { 0x968, 0x0c86 }, { 0x967, 0x0000 },
		{ 0x963, 0x0000 }, { 0x964, 0x0000 }, { 0x965, 0x0000 },
		{ 0x824, 0x001f },
	};
	static const u16 list3[][2] = {
		{ 0x823, 0x1d00 }, { 0x822, 0x0038 }, { 0x821, 0x0005 },
		{ 0x815, 0x0006 }, { 0x816, 0x0006 },
	};
	static const u16 list4[][2] = {
		{ 0xcc1, 0x4000 }, { 0xcca, 0x0040 }, { 0xc44, 0x003f },
		{ 0xc47, 0x0000 }, { 0xc4d, 0x0080 },
	};
	static const u16 list5[] = {
		0x89c, 0x8a1, 0x89c, 0x8a2, 0x8a2, 0x8a1, 0x8a2, 0x8a3, 0x8a4,
		0x8a3, 0x8a3, 0x8a4, 0x8a4, 0x8a7, 0x8a9, 0x8ab, 0x8ad, 0x89c,
		0x89c,
	};

	b67_radio_ac_write_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_radio_write(wl, 0x962, t->c->radio_962);
	b67_radio_write(wl, 0x94f, 0x5ec1);
	b67_radio_write(wl, 0x95a, t->c->radio_95a);
	b67_radio_write(wl, 0x95b, t->c->radio_95b);
	b67_radio_write(wl, 0x958, 0x03ce);
	b67_radio_write(wl, 0x959, 0x0032);
	b67_radio_write(wl, 0x961, 0x0028);
	b67_radio_write(wl, 0x954, 0x0000);
	b67_radio_write(wl, 0x957, t->c->radio_957);
	b67_radio_ac_write_list(wl, 0, list2, ARRAY_SIZE(list2));
	b67_radio_write(wl, 0x81f, t->c->radio_81f);
	b67_radio_write(wl, 0x810, t->c->radio_810);
	b67_radio_write(wl, 0x811, t->c->radio_811);
	b67_radio_ac_write_list(wl, 0, list3, ARRAY_SIZE(list3));
	b67_radio_write(wl, 0x818, t->c->radio_818);
	b67_radio_write(wl, 0x813, t->c->radio_813);
	b67_radio_write(wl, 0x814, t->c->radio_814);
	b67_radio_write(wl, 0x80d, 0xe068);
	b67_radio_write(wl, 0x953, t->c->radio_953);
	b67_radio_write(wl, 0x892, 0x0000);
	b67_radio_write(wl, 0x89d, 0x3474);
	b67_radio_write(wl, 0x893, 0x0700);
	b67_radio_write(wl, 0x8a1, t->c->radio_8a1);
	b67_radio_write(wl, 0x8a2, t->c->radio_8a2);
	b67_radio_write(wl, 0x8a3, t->c->radio_8a3);
	b67_radio_write(wl, 0x8a4, t->c->radio_8a4);
	b67_radio_ac_write_list(wl, 0, list4, ARRAY_SIZE(list4));
	b67_radio_write(wl, 0xcb1, t->c->radio_cb1);
	b67_radio_write(wl, 0xcbb, 0x0250);
	b67_radio_write(wl, 0xc52, t->c->radio_c52);
	b67_radio_write(wl, 0xc61, 0x8ccb);
	b67_radio_rmw(wl, 0x890, 0x0002, 0x0000);
	b67_radio_rmw(wl, 0x891, 0x0002, 0x0000);
	b67_radio_ac_rewrite(wl, 0x891);
	b67_radio_ac_rewrite(wl, 0x89c);
	b67_radio_ac_rewrite(wl, 0x89c);
	b67_radio_rmw(wl, 0x89e, 0x0008, 0x0000);
	b67_radio_ac_rewrite(wl, 0x89e);
	b67_radio_rmw(wl, 0x896, 0x0018, 0x0000);
	b67_radio_rmw(wl, 0x896, 0x0004, 0x0000);
	b67_radio_ac_rewrite_list(wl, 0, list5, ARRAY_SIZE(list5));
	b67_radio_rmw(wl, 0xe08, 0x0080, 0x0080);
	b67_radio_rmw(wl, 0xe2c, 0x0020, 0x0020);
	b67_radio_rmw(wl, 0xe2c, 0x000b, 0x0008);
	b67_radio_rmw(wl, 0xe2d, 0x000b, 0x0008);
	b67_radio_ac_rewrite(wl, 0xc2f);
	b67_radio_rmw(wl, 0xe08, 0x0080, t->c->radio_e08);
	b67_radio_rmw(wl, 0xe09, 0x0100, 0x0100);
	b67_radio_rmw(wl, 0xe04, 0x0160, t->c->radio_e04);
	b67_radio_rmw(wl, 0x803, 0x0380, 0x0380);
	b67_radio_rmw(wl, 0x94f, 0x0100, 0x0100);
	b67_radio_rmw(wl, 0x96a, 0x0001, 0x0001);
	b67_radio_ac_rewrite(wl, 0x95d);
	b67_radio_ac_rewrite(wl, 0x94f);
	b67_radio_ac_rewrite(wl, 0x94f);
	b67_radio_read(wl, 0x966);
	b67_radio_ac_rewrite(wl, 0x966);
	b67_radio_ac_rewrite(wl, 0x94f);
	b67_radio_rmw(wl, 0x81c, 0x0001, 0x0000);
	b67_radio_rmw(wl, 0x94f, 0x0080, 0x0000);
	b67_radio_rmw(wl, 0x81c, 0x0001, 0x0001);
	b67_radio_rmw(wl, 0x94f, 0x0080, 0x0080);
	b67_radio_ac_poll(wl, 0x94e, 0x0001, 0x0001);
	b67_radio_rmw(wl, 0x96a, 0x0001, 0x0000);
	b67_radio_rmw(wl, 0x955, 0x1000, 0x0000);
	t->radio_94d[0] = b67_radio_read(wl, 0x94d);
	b67_radio_rmw(wl, 0x955, 0x1000, 0x1000);
	t->radio_94d[1] = b67_radio_read(wl, 0x94d);
	b67_radio_rmw(wl, 0x955, 0x7000, 0x4000);
	t->radio_94d[2] = b67_radio_read(wl, 0x94d);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0180);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0c44, 0x1000 | t->radio_94d[0]);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0c4c, 0x1000 | t->radio_94d[1]);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0c54, 0x1000 | t->radio_94d[2]);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0c5c, 0x1000 | t->radio_94d[2]);
	b67_radio_ac_rewrite(wl, 0x03c);
	b67_radio_rmw(wl, 0x8ae, 0x1000, 0x1000);
	b67_radio_rmw(wl, 0x8ae, 0x0100, 0x0100);
	b67_radio_ac_rewrite(wl, 0x23c);
	b67_radio_rmw(wl, 0x8ae, 0x2000, 0x2000);
	b67_radio_rmw(wl, 0x8ae, 0x0200, 0x0200);
	b67_radio_ac_rewrite(wl, 0x43c);
	b67_radio_rmw(wl, 0x8ae, 0x4000, 0x4000);
	b67_radio_rmw(wl, 0x8ae, 0x0400, 0x0400);
	b67_radio_ac_rewrite(wl, 0x63c);
	b67_radio_rmw(wl, 0x8ae, 0x8000, 0x8000);
	b67_radio_rmw(wl, 0x8ae, 0x0800, 0x0800);
	b67_radio_rmw(wl, 0x803, 0x0380, 0x0000);
}

static void b67_phy_ac_i04(struct b67_wl *wl)
{
	b67_radio_ac_rewrite(wl, 0x8ae);
}

static void b67_phy_ac_s05(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_phy_rmw(wl, 0x019e, 0x0001, 0x0000);
}

static void b67_phy_ac_i05(struct b67_wl *wl)
{
	static const u16 list1[] = {
		0x0401, 0x0401, 0x0401, 0x0401, 0x0160, 0x0160, 0x01b0,
	};
	static const u16 list2[] = {
		0x890, 0x891, 0x891, 0x89c, 0x89c, 0x89e, 0x89e, 0x896, 0x896,
		0x89c, 0x8a1, 0x89c, 0x8a2, 0x8a2, 0x8a1, 0x8a2, 0x8a3, 0x8a4,
		0x8a3, 0x8a3, 0x8a4, 0x8a4, 0x8a7, 0x8a9, 0x8ab, 0x8ad, 0x89c,
		0x89c,
	};
	static const u16 list3[] = {
		0x0076, 0x0140, 0x0164, 0x0180, 0x1141, 0x1142, 0x1143, 0x1144,
		0x1144, 0x1145, 0x1145, 0x1146, 0x1146, 0x1147, 0x1147, 0x1159,
		0x1159,
	};
	static const u16 list4[] = {
		0x01ae, 0x01ae, 0x0271, 0x1249, 0x124a, 0x1259, 0x1259, 0x01b5,
		0x0250, 0x0261, 0x0262, 0x0263, 0x0312, 0x0313,
	};
	u16 co;

	b67_phy_rmw(wl, 0x019e, 0x0040, 0x0040);
	b67_phy_rmw(wl, 0x019e, 0x0080, 0x0080);
	b67_phy_rmw(wl, 0x019e, 0x0100, 0x0100);
	b67_phy_rmw(wl, 0x019e, 0x0400, 0x0400);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x0600 + co, 0x0008, 0x0008);
	}
	b67_phy_rmw(wl, 0x019e, 0x0200, 0x0200);
	b67_phy_rmw(wl, 0x019e, 0x0010, 0x0010);
	b67_phy_rmw(wl, 0x019e, 0x0001, 0x0001);
	b67_phy_rmw(wl, 0x019e, 0x0001, 0x0000);
	b67_phy_write(wl, 0x01f2, 0x00c8);
	b67_phy_write(wl, 0x0025, 0x0030);
	b67_phy_ac_rfseq(wl, B67_PHY_AC_RFSEQ_RESET2RX);
	b67_phy_ac_rewrite(wl, 0x040f);
	b67_phy_rmw(wl, 0x0298, 0x2e00, 0x2600);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x167c + co, 0x0020, 0x0000);
		b67_phy_rmw(wl, 0x167d + co, 0x0020, 0x0000);
		b67_phy_rmw(wl, 0x167e + co, 0x0020, 0x0000);
		b67_phy_rmw(wl, 0x167f + co, 0x0020, 0x0000);
		b67_phy_rmw(wl, 0x1668 + co, 0x0018, 0x0010);
		b67_phy_ac_rewrite(wl, 0x1669 + co);
		b67_phy_rmw(wl, 0x166a + co, 0x0018, 0x0010);
		b67_phy_rmw(wl, 0x166b + co, 0x0018, 0x0010);
		b67_phy_rmw(wl, 0x1674 + co, 0x0d00, 0x0500);
		b67_phy_rmw(wl, 0x1675 + co, 0x0d00, 0x0500);
		b67_phy_rmw(wl, 0x1676 + co, 0x0d00, 0x0500);
		b67_phy_rmw(wl, 0x1677 + co, 0x0d00, 0x0500);
		b67_phy_ac_rewrite(wl, 0x0690 + co);
		b67_phy_ac_rewrite(wl, 0x0690 + co);
		b67_radio_rmw(wl, 0x0df + co, 0x8000, 0x8000);
		b67_radio_rmw(wl, 0x0de + co, 0x0001, 0x0001);
		b67_phy_rmw(wl, 0x06e8 + co, 0x5300, 0x4000);
		b67_phy_rmw(wl, 0x06fe + co, 0x5300, 0x4000);
		b67_phy_rmw(wl, 0x06f7 + co, 0x0100, 0x0100);
	}
	b67_phy_rmw(wl, 0x02e3, 0x0c00, 0x0000);
	b67_phy_rmw(wl, 0x02e3, 0x000c, 0x0000);
	b67_phy_rmw(wl, 0x01ce, 0x0200, 0x0200);
	b67_phy_ac_rewrite(wl, 0x0176);
	b67_phy_ac_rewrite(wl, 0x0176);
	b67_phy_rmw(wl, 0x0364, 0x00ff, 0x0000);
	b67_phy_rmw(wl, 0x0176, 0x0040, 0x0040);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0e8, 16, 0x2b);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0e7, 16, 0x28);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x01f7, 0x1020);
	b67_phy_write(wl, 0x02e0, 0x07aa);
	b67_phy_rmw(wl, 0x0177, 0x0004, 0x0000);
	b67_phy_rmw(wl, 0x01a9, 0x3800, 0x1800);
	b67_phy_rmw(wl, 0x01a9, 0x4000, 0x0000);
	b67_phy_rmw(wl, 0x03a9, 0x0100, 0x0000);
	b67_phy_rmw(wl, 0x0174, 0x0400, 0x0400);
	b67_phy_write(wl, 0x0443, 0x001f);
	b67_phy_rmw(wl, 0x10f7, 0x0002, 0x0002);
	b67_phy_ac_rewrite_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_rmw(wl, 0x0402, 0x8000, 0x0000);
	b67_phy_rmw(wl, 0x001c, 0x0001, 0x0000);
	b67_phy_rmw(wl, 0x029e, 0x0002, 0x0002);
	b67_phy_write(wl, 0x0400, 0x0000);
	b67_phy_ac_rewrite(wl, 0x01ca);
	b67_phy_ac_reset_cca(wl);
	b67_phy_rmw(wl, 0x0072, 0x0004, 0x0004);
	b67_phy_rmw(wl, 0x01b0, 0x0020, 0x0000);
	b67_phy_ac_rewrite(wl, 0x01b1);
	b67_phy_rmw(wl, 0x01b6, 0x8000, 0x0000);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x0690 + co, 0x0200, 0x0200);
		b67_phy_rmw(wl, 0x0690 + co, 0x0400, 0x0400);
	}
	b67_phy_write(wl, 0x01e6, 0x0030);
	b67_phy_write(wl, 0x0020, 0x0012);
	b67_phy_write(wl, 0x0027, 0x02a8);
	b67_phy_ac_rewrite(wl, 0x02d1);
	b67_phy_rmw(wl, 0x02d1, 0x0060, 0x0040);
	b67_phy_rmw(wl, 0x02d1, 0x0400, 0x0400);
	b67_phy_ac_rewrite(wl, 0x02d1);
	b67_phy_ac_rewrite(wl, 0x02d2);
	b67_phy_rmw(wl, 0x02d2, 0x0060, 0x0040);
	b67_phy_rmw(wl, 0x02d2, 0x0600, 0x0400);
	b67_phy_ac_rewrite(wl, 0x02d2);
	for_each_core(co) {
		b67_phy_ac_rewrite(wl, 0x0728 + co);
		b67_phy_ac_rewrite(wl, 0x0721 + co);
	}
	b67_phy_ac_rewrite(wl, 0x03a9);
	b67_phy_write(wl, 0x0358, 0xc07f);
	b67_phy_write(wl, 0x0359, 0x0064);
	b67_phy_rmw(wl, 0x035a, 0x0324, 0x0024);
	b67_phy_ac_rewrite(wl, 0x0160);
	b67_phy_ac_rewrite(wl, 0x0160);
	b67_phy_rmw(wl, 0x0400, 0x0200, 0x0200);
	b67_phy_write(wl, 0x01eb, 0x0208);
	b67_phy_rmw(wl, 0x01ce, 0x0800, 0x0800);
	b67_phy_rmw(wl, 0x01ce, 0x0400, 0x0000);
	b67_phy_write(wl, 0x02dc, 0x0000);
	b67_phy_rmw(wl, 0x1128, 0x8000, 0x8000);
	b67_phy_rmw(wl, 0x112a, 0x0002, 0x0002);
	b67_phy_rmw(wl, 0x112a, 0x0001, 0x0001);
	b67_phy_rmw(wl, 0x112a, 0x0020, 0x0020);
	b67_phy_ac_tbl_lock(wl);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_bulk(wl, 0x0a, 0x000, 16, 32, b67_actab_0a_000);
	b67_actab_write_bulk(wl, 0x0a, 0x100, 16, 32, b67_actab_0a_000);
	b67_actab_write_bulk(wl, 0x0a, 0x200, 16, 32, b67_actab_0a_000);
	b67_actab_write_bulk(wl, 0x0a, 0x300, 16, 32, b67_actab_0a_000);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_peek(wl, 0x07, 0x3fb, 16, 1);
	b67_actab_write(wl, 0x07, 0x3fb, 16, 0xb38);
	b67_actab_peek(wl, 0x07, 0x3fb, 16, 1);
	b67_actab_write(wl, 0x07, 0x3fb, 16, 0xe38);
	b67_actab_peek(wl, 0x07, 0x3fc, 16, 1);
	b67_actab_write(wl, 0x07, 0x3fc, 16, 0xb38);
	b67_actab_peek(wl, 0x07, 0x3fc, 16, 1);
	b67_actab_write(wl, 0x07, 0x3fc, 16, 0xe38);
	b67_actab_peek(wl, 0x07, 0x3fe, 16, 1);
	b67_actab_write(wl, 0x07, 0x3fe, 16, 0xb38);
	b67_actab_peek(wl, 0x07, 0x3fe, 16, 1);
	b67_actab_write(wl, 0x07, 0x3fe, 16, 0xe38);
	b67_actab_peek(wl, 0x07, 0x3ff, 16, 1);
	b67_actab_write(wl, 0x07, 0x3ff, 16, 0xb38);
	b67_actab_peek(wl, 0x07, 0x3ff, 16, 1);
	b67_actab_write(wl, 0x07, 0x3ff, 16, 0xe38);
	b67_actab_peek(wl, 0x07, 0x3fa, 16, 1);
	b67_actab_write(wl, 0x07, 0x3fa, 16, 0x38);
	b67_actab_peek(wl, 0x07, 0x06b, 16, 1);
	b67_actab_write(wl, 0x07, 0x06b, 16, 0xb38);
	b67_actab_peek(wl, 0x07, 0x06b, 16, 1);
	b67_actab_write(wl, 0x07, 0x06b, 16, 0xe38);
	b67_actab_peek(wl, 0x07, 0x06c, 16, 1);
	b67_actab_write(wl, 0x07, 0x06c, 16, 0xb38);
	b67_actab_peek(wl, 0x07, 0x06c, 16, 1);
	b67_actab_write(wl, 0x07, 0x06c, 16, 0xe38);
	b67_actab_peek(wl, 0x07, 0x06e, 16, 1);
	b67_actab_write(wl, 0x07, 0x06e, 16, 0xb38);
	b67_actab_peek(wl, 0x07, 0x06e, 16, 1);
	b67_actab_write(wl, 0x07, 0x06e, 16, 0xe38);
	b67_actab_peek(wl, 0x07, 0x06f, 16, 1);
	b67_actab_write(wl, 0x07, 0x06f, 16, 0xb38);
	b67_actab_peek(wl, 0x07, 0x06f, 16, 1);
	b67_actab_write(wl, 0x07, 0x06f, 16, 0xe38);
	b67_actab_peek(wl, 0x07, 0x06a, 16, 1);
	b67_actab_write(wl, 0x07, 0x06a, 16, 0x38);
	b67_actab_peek(wl, 0x07, 0x0db, 16, 1);
	b67_actab_write(wl, 0x07, 0x0db, 16, 0xb38);
	b67_actab_peek(wl, 0x07, 0x0db, 16, 1);
	b67_actab_write(wl, 0x07, 0x0db, 16, 0xe38);
	b67_actab_peek(wl, 0x07, 0x0dc, 16, 1);
	b67_actab_write(wl, 0x07, 0x0dc, 16, 0xb38);
	b67_actab_peek(wl, 0x07, 0x0dc, 16, 1);
	b67_actab_write(wl, 0x07, 0x0dc, 16, 0xe38);
	b67_actab_peek(wl, 0x07, 0x0de, 16, 1);
	b67_actab_write(wl, 0x07, 0x0de, 16, 0xb38);
	b67_actab_peek(wl, 0x07, 0x0de, 16, 1);
	b67_actab_write(wl, 0x07, 0x0de, 16, 0xe38);
	b67_actab_peek(wl, 0x07, 0x0df, 16, 1);
	b67_actab_write(wl, 0x07, 0x0df, 16, 0xb38);
	b67_actab_peek(wl, 0x07, 0x0df, 16, 1);
	b67_actab_write(wl, 0x07, 0x0df, 16, 0xe38);
	b67_actab_peek(wl, 0x07, 0x0da, 16, 1);
	b67_actab_write(wl, 0x07, 0x0da, 16, 0x38);
	b67_actab_peek(wl, 0x07, 0x57b, 16, 1);
	b67_actab_write(wl, 0x07, 0x57b, 16, 0xb38);
	b67_actab_peek(wl, 0x07, 0x57b, 16, 1);
	b67_actab_write(wl, 0x07, 0x57b, 16, 0xe38);
	b67_actab_peek(wl, 0x07, 0x57c, 16, 1);
	b67_actab_write(wl, 0x07, 0x57c, 16, 0xb38);
	b67_actab_peek(wl, 0x07, 0x57c, 16, 1);
	b67_actab_write(wl, 0x07, 0x57c, 16, 0xe38);
	b67_actab_peek(wl, 0x07, 0x57e, 16, 1);
	b67_actab_write(wl, 0x07, 0x57e, 16, 0xb38);
	b67_actab_peek(wl, 0x07, 0x57e, 16, 1);
	b67_actab_write(wl, 0x07, 0x57e, 16, 0xe38);
	b67_actab_peek(wl, 0x07, 0x57f, 16, 1);
	b67_actab_write(wl, 0x07, 0x57f, 16, 0xb38);
	b67_actab_peek(wl, 0x07, 0x57f, 16, 1);
	b67_actab_write(wl, 0x07, 0x57f, 16, 0xe38);
	b67_actab_peek(wl, 0x07, 0x57a, 16, 1);
	b67_actab_write(wl, 0x07, 0x57a, 16, 0x38);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_bulk(wl, 0x07, 0x020, 16, 16, b67_actab_07_020);
	b67_actab_write_bulk(wl, 0x07, 0x090, 16, 16, b67_actab_07_090);
	b67_actab_write_bulk(wl, 0x07, 0x000, 16, 16, b67_actab_07_000);
	b67_actab_write_bulk(wl, 0x07, 0x070, 16, 16, b67_actab_07_070);
	b67_actab_write_bulk(wl, 0x07, 0x010, 16, 16, b67_actab_07_010);
	b67_actab_write_bulk(wl, 0x07, 0x080, 16, 16, b67_actab_07_080);
	b67_actab_write_bulk(wl, 0x19, 0x000, 32, 64, b67_actab_19_000_2);
	b67_actab_write(wl, 0x07, 0x0e8, 16, 0x2b);
	b67_actab_write(wl, 0x07, 0x0e7, 16, 0x28);
	b67_actab_write(wl, 0x07, 0x14b, 16, 0x82c0);
	b67_actab_write_bulk(wl, 0x14, 0x004, 48, 1, b67_actab_14_004);
	b67_actab_write_bulk(wl, 0x14, 0x005, 48, 1, b67_actab_14_005);
	b67_actab_write_bulk(wl, 0x14, 0x000, 48, 1, b67_actab_14_000);
	b67_actab_write_bulk(wl, 0x14, 0x001, 48, 1, b67_actab_14_001);
	b67_actab_write_bulk(wl, 0x14, 0x002, 48, 1, b67_actab_14_000);
	b67_actab_write_bulk(wl, 0x14, 0x003, 48, 1, b67_actab_14_003);
	b67_actab_write(wl, 0x30, 0x8000, 32, 0x4);
	b67_actab_write_bulk(wl, 0x30, 0x1000, 32, 3, b67_actab_30_1000);
	b67_actab_write_bulk(wl, 0x30, 0x1003, 32, 5, b67_actab_30_1003);
	b67_actab_write_bulk(wl, 0x30, 0x1008, 32, 12, b67_actab_30_1008);
	b67_actab_write_bulk(wl, 0x30, 0x1014, 32, 12, b67_actab_30_1014);
	b67_actab_write_bulk(wl, 0x30, 0x1020, 32, 12, b67_actab_30_1020);
	b67_actab_write_bulk(wl, 0x30, 0x102c, 32, 12, b67_actab_30_102c);
	b67_actab_write_bulk(wl, 0x30, 0x1038, 32, 12, b67_actab_30_1038);
	b67_actab_write_bulk(wl, 0x30, 0x1044, 32, 12, b67_actab_30_1044);
	b67_actab_write_bulk(wl, 0x30, 0x1050, 32, 12, b67_actab_30_1050);
	b67_actab_write_bulk(wl, 0x30, 0x105c, 32, 12, b67_actab_30_105c);
	b67_actab_write_bulk(wl, 0x30, 0x1068, 32, 12, b67_actab_30_1068);
	b67_actab_write_bulk(wl, 0x30, 0x1074, 32, 12, b67_actab_30_1074);
	b67_actab_write_bulk(wl, 0x30, 0x1080, 32, 12, b67_actab_30_1080);
	b67_actab_write_bulk(wl, 0x30, 0x108c, 32, 12, b67_actab_30_108c);
	b67_actab_write_bulk(wl, 0x30, 0x1098, 32, 12, b67_actab_30_1098);
	b67_actab_write_bulk(wl, 0x30, 0x10a4, 32, 12, b67_actab_30_10a4);
	b67_actab_write_bulk(wl, 0x30, 0x10b0, 32, 12, b67_actab_30_10b0);
	b67_actab_write_bulk(wl, 0x30, 0x10bc, 32, 12, b67_actab_30_10bc);
	b67_actab_write_bulk(wl, 0x30, 0x10c8, 32, 12, b67_actab_30_1008);
	b67_actab_write_bulk(wl, 0x30, 0x10d4, 32, 12, b67_actab_30_1014);
	b67_actab_write_bulk(wl, 0x30, 0x10e0, 32, 12, b67_actab_30_1020);
	b67_actab_write_bulk(wl, 0x30, 0x10ec, 32, 12, b67_actab_30_102c);
	b67_actab_write_bulk(wl, 0x30, 0x10f8, 32, 12, b67_actab_30_1038);
	b67_actab_write_bulk(wl, 0x30, 0x1104, 32, 12, b67_actab_30_1044);
	b67_actab_write_bulk(wl, 0x30, 0x1110, 32, 12, b67_actab_30_1050);
	b67_actab_write_bulk(wl, 0x30, 0x111c, 32, 12, b67_actab_30_105c);
	b67_actab_write_bulk(wl, 0x30, 0x1128, 32, 12, b67_actab_30_1068);
	b67_actab_write_bulk(wl, 0x30, 0x1134, 32, 12, b67_actab_30_1074);
	b67_actab_write_bulk(wl, 0x30, 0x1140, 32, 12, b67_actab_30_1080);
	b67_actab_write_bulk(wl, 0x30, 0x114c, 32, 12, b67_actab_30_108c);
	b67_actab_write_bulk(wl, 0x30, 0x1158, 32, 12, b67_actab_30_10a4);
	b67_actab_write_bulk(wl, 0x30, 0x1164, 32, 12, b67_actab_30_10b0);
	b67_actab_write_bulk(wl, 0x30, 0x1170, 32, 12, b67_actab_30_10bc);
	b67_actab_write_bulk(wl, 0x30, 0x117c, 32, 12, b67_actab_30_1008);
	b67_actab_write_bulk(wl, 0x30, 0x1188, 32, 12, b67_actab_30_1014);
	b67_actab_write_bulk(wl, 0x30, 0x1194, 32, 12, b67_actab_30_1020);
	b67_actab_write_bulk(wl, 0x30, 0x11a0, 32, 12, b67_actab_30_102c);
	b67_actab_write_bulk(wl, 0x30, 0x11ac, 32, 12, b67_actab_30_1038);
	b67_actab_write_bulk(wl, 0x30, 0x11b8, 32, 12, b67_actab_30_1044);
	b67_actab_write_bulk(wl, 0x30, 0x11c4, 32, 12, b67_actab_30_1050);
	b67_actab_write_bulk(wl, 0x30, 0x11d0, 32, 12, b67_actab_30_105c);
	b67_actab_write_bulk(wl, 0x30, 0x11dc, 32, 12, b67_actab_30_1068);
	b67_actab_write_bulk(wl, 0x30, 0x11e8, 32, 12, b67_actab_30_1074);
	b67_actab_write_bulk(wl, 0x30, 0x11f4, 32, 12, b67_actab_30_1080);
	b67_actab_write_bulk(wl, 0x30, 0x1200, 32, 12, b67_actab_30_108c);
	b67_actab_write_bulk(wl, 0x30, 0x120c, 32, 12, b67_actab_30_1098);
	b67_actab_write_bulk(wl, 0x30, 0x1218, 32, 12, b67_actab_30_10a4);
	b67_actab_write_bulk(wl, 0x30, 0x1224, 32, 12, b67_actab_30_10b0);
	b67_actab_write_bulk(wl, 0x30, 0x1230, 32, 12, b67_actab_30_10bc);
	b67_actab_write_bulk(wl, 0x30, 0x123c, 32, 12, b67_actab_30_1008);
	b67_actab_write_bulk(wl, 0x30, 0x1248, 32, 12, b67_actab_30_1014);
	b67_actab_write_bulk(wl, 0x30, 0x1254, 32, 12, b67_actab_30_1020);
	b67_actab_write_bulk(wl, 0x30, 0x1260, 32, 12, b67_actab_30_102c);
	b67_actab_write_bulk(wl, 0x30, 0x126c, 32, 12, b67_actab_30_1038);
	b67_actab_write_bulk(wl, 0x30, 0x1278, 32, 12, b67_actab_30_1044);
	b67_actab_write_bulk(wl, 0x30, 0x1284, 32, 12, b67_actab_30_1050);
	b67_actab_write_bulk(wl, 0x30, 0x1290, 32, 12, b67_actab_30_105c);
	b67_actab_write_bulk(wl, 0x30, 0x129c, 32, 12, b67_actab_30_1068);
	b67_actab_write_bulk(wl, 0x30, 0x12a8, 32, 3, b67_actab_30_12a8);
	b67_actab_write_bulk(wl, 0x30, 0x12ab, 32, 5, b67_actab_30_1003);
	b67_actab_write_bulk(wl, 0x30, 0x12b0, 32, 8, b67_actab_30_12b0);
	b67_actab_write_bulk(wl, 0x30, 0x12b8, 32, 8, b67_actab_30_12b8);
	b67_actab_write_bulk(wl, 0x30, 0x12c0, 32, 8, b67_actab_30_12c0);
	b67_actab_write_bulk(wl, 0x30, 0x12c8, 32, 8, b67_actab_30_12c8);
	b67_actab_write_bulk(wl, 0x30, 0x12d0, 32, 8, b67_actab_30_12d0);
	b67_actab_write_bulk(wl, 0x30, 0x12d8, 32, 8, b67_actab_30_12d8);
	b67_actab_write_bulk(wl, 0x30, 0x12e0, 32, 8, b67_actab_30_12e0);
	b67_actab_write_bulk(wl, 0x30, 0x12e8, 32, 8, b67_actab_30_12e8);
	b67_actab_write_bulk(wl, 0x30, 0x12f0, 32, 8, b67_actab_30_12f0);
	b67_actab_write_bulk(wl, 0x30, 0x12f8, 32, 8, b67_actab_30_12f8);
	b67_actab_write_bulk(wl, 0x30, 0x1300, 32, 8, b67_actab_30_1300);
	b67_actab_write_bulk(wl, 0x30, 0x1308, 32, 8, b67_actab_30_1308);
	b67_actab_write_bulk(wl, 0x30, 0x1310, 32, 8, b67_actab_30_1310);
	b67_actab_write_bulk(wl, 0x30, 0x1318, 32, 8, b67_actab_30_1318);
	b67_actab_write_bulk(wl, 0x30, 0x1320, 32, 8, b67_actab_30_1320);
	b67_actab_write_bulk(wl, 0x30, 0x1328, 32, 8, b67_actab_30_1328);
	b67_actab_write_bulk(wl, 0x30, 0x1330, 32, 8, b67_actab_30_12b0);
	b67_actab_write_bulk(wl, 0x30, 0x1338, 32, 8, b67_actab_30_12b8);
	b67_actab_write_bulk(wl, 0x30, 0x1340, 32, 8, b67_actab_30_12c0);
	b67_actab_write_bulk(wl, 0x30, 0x1348, 32, 8, b67_actab_30_12c8);
	b67_actab_write_bulk(wl, 0x30, 0x1350, 32, 8, b67_actab_30_12d0);
	b67_actab_write_bulk(wl, 0x30, 0x1358, 32, 8, b67_actab_30_12d8);
	b67_actab_write_bulk(wl, 0x30, 0x1360, 32, 8, b67_actab_30_12e0);
	b67_actab_write_bulk(wl, 0x30, 0x1368, 32, 8, b67_actab_30_12e8);
	b67_actab_write_bulk(wl, 0x30, 0x1370, 32, 8, b67_actab_30_12f0);
	b67_actab_write_bulk(wl, 0x30, 0x1378, 32, 8, b67_actab_30_12f8);
	b67_actab_write_bulk(wl, 0x30, 0x1380, 32, 8, b67_actab_30_1300);
	b67_actab_write_bulk(wl, 0x30, 0x1388, 32, 8, b67_actab_30_1308);
	b67_actab_write_bulk(wl, 0x30, 0x1390, 32, 8, b67_actab_30_1318);
	b67_actab_write_bulk(wl, 0x30, 0x1398, 32, 8, b67_actab_30_1320);
	b67_actab_write_bulk(wl, 0x30, 0x13a0, 32, 8, b67_actab_30_1328);
	b67_actab_write_bulk(wl, 0x30, 0x13a8, 32, 8, b67_actab_30_12b0);
	b67_actab_write_bulk(wl, 0x30, 0x13b0, 32, 8, b67_actab_30_12b8);
	b67_actab_write_bulk(wl, 0x30, 0x13b8, 32, 8, b67_actab_30_12c0);
	b67_actab_write_bulk(wl, 0x30, 0x13c0, 32, 8, b67_actab_30_12c8);
	b67_actab_write_bulk(wl, 0x30, 0x13c8, 32, 8, b67_actab_30_12d0);
	b67_actab_write_bulk(wl, 0x30, 0x13d0, 32, 8, b67_actab_30_12d8);
	b67_actab_write_bulk(wl, 0x30, 0x13d8, 32, 8, b67_actab_30_12e0);
	b67_actab_write_bulk(wl, 0x30, 0x13e0, 32, 8, b67_actab_30_12e8);
	b67_actab_write_bulk(wl, 0x30, 0x13e8, 32, 8, b67_actab_30_12f0);
	b67_actab_write_bulk(wl, 0x30, 0x13f0, 32, 8, b67_actab_30_12f8);
	b67_actab_write_bulk(wl, 0x30, 0x13f8, 32, 8, b67_actab_30_1300);
	b67_actab_write_bulk(wl, 0x30, 0x1400, 32, 8, b67_actab_30_1308);
	b67_actab_write_bulk(wl, 0x30, 0x1408, 32, 8, b67_actab_30_1310);
	b67_actab_write_bulk(wl, 0x30, 0x1410, 32, 8, b67_actab_30_1318);
	b67_actab_write_bulk(wl, 0x30, 0x1418, 32, 8, b67_actab_30_1320);
	b67_actab_write_bulk(wl, 0x30, 0x1420, 32, 8, b67_actab_30_1328);
	b67_actab_write_bulk(wl, 0x30, 0x1428, 32, 8, b67_actab_30_12b0);
	b67_actab_write_bulk(wl, 0x30, 0x1430, 32, 8, b67_actab_30_12b8);
	b67_actab_write_bulk(wl, 0x30, 0x1438, 32, 8, b67_actab_30_12c0);
	b67_actab_write_bulk(wl, 0x30, 0x1440, 32, 8, b67_actab_30_12c8);
	b67_actab_write_bulk(wl, 0x30, 0x1448, 32, 8, b67_actab_30_12d0);
	b67_actab_write_bulk(wl, 0x30, 0x1450, 32, 8, b67_actab_30_12d8);
	b67_actab_write_bulk(wl, 0x30, 0x1458, 32, 8, b67_actab_30_12e0);
	b67_actab_write_bulk(wl, 0x30, 0x1460, 32, 8, b67_actab_30_12e8);
	b67_actab_write_bulk(wl, 0x30, 0x1468, 32, 8, b67_actab_30_12f0);
	b67_actab_write_bulk(wl, 0x30, 0x1470, 32, 3, b67_actab_30_1470);
	b67_actab_write_bulk(wl, 0x30, 0x1473, 32, 5, b67_actab_30_1003);
	b67_actab_write_bulk(wl, 0x30, 0x1478, 32, 6, b67_actab_30_1478);
	b67_actab_write_bulk(wl, 0x30, 0x147e, 32, 6, b67_actab_30_147e);
	b67_actab_write_bulk(wl, 0x30, 0x1484, 32, 6, b67_actab_30_1484);
	b67_actab_write_bulk(wl, 0x30, 0x148a, 32, 6, b67_actab_30_148a);
	b67_actab_write_bulk(wl, 0x30, 0x1490, 32, 6, b67_actab_30_1490);
	b67_actab_write_bulk(wl, 0x30, 0x1496, 32, 6, b67_actab_30_1496);
	b67_actab_write_bulk(wl, 0x30, 0x149c, 32, 6, b67_actab_30_149c);
	b67_actab_write_bulk(wl, 0x30, 0x14a2, 32, 6, b67_actab_30_14a2);
	b67_actab_write_bulk(wl, 0x30, 0x14a8, 32, 6, b67_actab_30_14a8);
	b67_actab_write_bulk(wl, 0x30, 0x14ae, 32, 6, b67_actab_30_14ae);
	b67_actab_write_bulk(wl, 0x30, 0x14b4, 32, 6, b67_actab_30_14b4);
	b67_actab_write_bulk(wl, 0x30, 0x14ba, 32, 6, b67_actab_30_14ba);
	b67_actab_write_bulk(wl, 0x30, 0x14c0, 32, 6, b67_actab_30_14c0);
	b67_actab_write_bulk(wl, 0x30, 0x14c6, 32, 6, b67_actab_30_14c6);
	b67_actab_write_bulk(wl, 0x30, 0x14cc, 32, 6, b67_actab_30_14cc);
	b67_actab_write_bulk(wl, 0x30, 0x14d2, 32, 6, b67_actab_30_14d2);
	b67_actab_write_bulk(wl, 0x30, 0x14d8, 32, 6, b67_actab_30_1478);
	b67_actab_write_bulk(wl, 0x30, 0x14de, 32, 6, b67_actab_30_147e);
	b67_actab_write_bulk(wl, 0x30, 0x14e4, 32, 6, b67_actab_30_1484);
	b67_actab_write_bulk(wl, 0x30, 0x14ea, 32, 6, b67_actab_30_148a);
	b67_actab_write_bulk(wl, 0x30, 0x14f0, 32, 6, b67_actab_30_1490);
	b67_actab_write_bulk(wl, 0x30, 0x14f6, 32, 6, b67_actab_30_1496);
	b67_actab_write_bulk(wl, 0x30, 0x14fc, 32, 6, b67_actab_30_149c);
	b67_actab_write_bulk(wl, 0x30, 0x1502, 32, 6, b67_actab_30_14a2);
	b67_actab_write_bulk(wl, 0x30, 0x1508, 32, 6, b67_actab_30_14a8);
	b67_actab_write_bulk(wl, 0x30, 0x150e, 32, 6, b67_actab_30_14ae);
	b67_actab_write_bulk(wl, 0x30, 0x1514, 32, 6, b67_actab_30_14b4);
	b67_actab_write_bulk(wl, 0x30, 0x151a, 32, 6, b67_actab_30_14ba);
	b67_actab_write_bulk(wl, 0x30, 0x1520, 32, 6, b67_actab_30_14c6);
	b67_actab_write_bulk(wl, 0x30, 0x1526, 32, 6, b67_actab_30_14cc);
	b67_actab_write_bulk(wl, 0x30, 0x152c, 32, 6, b67_actab_30_14d2);
	b67_actab_write_bulk(wl, 0x30, 0x1532, 32, 6, b67_actab_30_1478);
	b67_actab_write_bulk(wl, 0x30, 0x1538, 32, 6, b67_actab_30_147e);
	b67_actab_write_bulk(wl, 0x30, 0x153e, 32, 6, b67_actab_30_1484);
	b67_actab_write_bulk(wl, 0x30, 0x1544, 32, 6, b67_actab_30_148a);
	b67_actab_write_bulk(wl, 0x30, 0x154a, 32, 6, b67_actab_30_1490);
	b67_actab_write_bulk(wl, 0x30, 0x1550, 32, 6, b67_actab_30_1496);
	b67_actab_write_bulk(wl, 0x30, 0x1556, 32, 6, b67_actab_30_149c);
	b67_actab_write_bulk(wl, 0x30, 0x155c, 32, 6, b67_actab_30_14a2);
	b67_actab_write_bulk(wl, 0x30, 0x1562, 32, 6, b67_actab_30_14a8);
	b67_actab_write_bulk(wl, 0x30, 0x1568, 32, 6, b67_actab_30_14ae);
	b67_actab_write_bulk(wl, 0x30, 0x156e, 32, 6, b67_actab_30_14b4);
	b67_actab_write_bulk(wl, 0x30, 0x1574, 32, 6, b67_actab_30_14ba);
	b67_actab_write_bulk(wl, 0x30, 0x157a, 32, 6, b67_actab_30_14c0);
	b67_actab_write_bulk(wl, 0x30, 0x1580, 32, 6, b67_actab_30_14c6);
	b67_actab_write_bulk(wl, 0x30, 0x1586, 32, 6, b67_actab_30_14cc);
	b67_actab_write_bulk(wl, 0x30, 0x158c, 32, 6, b67_actab_30_14d2);
	b67_actab_write_bulk(wl, 0x30, 0x1592, 32, 6, b67_actab_30_1478);
	b67_actab_write_bulk(wl, 0x30, 0x1598, 32, 6, b67_actab_30_147e);
	b67_actab_write_bulk(wl, 0x30, 0x159e, 32, 6, b67_actab_30_1484);
	b67_actab_write_bulk(wl, 0x30, 0x15a4, 32, 6, b67_actab_30_148a);
	b67_actab_write_bulk(wl, 0x30, 0x15aa, 32, 6, b67_actab_30_1490);
	b67_actab_write_bulk(wl, 0x30, 0x15b0, 32, 6, b67_actab_30_1496);
	b67_actab_write_bulk(wl, 0x30, 0x15b6, 32, 6, b67_actab_30_149c);
	b67_actab_write_bulk(wl, 0x30, 0x15bc, 32, 6, b67_actab_30_14a2);
	b67_actab_write_bulk(wl, 0x30, 0x15c2, 32, 6, b67_actab_30_14a8);
	b67_actab_write_bulk(wl, 0x10, 0x1030, 32, 2, b67_actab_10_1030);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_phy_rmw(wl, 0x02e4, 0x0c00, 0x0800);
	b67_phy_write(wl, 0x01ec, 0x9c40);
	b67_phy_rmw(wl, 0x029e, 0x0001, 0x0001);
	b67_actab_write_bulk(wl, 0x70, 0x000, 48, 128, b67_actab_70_000);
	b67_actab_write_bulk(wl, 0x70, 0x000, 48, 128, b67_actab_70_000);
	b67_actab_write_bulk(wl, 0x70, 0x000, 48, 128, b67_actab_70_000);
	b67_actab_write_bulk(wl, 0x70, 0x000, 48, 128, b67_actab_70_000);
	b67_phy_ac_rewrite(wl, 0x0419);
	b67_phy_ac_rewrite(wl, 0x0419);
	b67_radio_ac_rewrite_list(wl, 0, list2, ARRAY_SIZE(list2));
	for_each_core(co) {
		b67_phy_ac_rewrite(wl, 0x0728 + co);
		b67_phy_ac_rewrite(wl, 0x0721 + co);
	}
	for_each_core(co) {
		b67_phy_ac_rewrite(wl, 0x0729 + co);
		b67_phy_ac_rewrite(wl, 0x0721 + co);
	}
	b67_shm_write16(wl, B67_SHM_SHARED, 0x02f2, 0x05d7);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x02f4, 0x0457);
	b67_actab_write_bulk(wl, 0x32, 0x060, 16, 2, b67_actab_32_060);
	b67_actab_write(wl, 0x32, 0x062, 16, 0x0);
	b67_phy_write(wl, 0x06a0, 0x0000);
	b67_phy_write(wl, 0x06a1, 0x0000);
	b67_actab_write_bulk(wl, 0x32, 0x064, 16, 2, b67_actab_32_060);
	b67_actab_write(wl, 0x32, 0x066, 16, 0x0);
	b67_phy_write(wl, 0x08a0, 0x0000);
	b67_phy_write(wl, 0x08a1, 0x0000);
	b67_actab_write_bulk(wl, 0x32, 0x068, 16, 2, b67_actab_32_060);
	b67_actab_write(wl, 0x32, 0x06a, 16, 0x0);
	b67_phy_write(wl, 0x0aa0, 0x0000);
	b67_phy_write(wl, 0x0aa1, 0x0000);
	b67_actab_write_bulk(wl, 0x32, 0x06c, 16, 2, b67_actab_32_060);
	b67_actab_write(wl, 0x32, 0x06e, 16, 0x0);
	b67_phy_write(wl, 0x0ca0, 0x0000);
	b67_phy_write(wl, 0x0ca1, 0x0000);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_phy_rmw(wl, 0x0076, 0x0010, 0x0010);
	b67_phy_ac_rewrite_list(wl, 0, list3, ARRAY_SIZE(list3));
	for_each_core(co) {
		b67_phy_ac_rewrite(wl, 0x1643 + co);
		b67_phy_ac_rewrite(wl, 0x1644 + co);
	}
	for_each_core(co) {
		b67_phy_ac_rewrite(wl, 0x1645 + co);
	}
	b67_phy_ac_rewrite_list(wl, 0, list4, ARRAY_SIZE(list4));
	for_each_core(co) {
		b67_phy_ac_rewrite(wl, 0x06ed + co);
		b67_phy_ac_rewrite(wl, 0x06ef + co);
		b67_phy_ac_rewrite(wl, 0x06ef + co);
	}
	b67_phy_ac_rewrite(wl, 0x0176);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x06ef + co, 0x0018, 0x0008);
	}
	for_each_core(co) {
		b67_phy_rmw(wl, 0x073a + co, 0x0080, 0x0080);
		b67_phy_rmw(wl, 0x0725 + co, 0x0200, 0x0200);
	}
	b67_actab_write_bulk(wl, 0x07, 0x030, 16, 8, b67_actab_07_030);
	b67_actab_write_bulk(wl, 0x07, 0x0a0, 16, 8, b67_actab_07_0a0);
	b67_actab_write_bulk(wl, 0x07, 0x040, 16, 8, b67_actab_07_040);
	b67_actab_write_bulk(wl, 0x07, 0x0b0, 16, 8, b67_actab_07_0b0);
	b67_actab_write_bulk(wl, 0x07, 0x050, 16, 8, b67_actab_07_050);
	b67_actab_write_bulk(wl, 0x07, 0x0c0, 16, 8, b67_actab_07_0c0);
	b67_actab_write_bulk(wl, 0x07, 0x0b0, 16, 8, b67_actab_07_0b0_2);
	b67_phy_write(wl, 0x0171, 0x0001);
	b67_phy_rmw(wl, 0x016e, 0x0008, 0x0008);
	b67_phy_rmw(wl, 0x016e, 0x0004, 0x0004);
	b67_phy_write(wl, 0x0197, 0x0014);
	b67_phy_write(wl, 0x0198, 0x0010);
	b67_phy_ac_rewrite(wl, 0x0176);
	b67_phy_write(wl, 0x5669, 0x2055);
	b67_phy_write(wl, 0x5668, 0x2055);
	b67_phy_rmw(wl, 0x0014, 0x0008, 0x0008);
	b67_phy_ac_rewrite(wl, 0x02e0);
	b67_phy_ac_tbl_unlock(wl);
}

static void b67_phy_ac_s06(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	u16 co;

	b67_phy_ac_mac_check(wl);
	b67_radio_rmw(wl, 0xc3d, 0x0004, 0x0004);
	b67_radio_rmw(wl, 0xc3c, 0x0e00, t->c->radio_c3c);
	b67_phy_write(wl, 0x4603, t->c->phy_0603);
	b67_phy_write(wl, 0x4602, t->c->phy_0602);
	b67_phy_write(wl, 0x4607, t->c->phy_0603);
	b67_phy_write(wl, 0x4606, t->c->phy_0602);
	for_each_core(co) {
		b67_radio_read(wl, 0x062 + co);
		b67_radio_read(wl, 0x05c + co);
		b67_phy_read(wl, 0x073e + co);
		b67_phy_read(wl, 0x073e + co);
		b67_radio_rmw(wl, 0x062 + co, 0x4000, 0x4000);
		b67_radio_ac_rewrite(wl, 0x05c + co);
		b67_phy_rmw(wl, 0x073e + co, 0x1000, 0x1000);
		b67_phy_ac_rewrite(wl, 0x073e + co);
	}
	b67_phy_ac_rfseq(wl, B67_PHY_AC_RFSEQ_RX2TX);
	b67_phy_ac_rfseq(wl, B67_PHY_AC_RFSEQ_TX2RX);
	for_each_core(co) {
		b67_radio_rmw(wl, 0x062 + co, 0x4000, 0x0000);
		b67_radio_ac_rewrite(wl, 0x05c + co);
		b67_phy_ac_rewrite(wl, 0x073e + co);
		b67_phy_rmw(wl, 0x073e + co, 0x1000, 0x0000);
	}
	b67_phy_ac_reset_cca(wl);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x1636 + co, 0xffff, t->c->phy_1636);
	}
	for_each_core(co) {
		b67_phy_rmw(wl, 0x1637 + co, 0x03ff, t->c->phy_1637);
	}
	for_each_core(co) {
		b67_phy_ac_rewrite(wl, 0x1637 + co);
	}
	b67_phy_ac_rewrite(wl, 0x0601);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek(wl, 0x07, 0x3cd, 16, 1);
	b67_actab_write(wl, 0x07, 0x3cd, 16, 0x442);
	b67_actab_peek(wl, 0x07, 0x3dd, 16, 1);
	b67_actab_write(wl, 0x07, 0x3dd, 16, 0x442);
	b67_actab_peek(wl, 0x07, 0x3ed, 16, 1);
	b67_actab_write(wl, 0x07, 0x3ed, 16, 0x442);
	b67_actab_peek(wl, 0x07, 0x56d, 16, 1);
	b67_actab_write(wl, 0x07, 0x56d, 16, 0x442);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x0371, t->c->phy_0371);
	b67_phy_write(wl, 0x0372, t->c->phy_0372);
	b67_phy_write(wl, 0x0373, t->c->phy_0373);
	b67_phy_write(wl, 0x0374, t->c->phy_0374);
	b67_phy_write(wl, 0x0375, t->c->phy_0375);
	b67_phy_write(wl, 0x0376, t->c->phy_0376);
	b67_phy_rmw(wl, 0x0164, 0x0010, 0x0000);
	b67_phy_ac_rewrite(wl, 0x030f);
	for_each_core(co) {
		b67_phy_write(wl, 0x1660 + co, 0x01ff);
		b67_phy_write(wl, 0x1661 + co, 0x01ff);
		b67_phy_write(wl, 0x1662 + co, 0x01ff);
		b67_phy_write(wl, 0x1663 + co, 0x01ff);
	}
	b67_phy_ac_rewrite(wl, 0x0164);
	b67_phy_read(wl, 0x0401);
	b67_phy_ac_mac_check(wl);
	b67_phy_read(wl, 0x0160);
	b67_phy_read(wl, 0x0140);
	b67_phy_read(wl, 0x0140);
	b67_phy_write(wl, 0x0140, 0x0df4);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_tbl_lock(wl);
	b67_phy_rmw(wl, 0x019e, 0x0001, 0x0001);
	b67_phy_read(wl, 0x0401);
	b67_phy_read(wl, 0x0400);
	b67_phy_ac_rewrite(wl, 0x0160);
	b67_phy_ac_rewrite(wl, 0x0401);
	b67_phy_ac_rewrite(wl, 0x0401);
	b67_phy_rmw(wl, 0x0401, 0x000f, 0x0000);
	b67_phy_rmw(wl, 0x0400, 0x0001, 0x0001);
	b67_phy_ac_rfseq(wl, B67_PHY_AC_RFSEQ_RX2TX);
	b67_phy_ac_rfseq(wl, B67_PHY_AC_RFSEQ_TX2RX);
	b67_phy_rmw(wl, 0x0401, 0x000f, 0x000f);
	b67_phy_ac_rewrite(wl, 0x0401);
	b67_phy_write(wl, 0x0400, 0x0200);
	b67_phy_ac_tbl_unlock(wl);
}

static void b67_phy_ac_s07(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	static const u16 list1[] = {
		0x0710, 0x0710, 0x0712, 0x0712, 0x0711, 0x0711, 0x0713, 0x0713,
	};
	static const u16 list2[][2] = {
		{ 0x00ec, 0x0edb }, { 0x00ed, 0x01ab }, { 0x00ee, 0x0003 },
		{ 0x00ef, 0x0d1d }, { 0x00f0, 0x0172 }, { 0x00f1, 0x0003 },
		{ 0x00f2, 0x0c77 }, { 0x00f3, 0x00a9 }, { 0x00f4, 0x0003 },
		{ 0x00f5, 0x0082 },
	};
	u16 co;

	b67_phy_rmw(wl, 0x019e, 0x0001, 0x0000);
	b67_phy_write(wl, 0x0140, 0x0df4);
	b67_phy_ac_reset_cca(wl);
	for_each_core(co) {
		b67_phy_read(wl, 0x06dd + co);
	}
	b67_phy_ac_mac_check(wl);
	b67_phy_rmw(wl, 0x0324, 0x007e, t->c->phy_0324);
	b67_phy_rmw(wl, 0x0330, 0x007e, t->c->phy_0324);
	b67_phy_rmw(wl, 0x0321, 0x007e, t->c->phy_0324);
	b67_phy_rmw(wl, 0x032d, 0x007e, t->c->phy_0324);
	b67_phy_rmw(wl, 0x032a, 0x007e, t->c->phy_0324);
	b67_phy_rmw(wl, 0x0336, 0x007e, t->c->phy_0324);
	b67_phy_rmw(wl, 0x0327, 0x007e, t->c->phy_0324);
	b67_phy_rmw(wl, 0x0333, 0x007e, t->c->phy_0324);
	b67_phy_ac_rewrite_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_rmw(wl, 0x0910, 0x0800, t->c->phy_0910);
	b67_phy_rmw(wl, 0x0910, 0x0008, t->c->phy_0910_2);
	b67_phy_rmw(wl, 0x0912, 0x0800, t->c->phy_0910);
	b67_phy_rmw(wl, 0x0912, 0x0008, t->c->phy_0910_2);
	b67_phy_rmw(wl, 0x0911, 0x0008, t->c->phy_0910_2);
	b67_phy_rmw(wl, 0x0911, 0x0800, t->c->phy_0910);
	b67_phy_rmw(wl, 0x0913, 0x0008, t->c->phy_0910_2);
	b67_phy_rmw(wl, 0x0913, 0x0800, t->c->phy_0910);
	b67_phy_rmw(wl, 0x0b10, 0x0800, t->c->phy_0910);
	b67_phy_rmw(wl, 0x0b10, 0x0008, t->c->phy_0910_2);
	b67_phy_rmw(wl, 0x0b12, 0x0800, t->c->phy_0910);
	b67_phy_rmw(wl, 0x0b12, 0x0008, t->c->phy_0910_2);
	b67_phy_rmw(wl, 0x0b11, 0x0008, t->c->phy_0910_2);
	b67_phy_rmw(wl, 0x0b11, 0x0800, t->c->phy_0910);
	b67_phy_rmw(wl, 0x0b13, 0x0008, t->c->phy_0910_2);
	b67_phy_rmw(wl, 0x0b13, 0x0800, t->c->phy_0910);
	b67_phy_rmw(wl, 0x0d10, 0x0800, t->c->phy_0910);
	b67_phy_rmw(wl, 0x0d10, 0x0008, t->c->phy_0910_2);
	b67_phy_rmw(wl, 0x0d12, 0x0800, t->c->phy_0910);
	b67_phy_rmw(wl, 0x0d12, 0x0008, t->c->phy_0910_2);
	b67_phy_rmw(wl, 0x0d11, 0x0008, t->c->phy_0910_2);
	b67_phy_rmw(wl, 0x0d11, 0x0800, t->c->phy_0910);
	b67_phy_rmw(wl, 0x0d13, 0x0008, t->c->phy_0910_2);
	b67_phy_rmw(wl, 0x0d13, 0x0800, t->c->phy_0910);
	b67_phy_rmw(wl, 0x1640, 0x0076, b67_phy_ac_sel(t, 0x0020, t->c->phy_1640));
	b67_phy_rmw(wl, 0x1646, 0x0076, b67_phy_ac_sel(t, 0x0020, t->c->phy_1640));
	b67_phy_rmw(wl, 0x1647, 0x0076, b67_phy_ac_sel(t, 0x0020, t->c->phy_1640));
	b67_phy_rmw(wl, 0x1648, 0x0076, b67_phy_ac_sel(t, 0x0020, t->c->phy_1640));
	b67_phy_rmw(wl, 0x1840, 0x0056, b67_phy_ac_sel(t, 0x0016, t->c->phy_1840));
	b67_phy_rmw(wl, 0x1846, 0x0056, b67_phy_ac_sel(t, 0x0016, t->c->phy_1840));
	b67_phy_rmw(wl, 0x1847, 0x0056, b67_phy_ac_sel(t, 0x0016, t->c->phy_1840));
	b67_phy_rmw(wl, 0x1848, 0x0056, b67_phy_ac_sel(t, 0x0016, t->c->phy_1840));
	b67_phy_rmw(wl, 0x1a40, 0x0056, b67_phy_ac_sel(t, 0x0016, t->c->phy_1840));
	b67_phy_rmw(wl, 0x1a46, 0x0056, b67_phy_ac_sel(t, 0x0016, t->c->phy_1840));
	b67_phy_rmw(wl, 0x1a47, 0x0056, b67_phy_ac_sel(t, 0x0016, t->c->phy_1840));
	b67_phy_rmw(wl, 0x1a48, 0x0056, b67_phy_ac_sel(t, 0x0016, t->c->phy_1840));
	b67_phy_rmw(wl, 0x1c40, 0x0056, b67_phy_ac_sel(t, 0x0016, t->c->phy_1840));
	b67_phy_rmw(wl, 0x1c46, 0x0056, b67_phy_ac_sel(t, 0x0016, t->c->phy_1840));
	b67_phy_rmw(wl, 0x1c47, 0x0056, b67_phy_ac_sel(t, 0x0016, t->c->phy_1840));
	b67_phy_rmw(wl, 0x1c48, 0x0056, b67_phy_ac_sel(t, 0x0016, t->c->phy_1840));
	b67_phy_ac_mac_check(wl);
	b67_phy_read(wl, 0x0160);
	b67_phy_read(wl, 0x0140);
	b67_phy_read(wl, 0x0140);
	b67_phy_write(wl, 0x0140, 0x0df4);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_tbl_lock(wl);
	b67_phy_rmw(wl, 0x019e, 0x0001, 0x0001);
	b67_phy_read(wl, 0x0401);
	b67_phy_read(wl, 0x0400);
	b67_phy_ac_rewrite(wl, 0x0160);
	b67_phy_ac_rewrite(wl, 0x0401);
	b67_phy_ac_rewrite(wl, 0x0401);
	b67_phy_rmw(wl, 0x0401, 0x000f, 0x0000);
	b67_phy_rmw(wl, 0x0400, 0x0001, 0x0001);
	b67_phy_ac_rfseq(wl, B67_PHY_AC_RFSEQ_RX2TX);
	b67_phy_ac_rfseq(wl, B67_PHY_AC_RFSEQ_TX2RX);
	b67_phy_rmw(wl, 0x0401, 0x000f, 0x000f);
	b67_phy_ac_rewrite(wl, 0x0401);
	b67_phy_write(wl, 0x0400, 0x0200);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_rmw(wl, 0x019e, 0x0001, 0x0000);
	b67_phy_write(wl, 0x0140, 0x0df4);
	b67_phy_ac_reset_cca(wl);
	b67_phy_ac_rewrite(wl, 0x0401);
	b67_phy_ac_rewrite(wl, 0x03a9);
	b67_phy_ac_write_list(wl, 0, list2, ARRAY_SIZE(list2));
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk(wl, 0x11, 0x000, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x001, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x040, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x041, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x002, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x003, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x042, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x043, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x004, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x005, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x044, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x045, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x006, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x007, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x046, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x047, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x008, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x009, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x048, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x049, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x00a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x00b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x04a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x04b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x00c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x00d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x04c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x04d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x00e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x00f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x04e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x04f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x010, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x011, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x050, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x051, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x012, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x013, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x052, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x053, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x014, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x015, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x054, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x055, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x016, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x017, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x056, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x057, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x018, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x019, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x058, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x059, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x01a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x01b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x05a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x05b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x01c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x01d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x05c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x05d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x01e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x01f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x05e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x05f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x020, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x021, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x060, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x061, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x022, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x023, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x062, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x063, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x024, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x025, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x064, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x065, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x026, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x027, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x066, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x067, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x028, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x029, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x068, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x069, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x02a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x02b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x06a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x06b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x02c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x02d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x06c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x06d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x02e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x02f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x06e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x06f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x030, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x031, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x070, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x071, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x032, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x033, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x072, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x073, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x034, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x035, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x074, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x075, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x036, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x037, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x076, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x077, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x038, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x039, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x078, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x079, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x03a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x03b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x07a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x07b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x03c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x03d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x07c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x07d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x03e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x03f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x07e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x07f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x040, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x041, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x080, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x081, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x042, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x043, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x082, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x083, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x044, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x045, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x084, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x085, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x046, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x047, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x086, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x087, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x048, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x049, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x088, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x089, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x04a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x04b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x08a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x08b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x04c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x04d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x08c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x08d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x04e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x04f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x08e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x08f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x050, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x051, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x090, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x091, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x052, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x053, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x092, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x093, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x054, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x055, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x094, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x095, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x056, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x057, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x096, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x097, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x058, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x059, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x098, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x099, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x05a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x05b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x09a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x09b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x05c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x05d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x09c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x09d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x05e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x05f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x09e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x09f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x060, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x061, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0a0, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0a1, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x062, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x063, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0a2, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0a3, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x064, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x065, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0a4, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0a5, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x066, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x067, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0a6, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0a7, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x068, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x069, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0a8, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0a9, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x06a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x06b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0aa, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0ab, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x06c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x06d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0ac, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0ad, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x06e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x06f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0ae, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0af, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x070, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x071, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0b0, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0b1, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x072, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x073, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0b2, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0b3, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x074, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x075, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0b4, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0b5, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x076, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x077, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0b6, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0b7, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x078, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x079, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0b8, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0b9, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x07a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x07b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0ba, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0bb, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x07c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x07d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0bc, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0bd, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x07e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x07f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0be, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0bf, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x080, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x081, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0c0, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0c1, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x082, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x083, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0c2, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0c3, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x084, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x085, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0c4, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0c5, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x086, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x087, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0c6, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0c7, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x088, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x089, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0c8, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0c9, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x08a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x08b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0ca, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0cb, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x08c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x08d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0cc, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0cd, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x08e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x08f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0ce, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0cf, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x090, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x091, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0d0, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0d1, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x092, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x093, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0d2, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0d3, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x094, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x095, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0d4, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0d5, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x096, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x097, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0d6, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0d7, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x098, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x099, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0d8, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0d9, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x09a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x09b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0da, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0db, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x09c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x09d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0dc, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0dd, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x09e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x09f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0de, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0df, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0a0, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0a1, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0e0, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0e1, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0a2, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0a3, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0e2, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0e3, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0a4, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0a5, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0e4, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0e5, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0a6, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0a7, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0e6, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0e7, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0a8, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0a9, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0e8, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0e9, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0aa, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0ab, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0ea, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0eb, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0ac, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0ad, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0ec, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0ed, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0ae, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0af, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0ee, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0ef, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0b0, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0b1, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0f0, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0f1, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0b2, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0b3, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0f2, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0f3, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0b4, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0b5, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0f4, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0f5, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0b6, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0b7, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0f6, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0f7, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0b8, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0b9, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0f8, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0f9, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0ba, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0bb, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0fa, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0fb, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0bc, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0bd, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0fc, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0fd, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0be, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0bf, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0fe, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0ff, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0c0, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0c1, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x100, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x101, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0c2, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0c3, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x102, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x103, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0c4, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0c5, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x104, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x105, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0c6, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0c7, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x106, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x107, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0c8, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0c9, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x108, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x109, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0ca, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0cb, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x10a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x10b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0cc, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0cd, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x10c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x10d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0ce, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0cf, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x10e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x10f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0d0, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0d1, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x110, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x111, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0d2, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0d3, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x112, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x113, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0d4, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0d5, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x114, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x115, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0d6, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0d7, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x116, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x117, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0d8, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0d9, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x118, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x119, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0da, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0db, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x11a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x11b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0dc, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0dd, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x11c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x11d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0de, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0df, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x11e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x11f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0e0, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0e1, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x120, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x121, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0e2, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0e3, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x122, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x123, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0e4, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0e5, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x124, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x125, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0e6, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0e7, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x126, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x127, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0e8, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0e9, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x128, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x129, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0ea, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0eb, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x12a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x12b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0ec, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0ed, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x12c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x12d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0ee, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0ef, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x12e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x12f, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0f0, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0f1, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x130, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x131, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0f2, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0f3, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x132, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x133, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0f4, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0f5, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x134, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x135, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0f6, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0f7, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x136, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x137, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0f8, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0f9, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x138, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x139, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0fa, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0fb, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x13a, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x13b, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0fc, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0fd, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x13c, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x13d, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x0fe, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x0ff, 48, 1, t->c->tab_11_001);
	b67_actab_write_bulk(wl, 0x11, 0x13e, 48, 1, t->c->tab_11_000);
	b67_actab_write_bulk(wl, 0x11, 0x13f, 48, 1, t->c->tab_11_001);
	b67_phy_ac_tbl_unlock(wl);
}

static void b67_phy_ac_s08(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_radio_ac_rewrite(wl, 0xcbd);
	b67_radio_ac_rewrite(wl, 0xcb3);
	b67_radio_ac_rewrite(wl, 0xccc);
	b67_radio_ac_rewrite(wl, 0xcc0);
}

static void b67_phy_ac_i06(struct b67_wl *wl)
{
	b67_read32(wl, 0x180);
	b67_read32(wl, 0x184);
}

static void b67_phy_ac_s09(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_phy_ac_tbl_lock(wl);
	b67_phy_read(wl, 0x016c);
	b67_phy_rmw(wl, 0x016c, 0x0040, 0x0040);
	b67_actab_write_bulk(wl, 0x5e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_cells(wl, 0x15, 0x008, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0730);
	b67_actab_write_cells(wl, 0x15, 0x020, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0930);
	b67_actab_write_cells(wl, 0x15, 0x038, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0b30);
	b67_actab_write_cells(wl, 0x15, 0x050, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0d30);
	b67_actab_write_bulk(wl, 0x44, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x45, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0x64, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x65, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0x84, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x85, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0xa4, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0xa5, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_cells(wl, 0x15, 0x008, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0730);
	b67_actab_write_cells(wl, 0x15, 0x020, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0930);
	b67_actab_write_cells(wl, 0x15, 0x038, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0b30);
	b67_actab_write_cells(wl, 0x15, 0x050, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0d30);
	b67_actab_write_bulk(wl, 0x44, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x45, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0x64, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x65, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0x84, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x85, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0xa4, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0xa5, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_rmw(wl, 0x06f9, 0x0900, 0x0000);
	b67_phy_ac_rewrite(wl, 0x06f9);
	b67_actab_write_bulk(wl, 0x44, 0x000, 16, 2, b67_actab_44_000);
	b67_actab_write_bulk(wl, 0x44, 0x000, 16, 2, b67_actab_44_000);
	b67_actab_write_bulk(wl, 0x45, 0x000, 16, 2, b67_actab_32_060);
	b67_actab_write_bulk(wl, 0x5e, 0x000, 16, 2, b67_actab_32_060);
	b67_actab_write_bulk(wl, 0x5e, 0x040, 16, 2, b67_actab_32_060);
	b67_actab_write_bulk(wl, 0x15, 0x010, 16, 7, b67_actab_15_010);
	b67_actab_write_bulk(wl, 0x5e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_cells(wl, 0x15, 0x008, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0730);
	b67_actab_write_cells(wl, 0x15, 0x020, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0930);
	b67_actab_write_cells(wl, 0x15, 0x038, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0b30);
	b67_actab_write_cells(wl, 0x15, 0x050, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0d30);
	b67_actab_write_bulk(wl, 0x44, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x45, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0x64, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x65, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0x84, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x85, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0xa4, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0xa5, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_cells(wl, 0x15, 0x008, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0730);
	b67_actab_write_cells(wl, 0x15, 0x020, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0930);
	b67_actab_write_cells(wl, 0x15, 0x038, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0b30);
	b67_actab_write_cells(wl, 0x15, 0x050, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0d30);
	b67_actab_write_bulk(wl, 0x44, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x45, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0x64, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x65, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0x84, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x85, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0xa4, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0xa5, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_bulk(wl, 0x44, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0x45, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x64, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0x65, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x84, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0x85, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xa4, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0xa5, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_bulk(wl, 0x44, 0x070, 16, 3, b67_actab_44_070);
	b67_actab_write_bulk(wl, 0x45, 0x070, 16, 3, b67_actab_45_070);
	b67_actab_write_bulk(wl, 0x5e, 0x070, 16, 3, b67_actab_5e_070);
	b67_actab_write_bulk(wl, 0x5e, 0x0b0, 16, 3, b67_actab_5e_070);
	b67_phy_write(wl, 0x06fa, 0x001d);
	b67_phy_ac_rewrite(wl, 0x040f);
	b67_actab_write(wl, 0x15, 0x00e, 16, 0x6);
	b67_actab_write(wl, 0x45, 0x006, 16, 0x6);
}

static void b67_phy_ac_i07(struct b67_wl *wl)
{
	b67_actab_peek(wl, 0x45, 0x000, 16, 1);
	b67_actab_peek(wl, 0x45, 0x020, 16, 10);
	b67_actab_peek(wl, 0x44, 0x060, 16, 8);
	b67_actab_peek(wl, 0x44, 0x070, 16, 8);
	b67_actab_peek(wl, 0x45, 0x060, 16, 8);
	b67_actab_peek(wl, 0x45, 0x070, 16, 8);
}

static void b67_phy_ac_s10(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_phy_rmw(wl, 0x08f9, 0x0900, 0x0000);
	b67_phy_ac_rewrite(wl, 0x08f9);
	b67_actab_write_bulk(wl, 0x64, 0x000, 16, 2, b67_actab_44_000);
	b67_actab_write_bulk(wl, 0x64, 0x000, 16, 2, b67_actab_44_000);
	b67_actab_write_bulk(wl, 0x65, 0x000, 16, 2, b67_actab_32_060);
	b67_actab_write_bulk(wl, 0x7e, 0x000, 16, 2, b67_actab_32_060);
	b67_actab_write_bulk(wl, 0x7e, 0x040, 16, 2, b67_actab_32_060);
	b67_actab_write_bulk(wl, 0x15, 0x028, 16, 7, b67_actab_15_010);
	b67_actab_write_bulk(wl, 0x5e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_cells(wl, 0x15, 0x008, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0730);
	b67_actab_write_cells(wl, 0x15, 0x020, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0930);
	b67_actab_write_cells(wl, 0x15, 0x038, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0b30);
	b67_actab_write_cells(wl, 0x15, 0x050, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0d30);
	b67_actab_write_bulk(wl, 0x44, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x45, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0x64, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x65, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0x84, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x85, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0xa4, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0xa5, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_cells(wl, 0x15, 0x008, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0730);
	b67_actab_write_cells(wl, 0x15, 0x020, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0930);
	b67_actab_write_cells(wl, 0x15, 0x038, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0b30);
	b67_actab_write_cells(wl, 0x15, 0x050, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0d30);
	b67_actab_write_bulk(wl, 0x44, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x45, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0x64, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x65, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0x84, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x85, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0xa4, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0xa5, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_bulk(wl, 0x44, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0x45, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x64, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0x65, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x84, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0x85, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xa4, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0xa5, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_bulk(wl, 0x64, 0x070, 16, 3, b67_actab_44_070);
	b67_actab_write_bulk(wl, 0x65, 0x070, 16, 3, b67_actab_45_070);
	b67_actab_write_bulk(wl, 0x7e, 0x070, 16, 3, b67_actab_5e_070);
	b67_actab_write_bulk(wl, 0x7e, 0x0b0, 16, 3, b67_actab_5e_070);
	b67_phy_write(wl, 0x08fa, 0x001d);
	b67_phy_ac_rewrite(wl, 0x040f);
	b67_actab_write(wl, 0x15, 0x026, 16, 0x6);
	b67_actab_write(wl, 0x65, 0x006, 16, 0x6);
}

static void b67_phy_ac_i08(struct b67_wl *wl)
{
	b67_actab_peek(wl, 0x65, 0x000, 16, 1);
	b67_actab_peek(wl, 0x65, 0x020, 16, 10);
	b67_actab_peek(wl, 0x64, 0x060, 16, 8);
	b67_actab_peek(wl, 0x64, 0x070, 16, 8);
	b67_actab_peek(wl, 0x65, 0x060, 16, 8);
	b67_actab_peek(wl, 0x65, 0x070, 16, 8);
}

static void b67_phy_ac_s11(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_phy_rmw(wl, 0x0af9, 0x0900, 0x0000);
	b67_phy_ac_rewrite(wl, 0x0af9);
	b67_actab_write_bulk(wl, 0x84, 0x000, 16, 2, b67_actab_44_000);
	b67_actab_write_bulk(wl, 0x84, 0x000, 16, 2, b67_actab_44_000);
	b67_actab_write_bulk(wl, 0x85, 0x000, 16, 2, b67_actab_32_060);
	b67_actab_write_bulk(wl, 0x9e, 0x000, 16, 2, b67_actab_32_060);
	b67_actab_write_bulk(wl, 0x9e, 0x040, 16, 2, b67_actab_32_060);
	b67_actab_write_bulk(wl, 0x15, 0x040, 16, 7, b67_actab_15_010);
	b67_actab_write_bulk(wl, 0x5e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_cells(wl, 0x15, 0x008, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0730);
	b67_actab_write_cells(wl, 0x15, 0x020, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0930);
	b67_actab_write_cells(wl, 0x15, 0x038, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0b30);
	b67_actab_write_cells(wl, 0x15, 0x050, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0d30);
	b67_actab_write_bulk(wl, 0x44, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x45, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0x64, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x65, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0x84, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x85, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0xa4, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0xa5, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_cells(wl, 0x15, 0x008, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0730);
	b67_actab_write_cells(wl, 0x15, 0x020, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0930);
	b67_actab_write_cells(wl, 0x15, 0x038, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0b30);
	b67_actab_write_cells(wl, 0x15, 0x050, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0d30);
	b67_actab_write_bulk(wl, 0x44, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x45, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0x64, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x65, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0x84, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x85, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0xa4, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0xa5, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_bulk(wl, 0x44, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0x45, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x64, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0x65, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x84, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0x85, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xa4, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0xa5, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_bulk(wl, 0x84, 0x070, 16, 3, b67_actab_44_070);
	b67_actab_write_bulk(wl, 0x85, 0x070, 16, 3, b67_actab_45_070);
	b67_actab_write_bulk(wl, 0x9e, 0x070, 16, 3, b67_actab_5e_070);
	b67_actab_write_bulk(wl, 0x9e, 0x0b0, 16, 3, b67_actab_5e_070);
	b67_phy_write(wl, 0x0afa, 0x001d);
	b67_phy_ac_rewrite(wl, 0x040f);
	b67_actab_write(wl, 0x15, 0x03e, 16, 0x6);
	b67_actab_write(wl, 0x85, 0x006, 16, 0x6);
}

static void b67_phy_ac_i09(struct b67_wl *wl)
{
	b67_actab_peek(wl, 0x85, 0x000, 16, 1);
	b67_actab_peek(wl, 0x85, 0x020, 16, 10);
	b67_actab_peek(wl, 0x84, 0x060, 16, 8);
	b67_actab_peek(wl, 0x84, 0x070, 16, 8);
	b67_actab_peek(wl, 0x85, 0x060, 16, 8);
	b67_actab_peek(wl, 0x85, 0x070, 16, 8);
}

static void b67_phy_ac_s12(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_phy_rmw(wl, 0x0cf9, 0x0900, 0x0000);
	b67_phy_ac_rewrite(wl, 0x0cf9);
	b67_actab_write_bulk(wl, 0xa4, 0x000, 16, 2, b67_actab_44_000);
	b67_actab_write_bulk(wl, 0xa4, 0x000, 16, 2, b67_actab_44_000);
	b67_actab_write_bulk(wl, 0xa5, 0x000, 16, 2, b67_actab_32_060);
	b67_actab_write_bulk(wl, 0xbe, 0x000, 16, 2, b67_actab_32_060);
	b67_actab_write_bulk(wl, 0xbe, 0x040, 16, 2, b67_actab_32_060);
	b67_actab_write_bulk(wl, 0x15, 0x058, 16, 7, b67_actab_15_010);
	b67_actab_write_bulk(wl, 0x5e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_cells(wl, 0x15, 0x008, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0730);
	b67_actab_write_cells(wl, 0x15, 0x020, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0930);
	b67_actab_write_cells(wl, 0x15, 0x038, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0b30);
	b67_actab_write_cells(wl, 0x15, 0x050, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0d30);
	b67_actab_write_bulk(wl, 0x44, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x45, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0x64, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x65, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0x84, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x85, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0xa4, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0xa5, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_cells(wl, 0x15, 0x008, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0730);
	b67_actab_write_cells(wl, 0x15, 0x020, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0930);
	b67_actab_write_cells(wl, 0x15, 0x038, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0b30);
	b67_actab_write_cells(wl, 0x15, 0x050, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0d30);
	b67_actab_write_bulk(wl, 0x44, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x45, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0x64, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x65, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0x84, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x85, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0xa4, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0xa5, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_bulk(wl, 0x44, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0x45, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x64, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0x65, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x84, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0x85, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xa4, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0xa5, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write_bulk(wl, 0xa4, 0x070, 16, 3, b67_actab_44_070);
	b67_actab_write_bulk(wl, 0xa5, 0x070, 16, 3, b67_actab_45_070);
	b67_actab_write_bulk(wl, 0xbe, 0x070, 16, 3, b67_actab_5e_070);
	b67_actab_write_bulk(wl, 0xbe, 0x0b0, 16, 3, b67_actab_5e_070);
	b67_phy_write(wl, 0x0cfa, 0x001d);
	b67_phy_ac_rewrite(wl, 0x040f);
	b67_actab_write(wl, 0x15, 0x056, 16, 0x6);
	b67_actab_write(wl, 0xa5, 0x006, 16, 0x6);
}

static void b67_phy_ac_i10(struct b67_wl *wl)
{
	b67_actab_peek(wl, 0xa5, 0x000, 16, 1);
	b67_actab_peek(wl, 0xa5, 0x020, 16, 10);
	b67_actab_peek(wl, 0xa4, 0x060, 16, 8);
	b67_actab_peek(wl, 0xa4, 0x070, 16, 8);
	b67_actab_peek(wl, 0xa5, 0x060, 16, 8);
	b67_actab_peek(wl, 0xa5, 0x070, 16, 8);
}

static void b67_phy_ac_s13(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_phy_write(wl, 0x016c, 0x8000);
	b67_phy_ac_tbl_unlock(wl);
}

static void b67_phy_ac_w03(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_read32(wl, 0x180);
	b67_read32(wl, 0x184);
}

static void b67_phy_ac_s14(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_phy_ac_mac_check(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x5e, 0x010, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x5e, 0x050, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x7e, 0x010, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x7e, 0x050, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x9e, 0x010, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x9e, 0x050, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xbe, 0x010, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xbe, 0x050, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x5e, 0x010, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x5e, 0x050, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x7e, 0x010, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x7e, 0x050, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x9e, 0x010, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x9e, 0x050, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xbe, 0x010, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xbe, 0x050, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_cells(wl, 0x15, 0x008, 16, 6, b67_actab_15_008);
	b67_phy_rmw(wl, 0x0730, 0x0018, 0x0008);
	b67_actab_write_cells(wl, 0x15, 0x020, 16, 6, b67_actab_15_008);
	b67_phy_rmw(wl, 0x0930, 0x0018, 0x0008);
	b67_actab_write_cells(wl, 0x15, 0x038, 16, 6, b67_actab_15_008);
	b67_phy_rmw(wl, 0x0b30, 0x0018, 0x0008);
	b67_actab_write_cells(wl, 0x15, 0x050, 16, 6, b67_actab_15_008);
	b67_phy_rmw(wl, 0x0d30, 0x0018, 0x0008);
	b67_actab_write_bulk(wl, 0x44, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x45, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0x64, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x65, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0x84, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x85, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0xa4, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0xa5, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_cells(wl, 0x15, 0x008, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0730);
	b67_actab_write_cells(wl, 0x15, 0x020, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0930);
	b67_actab_write_cells(wl, 0x15, 0x038, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0b30);
	b67_actab_write_cells(wl, 0x15, 0x050, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0d30);
	b67_actab_write_bulk(wl, 0x44, 0x010, 16, 7, b67_actab_44_010_2);
	b67_actab_write_bulk(wl, 0x45, 0x010, 16, 7, b67_actab_45_010_2);
	b67_actab_write_bulk(wl, 0x64, 0x010, 16, 7, b67_actab_44_010_2);
	b67_actab_write_bulk(wl, 0x65, 0x010, 16, 7, b67_actab_45_010_2);
	b67_actab_write_bulk(wl, 0x84, 0x010, 16, 7, b67_actab_44_010_2);
	b67_actab_write_bulk(wl, 0x85, 0x010, 16, 7, b67_actab_45_010_2);
	b67_actab_write_bulk(wl, 0xa4, 0x010, 16, 7, b67_actab_44_010_2);
	b67_actab_write_bulk(wl, 0xa5, 0x010, 16, 7, b67_actab_45_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk(wl, 0x44, 0x020, 16, 13, b67_actab_44_020_2);
	b67_actab_write_bulk(wl, 0x45, 0x020, 16, 13, b67_actab_45_020_2);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x64, 0x020, 16, 13, b67_actab_44_020_2);
	b67_actab_write_bulk(wl, 0x65, 0x020, 16, 13, b67_actab_45_020_2);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x84, 0x020, 16, 13, b67_actab_44_020_2);
	b67_actab_write_bulk(wl, 0x85, 0x020, 16, 13, b67_actab_45_020_2);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xa4, 0x020, 16, 13, b67_actab_44_020_2);
	b67_actab_write_bulk(wl, 0xa5, 0x020, 16, 13, b67_actab_45_020_2);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
}

static void b67_phy_ac_s15(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	static const u16 list1[][2] = {
		{ 0x06de, 0x0386 }, { 0x06df, 0x0204 }, { 0x06e0, 0x0382 },
		{ 0x06e1, 0x0204 }, { 0x06e4, 0x0384 }, { 0x06e5, 0x0208 },
		{ 0x06e2, 0x0384 }, { 0x06e3, 0x0208 },
	};
	static const u16 list2[][2] = {
		{ 0x08de, 0x0386 }, { 0x08df, 0x0204 }, { 0x08e0, 0x0382 },
		{ 0x08e1, 0x0204 }, { 0x08e4, 0x0384 }, { 0x08e5, 0x0208 },
		{ 0x08e2, 0x0384 }, { 0x08e3, 0x0208 },
	};
	static const u16 list3[][2] = {
		{ 0x0ade, 0x0386 }, { 0x0adf, 0x0204 }, { 0x0ae0, 0x0382 },
		{ 0x0ae1, 0x0204 }, { 0x0ae4, 0x0384 }, { 0x0ae5, 0x0208 },
		{ 0x0ae2, 0x0384 }, { 0x0ae3, 0x0208 },
	};

	b67_phy_ac_rewrite(wl, 0x01aa);
	b67_phy_read(wl, 0x06e8);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x45, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x44, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x45, 0x010, 16, 7, b67_actab_45_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x44, 0x010, 16, 7, b67_actab_44_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x45, 0x020, 16, 13, b67_actab_45_020_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x44, 0x020, 16, 13, b67_actab_44_020_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x06dc, 0x0398);
	b67_phy_write(wl, 0x06dd, 0x3204);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0f9, 16, 0x41cc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x00c, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0f6, 16, 0x63);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dc);
	b67_phy_rmw(wl, 0x06ee, 0x0003, 0x0002);
	b67_phy_rmw(wl, 0x06ee, 0x0010, 0x0010);
	b67_radio_rmw(wl, 0x0db, 0x0200, 0x0200);
	b67_phy_read(wl, 0x06dc);
	b67_phy_ac_rewrite(wl, 0x06ee);
	b67_radio_rmw(wl, 0x0b6, 0x0030, 0x0020);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x65, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x64, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x65, 0x010, 16, 7, b67_actab_45_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x64, 0x010, 16, 7, b67_actab_44_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x65, 0x020, 16, 13, b67_actab_45_020_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x64, 0x020, 16, 13, b67_actab_44_020_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x08dc, 0x0398);
	b67_phy_write(wl, 0x08dd, 0x3204);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0fa, 16, 0x41cc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x024, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0f7, 16, 0x63);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, list2, ARRAY_SIZE(list2));
	b67_phy_read(wl, 0x08dc);
	b67_phy_read(wl, 0x08dc);
	b67_phy_read(wl, 0x08dc);
	b67_phy_read(wl, 0x08dc);
	b67_phy_read(wl, 0x08dc);
	b67_phy_rmw(wl, 0x08ee, 0x0003, 0x0002);
	b67_phy_rmw(wl, 0x08ee, 0x0010, 0x0010);
	b67_radio_rmw(wl, 0x2db, 0x0200, 0x0200);
	b67_phy_read(wl, 0x08dc);
	b67_phy_ac_rewrite(wl, 0x08ee);
	b67_radio_rmw(wl, 0x2b6, 0x0030, 0x0020);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x85, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x84, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x85, 0x010, 16, 7, b67_actab_45_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x84, 0x010, 16, 7, b67_actab_44_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x85, 0x020, 16, 13, b67_actab_45_020_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x84, 0x020, 16, 13, b67_actab_44_020_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x0adc, 0x0398);
	b67_phy_write(wl, 0x0add, 0x3204);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0fb, 16, 0x41cc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x03c, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0f8, 16, 0x63);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, list3, ARRAY_SIZE(list3));
	b67_phy_read(wl, 0x0adc);
	b67_phy_read(wl, 0x0adc);
	b67_phy_read(wl, 0x0adc);
	b67_phy_read(wl, 0x0adc);
	b67_phy_read(wl, 0x0adc);
}

static void b67_phy_ac_s16(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	static const u16 list1[][2] = {
		{ 0x0cde, 0x0386 }, { 0x0cdf, 0x0204 }, { 0x0ce0, 0x0382 },
		{ 0x0ce1, 0x0204 }, { 0x0ce4, 0x0384 }, { 0x0ce5, 0x0208 },
		{ 0x0ce2, 0x0384 }, { 0x0ce3, 0x0208 },
	};
	static const u16 list2[][2] = {
		{ 0x06de, 0x0386 }, { 0x06df, 0x0204 }, { 0x06e0, 0x0382 },
		{ 0x06e1, 0x0204 }, { 0x06e4, 0x0384 }, { 0x06e5, 0x0208 },
		{ 0x06e2, 0x0384 }, { 0x06e3, 0x0208 },
	};
	static const u16 list3[][2] = {
		{ 0x08de, 0x0386 }, { 0x08df, 0x0204 }, { 0x08e0, 0x0382 },
		{ 0x08e1, 0x0204 }, { 0x08e4, 0x0384 },
	};

	b67_phy_rmw(wl, 0x0aee, 0x0003, 0x0002);
	b67_phy_rmw(wl, 0x0aee, 0x0010, 0x0010);
	b67_radio_rmw(wl, 0x4db, 0x0200, 0x0200);
	b67_phy_read(wl, 0x0adc);
	b67_phy_ac_rewrite(wl, 0x0aee);
	b67_radio_rmw(wl, 0x4b6, 0x0030, 0x0020);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa5, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa4, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa5, 0x010, 16, 7, b67_actab_45_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa4, 0x010, 16, 7, b67_actab_44_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa5, 0x020, 16, 13, b67_actab_45_020_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa4, 0x020, 16, 13, b67_actab_44_020_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x0cdc, 0x0398);
	b67_phy_write(wl, 0x0cdd, 0x3204);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x509, 16, 0x41cc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x054, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x506, 16, 0x63);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_read(wl, 0x0cdc);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_rmw(wl, 0x0cee, 0x0003, 0x0002);
	b67_phy_rmw(wl, 0x0cee, 0x0010, 0x0010);
	b67_radio_rmw(wl, 0x6db, 0x0200, 0x0200);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_ac_rewrite(wl, 0x0cee);
	b67_radio_rmw(wl, 0x6b6, 0x0030, 0x0020);
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dd);
	b67_phy_ac_rewrite(wl, 0x01aa);
	b67_phy_read(wl, 0x06e8);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x45, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x44, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x45, 0x010, 16, 7, b67_actab_45_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x44, 0x010, 16, 7, b67_actab_44_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x45, 0x020, 16, 13, b67_actab_45_020_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x44, 0x020, 16, 13, b67_actab_44_020_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x06dc, 0x0398);
	b67_phy_write(wl, 0x06dd, 0x3204);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0f9, 16, 0x41cc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x00c, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0f6, 16, 0x63);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, list2, ARRAY_SIZE(list2));
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dc);
	b67_phy_ac_rewrite(wl, 0x06ee);
	b67_phy_ac_rewrite(wl, 0x06ee);
	b67_radio_ac_rewrite(wl, 0x0db);
	b67_phy_read(wl, 0x06dc);
	b67_phy_ac_rewrite(wl, 0x06ee);
	b67_radio_ac_rewrite(wl, 0x0b6);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x65, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x64, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x65, 0x010, 16, 7, b67_actab_45_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x64, 0x010, 16, 7, b67_actab_44_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x65, 0x020, 16, 13, b67_actab_45_020_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x64, 0x020, 16, 13, b67_actab_44_020_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x08dc, 0x0398);
	b67_phy_write(wl, 0x08dd, 0x3204);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0fa, 16, 0x41cc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x024, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0f7, 16, 0x63);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, list3, ARRAY_SIZE(list3));
}

static void b67_phy_ac_s17(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	static const u16 list1[][2] = {
		{ 0x0ade, 0x0386 }, { 0x0adf, 0x0204 }, { 0x0ae0, 0x0382 },
		{ 0x0ae1, 0x0204 }, { 0x0ae4, 0x0384 }, { 0x0ae5, 0x0208 },
		{ 0x0ae2, 0x0384 }, { 0x0ae3, 0x0208 },
	};
	static const u16 list2[][2] = {
		{ 0x0cde, 0x0386 }, { 0x0cdf, 0x0204 }, { 0x0ce0, 0x0382 },
		{ 0x0ce1, 0x0204 }, { 0x0ce4, 0x0384 }, { 0x0ce5, 0x0208 },
		{ 0x0ce2, 0x0384 }, { 0x0ce3, 0x0208 },
	};

	b67_phy_write(wl, 0x08e5, 0x0208);
	b67_phy_write(wl, 0x08e2, 0x0384);
	b67_phy_write(wl, 0x08e3, 0x0208);
	b67_phy_read(wl, 0x08dc);
	b67_phy_read(wl, 0x08dc);
	b67_phy_read(wl, 0x08dc);
	b67_phy_read(wl, 0x08dc);
	b67_phy_read(wl, 0x08dc);
	b67_phy_ac_rewrite(wl, 0x08ee);
	b67_phy_ac_rewrite(wl, 0x08ee);
	b67_radio_ac_rewrite(wl, 0x2db);
	b67_phy_read(wl, 0x08dc);
	b67_phy_ac_rewrite(wl, 0x08ee);
	b67_radio_ac_rewrite(wl, 0x2b6);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x85, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x84, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x85, 0x010, 16, 7, b67_actab_45_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x84, 0x010, 16, 7, b67_actab_44_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x85, 0x020, 16, 13, b67_actab_45_020_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x84, 0x020, 16, 13, b67_actab_44_020_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x0adc, 0x0398);
	b67_phy_write(wl, 0x0add, 0x3204);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0fb, 16, 0x41cc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x03c, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0f8, 16, 0x63);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_read(wl, 0x0adc);
	b67_phy_read(wl, 0x0adc);
	b67_phy_read(wl, 0x0adc);
	b67_phy_read(wl, 0x0adc);
	b67_phy_read(wl, 0x0adc);
	b67_phy_ac_rewrite(wl, 0x0aee);
	b67_phy_ac_rewrite(wl, 0x0aee);
	b67_radio_ac_rewrite(wl, 0x4db);
	b67_phy_read(wl, 0x0adc);
	b67_phy_ac_rewrite(wl, 0x0aee);
	b67_radio_ac_rewrite(wl, 0x4b6);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa5, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa4, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa5, 0x010, 16, 7, b67_actab_45_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa4, 0x010, 16, 7, b67_actab_44_010_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa5, 0x020, 16, 13, b67_actab_45_020_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa4, 0x020, 16, 13, b67_actab_44_020_2);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x0cdc, 0x0398);
	b67_phy_write(wl, 0x0cdd, 0x3204);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x509, 16, 0x41cc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x054, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x506, 16, 0x63);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, list2, ARRAY_SIZE(list2));
	b67_phy_read(wl, 0x0cdc);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_ac_rewrite(wl, 0x0cee);
	b67_phy_ac_rewrite(wl, 0x0cee);
	b67_radio_ac_rewrite(wl, 0x6db);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_ac_rewrite(wl, 0x0cee);
	b67_radio_ac_rewrite(wl, 0x6b6);
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dd);
	b67_phy_ac_mac_check(wl);
	b67_phy_rmw(wl, 0x0324, 0x1600, 0x0000);
	b67_phy_rmw(wl, 0x0330, 0x1600, 0x0000);
	b67_phy_rmw(wl, 0x0321, 0x1600, 0x0000);
	b67_phy_rmw(wl, 0x032d, 0x1600, 0x0000);
	b67_phy_rmw(wl, 0x032a, 0x1600, 0x0000);
	b67_phy_rmw(wl, 0x0336, 0x1600, 0x0000);
	b67_phy_rmw(wl, 0x0327, 0x1600, 0x0000);
	b67_phy_rmw(wl, 0x0333, 0x1600, 0x0000);
	b67_phy_rmw(wl, 0x1140, 0x0002, 0x0002);
	b67_phy_rmw(wl, 0x1140, 0x0001, 0x0001);
	b67_phy_rmw(wl, 0x1156, 0x00c0, 0x0080);
	b67_phy_ac_rewrite(wl, 0x1141);
	b67_phy_ac_rewrite(wl, 0x1142);
	b67_phy_ac_rewrite(wl, 0x1143);
	b67_phy_rmw(wl, 0x1144, 0x007a, 0x0040);
	b67_phy_rmw(wl, 0x1144, 0x1a00, 0x1000);
	b67_phy_rmw(wl, 0x1145, 0x000a, 0x0008);
	b67_phy_rmw(wl, 0x1145, 0x3e00, 0x2200);
	b67_phy_rmw(wl, 0x1146, 0x007a, 0x0040);
	b67_phy_rmw(wl, 0x1146, 0x1a00, 0x1000);
	b67_phy_rmw(wl, 0x1147, 0x000a, 0x0008);
	b67_phy_rmw(wl, 0x1147, 0x3e00, 0x2200);
	b67_phy_ac_rewrite(wl, 0x1159);
	b67_phy_rmw(wl, 0x1153, 0x001a, 0x001a);
	b67_phy_rmw(wl, 0x125a, 0x0019, 0x0011);
	b67_phy_write(wl, 0x1244, 0x3344);
	b67_phy_write(wl, 0x1245, 0x262a);
}

static void b67_phy_ac_s18(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	static const u16 list1[] = {
		0x02d1, 0x02d1, 0x02d1, 0x02d1, 0x02d2, 0x02d2, 0x02d2, 0x02d2,
	};
	u16 co;

	b67_phy_write(wl, 0x1246, 0x3344);
	b67_phy_write(wl, 0x1247, 0x262a);
	b67_phy_ac_rewrite_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_mac_check(wl);
	b67_phy_set(wl, B67_PHY_AC_TBL_GATE, B67_PHY_AC_TBL_GATE_LOCK);
	for_each_core(co) {
		b67_phy_read(wl, 0x06ed + co);
		b67_phy_write(wl, 0x1720 + co, 0x000a);
		b67_phy_read(wl, 0x06ef + co);
		b67_phy_write(wl, 0x1721 + co, 0x0e0f);
		b67_phy_read(wl, 0x06ee + co);
		b67_phy_write(wl, 0x1722 + co, 0x0e12);
		b67_phy_read(wl, 0x06dc + co);
		b67_phy_write(wl, 0x1723 + co, 0x0398);
		b67_phy_read(wl, 0x06dd + co);
		b67_phy_write(wl, 0x1724 + co, 0x3204);
		b67_phy_read(wl, 0x06de + co);
		b67_phy_write(wl, 0x1725 + co, 0x0386);
		b67_phy_read(wl, 0x06df + co);
		b67_phy_write(wl, 0x1726 + co, 0x0204);
		b67_phy_read(wl, 0x06e0 + co);
		b67_phy_write(wl, 0x1727 + co, 0x0382);
		b67_phy_read(wl, 0x06e1 + co);
		b67_phy_write(wl, 0x1728 + co, 0x0204);
		b67_phy_read(wl, 0x06e2 + co);
		b67_phy_write(wl, 0x1729 + co, 0x0384);
		b67_phy_read(wl, 0x06e3 + co);
		b67_phy_write(wl, 0x172a + co, 0x0208);
		b67_phy_read(wl, 0x06e4 + co);
		b67_phy_write(wl, 0x172b + co, 0x0384);
		b67_phy_read(wl, 0x06e5 + co);
		b67_phy_write(wl, 0x172c + co, 0x0208);
		b67_phy_read(wl, 0x079b + co);
		b67_phy_write(wl, 0x172d + co, 0x0004);
		b67_phy_read(wl, 0x06fe + co);
		b67_phy_write(wl, 0x172e + co, 0x6400);
		b67_phy_read(wl, 0x06e8 + co);
		b67_phy_write(wl, 0x172f + co, 0x649f);
		b67_phy_read(wl, 0x06d0 + co);
		b67_phy_write(wl, 0x1730 + co, 0x0e0e);
		b67_phy_read(wl, 0x06d1 + co);
		b67_phy_write(wl, 0x1731 + co, 0x1717);
		b67_phy_read(wl, 0x06d3 + co);
		b67_phy_write(wl, 0x1732 + co, 0x1717);
		b67_phy_read(wl, 0x06d7 + co);
		b67_phy_write(wl, 0x1733 + co, 0x1717);
		b67_phy_read(wl, 0x06ea + co);
		b67_phy_write(wl, 0x1734 + co, 0xa30e);
		b67_phy_read(wl, 0x06f2 + co);
		b67_phy_write(wl, 0x1735 + co, 0x0000);
		b67_phy_read(wl, 0x06f0 + co);
		b67_phy_write(wl, 0x1736 + co, 0x0000);
		b67_phy_read(wl, 0x06e6 + co);
		b67_phy_write(wl, 0x1737 + co, 0x0018);
	}
	b67_actab_peek(wl, 0x15, 0x000, 16, 7);
	b67_actab_write_bulk(wl, 0x39, 0x000, 16, 7, b67_actab_39_000);
	b67_actab_peek(wl, 0x15, 0x008, 16, 7);
	b67_actab_write_bulk(wl, 0x39, 0x008, 16, 7, b67_actab_39_008);
	b67_actab_peek(wl, 0x15, 0x010, 16, 7);
	b67_actab_write_bulk(wl, 0x39, 0x010, 16, 7, b67_actab_15_010);
	b67_actab_peek(wl, 0x15, 0x018, 16, 7);
	b67_actab_write_bulk(wl, 0x39, 0x018, 16, 7, b67_actab_39_018);
	b67_actab_peek(wl, 0x15, 0x020, 16, 7);
	b67_actab_write_bulk(wl, 0x39, 0x020, 16, 7, b67_actab_39_008);
	b67_actab_peek(wl, 0x15, 0x028, 16, 7);
	b67_actab_write_bulk(wl, 0x39, 0x028, 16, 7, b67_actab_15_010);
	b67_actab_peek(wl, 0x15, 0x030, 16, 7);
	b67_actab_write_bulk(wl, 0x39, 0x030, 16, 7, b67_actab_39_030);
	b67_actab_peek(wl, 0x15, 0x038, 16, 7);
	b67_actab_write_bulk(wl, 0x39, 0x038, 16, 7, b67_actab_39_008);
	b67_actab_peek(wl, 0x15, 0x040, 16, 7);
	b67_actab_write_bulk(wl, 0x39, 0x040, 16, 7, b67_actab_15_010);
	b67_actab_peek(wl, 0x15, 0x048, 16, 7);
	b67_actab_write_bulk(wl, 0x39, 0x048, 16, 7, b67_actab_39_048);
	b67_actab_peek(wl, 0x15, 0x050, 16, 7);
	b67_actab_write_bulk(wl, 0x39, 0x050, 16, 7, b67_actab_39_008);
	b67_actab_peek(wl, 0x15, 0x058, 16, 7);
	b67_actab_write_bulk(wl, 0x39, 0x058, 16, 7, b67_actab_15_010);
	b67_actab_peek(wl, 0x44, 0x000, 16, 119);
	b67_actab_write_bulk(wl, 0x145, 0x000, 16, 119, b67_actab_145_000);
	b67_actab_peek(wl, 0x64, 0x000, 16, 119);
	b67_actab_write_bulk(wl, 0x165, 0x000, 16, 119, b67_actab_165_000);
	b67_actab_peek(wl, 0x84, 0x000, 16, 119);
	b67_actab_write_bulk(wl, 0x185, 0x000, 16, 119, b67_actab_185_000);
	b67_actab_peek(wl, 0xa4, 0x000, 16, 119);
	b67_actab_write_bulk(wl, 0x1a5, 0x000, 16, 119, b67_actab_1a5_000);
	b67_actab_peek(wl, 0x45, 0x000, 16, 119);
	b67_actab_write_bulk(wl, 0x146, 0x000, 16, 119, b67_actab_146_000);
	b67_actab_peek(wl, 0x65, 0x000, 16, 119);
	b67_actab_write_bulk(wl, 0x166, 0x000, 16, 119, b67_actab_146_000);
	b67_actab_peek(wl, 0x85, 0x000, 16, 119);
	b67_actab_write_bulk(wl, 0x186, 0x000, 16, 119, b67_actab_146_000);
	b67_actab_peek(wl, 0xa5, 0x000, 16, 119);
	b67_actab_write_bulk(wl, 0x1a6, 0x000, 16, 119, b67_actab_146_000);
	b67_actab_peek(wl, 0x5e, 0x000, 16, 105);
	b67_actab_write_bulk(wl, 0x144, 0x000, 16, 105, b67_actab_144_000);
	b67_actab_peek(wl, 0x7e, 0x000, 16, 105);
	b67_actab_write_bulk(wl, 0x164, 0x000, 16, 105, b67_actab_144_000);
	b67_actab_peek(wl, 0x9e, 0x000, 16, 105);
	b67_actab_write_bulk(wl, 0x184, 0x000, 16, 105, b67_actab_144_000);
	b67_actab_peek(wl, 0xbe, 0x000, 16, 105);
	b67_actab_write_bulk(wl, 0x1a4, 0x000, 16, 105, b67_actab_144_000);
	b67_actab_peek(wl, 0x46, 0x000, 32, 22);
	b67_actab_write_bulk(wl, 0x147, 0x000, 32, 22, b67_actab_147_000);
	b67_actab_peek(wl, 0x66, 0x000, 32, 22);
	b67_actab_write_bulk(wl, 0x167, 0x000, 32, 22, b67_actab_167_000);
	b67_actab_peek(wl, 0x86, 0x000, 32, 22);
	b67_actab_write_bulk(wl, 0x187, 0x000, 32, 22, b67_actab_187_000);
	b67_actab_peek(wl, 0xa6, 0x000, 32, 22);
	b67_actab_write_bulk(wl, 0x1a7, 0x000, 32, 22, b67_actab_1a7_000);
	b67_actab_peek(wl, 0x7f, 0x000, 32, 9);
	b67_actab_write_bulk(wl, 0x148, 0x000, 32, 9, b67_actab_148_000);
	b67_actab_peek(wl, 0x9f, 0x000, 32, 9);
	b67_actab_write_bulk(wl, 0x168, 0x000, 32, 9, b67_actab_148_000);
	b67_actab_peek(wl, 0xbf, 0x000, 32, 9);
	b67_actab_write_bulk(wl, 0x188, 0x000, 32, 9, b67_actab_148_000);
	b67_actab_peek(wl, 0xdf, 0x000, 32, 9);
	b67_actab_write_bulk(wl, 0x1a8, 0x000, 32, 9, b67_actab_148_000);
	b67_phy_ac_tbl_unlock(wl);
}

static void b67_phy_ac_s19(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_phy_ac_mac_check(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x5e, 0x010, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x5e, 0x050, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x7e, 0x010, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x7e, 0x050, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x9e, 0x010, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x9e, 0x050, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xbe, 0x010, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xbe, 0x050, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x5e, 0x010, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x5e, 0x050, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x7e, 0x010, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x7e, 0x050, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x9e, 0x010, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x9e, 0x050, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xbe, 0x010, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xbe, 0x050, 16, 7, b67_actab_5e_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_cells(wl, 0x15, 0x008, 16, 6, b67_actab_15_008);
	b67_phy_rmw(wl, 0x0730, 0x0018, 0x0010);
	b67_actab_write_cells(wl, 0x15, 0x020, 16, 6, b67_actab_15_008);
	b67_phy_rmw(wl, 0x0930, 0x0018, 0x0010);
	b67_actab_write_cells(wl, 0x15, 0x038, 16, 6, b67_actab_15_008);
	b67_phy_rmw(wl, 0x0b30, 0x0018, 0x0010);
	b67_actab_write_cells(wl, 0x15, 0x050, 16, 6, b67_actab_15_008);
	b67_phy_rmw(wl, 0x0d30, 0x0018, 0x0010);
	b67_actab_write_bulk(wl, 0x44, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x45, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0x64, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x65, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0x84, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0x85, 0x008, 16, 6, b67_actab_45_008);
	b67_actab_write_bulk(wl, 0xa4, 0x008, 16, 6, b67_actab_44_008);
	b67_actab_write_bulk(wl, 0xa5, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_cells(wl, 0x15, 0x008, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0730);
	b67_actab_write_cells(wl, 0x15, 0x020, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0930);
	b67_actab_write_cells(wl, 0x15, 0x038, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0b30);
	b67_actab_write_cells(wl, 0x15, 0x050, 16, 6, b67_actab_15_008);
	b67_phy_ac_rewrite(wl, 0x0d30);
	b67_actab_write_bulk(wl, 0x44, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x45, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0x64, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x65, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0x84, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0x85, 0x010, 16, 7, b67_actab_45_010);
	b67_actab_write_bulk(wl, 0xa4, 0x010, 16, 7, b67_actab_44_010);
	b67_actab_write_bulk(wl, 0xa5, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk(wl, 0x44, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0x45, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x64, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0x65, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x84, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0x85, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xa4, 0x020, 16, 13, b67_actab_44_020);
	b67_actab_write_bulk(wl, 0xa5, 0x020, 16, 13, b67_actab_45_020);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
}

static void b67_phy_ac_s20(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	static const u16 list1[][2] = {
		{ 0x06de, 0x00a8 }, { 0x06df, 0x0204 }, { 0x06e0, 0x00a4 },
		{ 0x06e1, 0x0204 }, { 0x06e4, 0x0028 }, { 0x06e5, 0x0208 },
		{ 0x06e2, 0x0028 }, { 0x06e3, 0x0208 },
	};
	static const u16 list2[][2] = {
		{ 0x08de, 0x00a8 }, { 0x08df, 0x0204 }, { 0x08e0, 0x00a4 },
		{ 0x08e1, 0x0204 }, { 0x08e4, 0x0028 }, { 0x08e5, 0x0208 },
		{ 0x08e2, 0x0028 }, { 0x08e3, 0x0208 },
	};
	static const u16 list3[][2] = {
		{ 0x0ade, 0x00a8 }, { 0x0adf, 0x0204 }, { 0x0ae0, 0x00a4 },
		{ 0x0ae1, 0x0204 }, { 0x0ae4, 0x0028 }, { 0x0ae5, 0x0208 },
		{ 0x0ae2, 0x0028 }, { 0x0ae3, 0x0208 },
	};

	b67_phy_ac_rewrite(wl, 0x01aa);
	b67_phy_read(wl, 0x06e8);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x45, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x44, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x45, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x44, 0x010, 16, 7, b67_actab_44_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x45, 0x020, 16, 13, b67_actab_45_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x44, 0x020, 16, 13, b67_actab_44_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x06dc, 0x03a8);
	b67_phy_write(wl, 0x06dd, 0x1204);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0f9, 16, 0x41d4);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x00c, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0f6, 16, 0x61);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dc);
	b67_phy_ac_rewrite(wl, 0x06ee);
	b67_phy_ac_rewrite(wl, 0x06ee);
	b67_radio_ac_rewrite(wl, 0x0db);
	b67_phy_read(wl, 0x06dc);
	b67_phy_ac_rewrite(wl, 0x06ee);
	b67_radio_rmw(wl, 0x0b6, 0x0030, 0x0010);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x65, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x64, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x65, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x64, 0x010, 16, 7, b67_actab_44_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x65, 0x020, 16, 13, b67_actab_45_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x64, 0x020, 16, 13, b67_actab_44_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x08dc, 0x03a8);
	b67_phy_write(wl, 0x08dd, 0x1204);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0fa, 16, 0x41d4);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x024, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0f7, 16, 0x61);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, list2, ARRAY_SIZE(list2));
	b67_phy_read(wl, 0x08dc);
	b67_phy_read(wl, 0x08dc);
	b67_phy_read(wl, 0x08dc);
	b67_phy_read(wl, 0x08dc);
	b67_phy_read(wl, 0x08dc);
	b67_phy_ac_rewrite(wl, 0x08ee);
	b67_phy_ac_rewrite(wl, 0x08ee);
	b67_radio_ac_rewrite(wl, 0x2db);
	b67_phy_read(wl, 0x08dc);
	b67_phy_ac_rewrite(wl, 0x08ee);
	b67_radio_rmw(wl, 0x2b6, 0x0030, 0x0010);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x85, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x84, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x85, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x84, 0x010, 16, 7, b67_actab_44_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x85, 0x020, 16, 13, b67_actab_45_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x84, 0x020, 16, 13, b67_actab_44_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x0adc, 0x03a8);
	b67_phy_write(wl, 0x0add, 0x1204);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0fb, 16, 0x41d4);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x03c, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0f8, 16, 0x61);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, list3, ARRAY_SIZE(list3));
	b67_phy_read(wl, 0x0adc);
	b67_phy_read(wl, 0x0adc);
	b67_phy_read(wl, 0x0adc);
	b67_phy_read(wl, 0x0adc);
	b67_phy_read(wl, 0x0adc);
}

static void b67_phy_ac_s21(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	static const u16 list1[][2] = {
		{ 0x0cde, 0x00a8 }, { 0x0cdf, 0x0204 }, { 0x0ce0, 0x00a4 },
		{ 0x0ce1, 0x0204 }, { 0x0ce4, 0x0028 }, { 0x0ce5, 0x0208 },
		{ 0x0ce2, 0x0028 }, { 0x0ce3, 0x0208 },
	};
	static const u16 list2[][2] = {
		{ 0x06de, 0x00a8 }, { 0x06df, 0x0204 }, { 0x06e0, 0x00a4 },
		{ 0x06e1, 0x0204 }, { 0x06e4, 0x0028 }, { 0x06e5, 0x0208 },
		{ 0x06e2, 0x0028 }, { 0x06e3, 0x0208 },
	};
	static const u16 list3[][2] = {
		{ 0x08de, 0x00a8 }, { 0x08df, 0x0204 }, { 0x08e0, 0x00a4 },
		{ 0x08e1, 0x0204 }, { 0x08e4, 0x0028 },
	};

	b67_phy_ac_rewrite(wl, 0x0aee);
	b67_phy_ac_rewrite(wl, 0x0aee);
	b67_radio_ac_rewrite(wl, 0x4db);
	b67_phy_read(wl, 0x0adc);
	b67_phy_ac_rewrite(wl, 0x0aee);
	b67_radio_rmw(wl, 0x4b6, 0x0030, 0x0010);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa5, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa4, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa5, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa4, 0x010, 16, 7, b67_actab_44_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa5, 0x020, 16, 13, b67_actab_45_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa4, 0x020, 16, 13, b67_actab_44_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x0cdc, 0x03a8);
	b67_phy_write(wl, 0x0cdd, 0x1204);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x509, 16, 0x41d4);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x054, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x506, 16, 0x61);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_read(wl, 0x0cdc);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_ac_rewrite(wl, 0x0cee);
	b67_phy_ac_rewrite(wl, 0x0cee);
	b67_radio_ac_rewrite(wl, 0x6db);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_ac_rewrite(wl, 0x0cee);
	b67_radio_rmw(wl, 0x6b6, 0x0030, 0x0010);
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dd);
	b67_phy_ac_rewrite(wl, 0x01aa);
	b67_phy_read(wl, 0x06e8);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x45, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x44, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x45, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x44, 0x010, 16, 7, b67_actab_44_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x45, 0x020, 16, 13, b67_actab_45_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x44, 0x020, 16, 13, b67_actab_44_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x06dc, 0x03a8);
	b67_phy_write(wl, 0x06dd, 0x1204);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0f9, 16, 0x41d4);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x00c, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0f6, 16, 0x61);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, list2, ARRAY_SIZE(list2));
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dc);
	b67_phy_ac_rewrite(wl, 0x06ee);
	b67_phy_ac_rewrite(wl, 0x06ee);
	b67_radio_ac_rewrite(wl, 0x0db);
	b67_phy_read(wl, 0x06dc);
	b67_phy_ac_rewrite(wl, 0x06ee);
	b67_radio_ac_rewrite(wl, 0x0b6);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x65, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x64, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x65, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x64, 0x010, 16, 7, b67_actab_44_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x65, 0x020, 16, 13, b67_actab_45_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x64, 0x020, 16, 13, b67_actab_44_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x08dc, 0x03a8);
	b67_phy_write(wl, 0x08dd, 0x1204);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0fa, 16, 0x41d4);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x024, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0f7, 16, 0x61);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, list3, ARRAY_SIZE(list3));
}

static void b67_phy_ac_s22(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	static const u16 list1[][2] = {
		{ 0x0ade, 0x00a8 }, { 0x0adf, 0x0204 }, { 0x0ae0, 0x00a4 },
		{ 0x0ae1, 0x0204 }, { 0x0ae4, 0x0028 }, { 0x0ae5, 0x0208 },
		{ 0x0ae2, 0x0028 }, { 0x0ae3, 0x0208 },
	};
	static const u16 list2[][2] = {
		{ 0x0cde, 0x00a8 }, { 0x0cdf, 0x0204 }, { 0x0ce0, 0x00a4 },
		{ 0x0ce1, 0x0204 }, { 0x0ce4, 0x0028 }, { 0x0ce5, 0x0208 },
		{ 0x0ce2, 0x0028 }, { 0x0ce3, 0x0208 },
	};
	static const u16 list3[] = {
		0x0324, 0x0330, 0x0321, 0x032d, 0x032a, 0x0336, 0x0327, 0x0333,
		0x1140, 0x1140, 0x1156, 0x1141, 0x1142, 0x1143, 0x1144, 0x1144,
		0x1145, 0x1145, 0x1146, 0x1146, 0x1147, 0x1147, 0x1159, 0x1153,
		0x125a,
	};

	b67_phy_write(wl, 0x08e5, 0x0208);
	b67_phy_write(wl, 0x08e2, 0x0028);
	b67_phy_write(wl, 0x08e3, 0x0208);
	b67_phy_read(wl, 0x08dc);
	b67_phy_read(wl, 0x08dc);
	b67_phy_read(wl, 0x08dc);
	b67_phy_read(wl, 0x08dc);
	b67_phy_read(wl, 0x08dc);
	b67_phy_ac_rewrite(wl, 0x08ee);
	b67_phy_ac_rewrite(wl, 0x08ee);
	b67_radio_ac_rewrite(wl, 0x2db);
	b67_phy_read(wl, 0x08dc);
	b67_phy_ac_rewrite(wl, 0x08ee);
	b67_radio_ac_rewrite(wl, 0x2b6);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x85, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x84, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x85, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x84, 0x010, 16, 7, b67_actab_44_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x85, 0x020, 16, 13, b67_actab_45_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x84, 0x020, 16, 13, b67_actab_44_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x0adc, 0x03a8);
	b67_phy_write(wl, 0x0add, 0x1204);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0fb, 16, 0x41d4);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x03c, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x0f8, 16, 0x61);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_read(wl, 0x0adc);
	b67_phy_read(wl, 0x0adc);
	b67_phy_read(wl, 0x0adc);
	b67_phy_read(wl, 0x0adc);
	b67_phy_read(wl, 0x0adc);
	b67_phy_ac_rewrite(wl, 0x0aee);
	b67_phy_ac_rewrite(wl, 0x0aee);
	b67_radio_ac_rewrite(wl, 0x4db);
	b67_phy_read(wl, 0x0adc);
	b67_phy_ac_rewrite(wl, 0x0aee);
	b67_radio_ac_rewrite(wl, 0x4b6);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa5, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa4, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa5, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa4, 0x010, 16, 7, b67_actab_44_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa5, 0x020, 16, 13, b67_actab_45_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa4, 0x020, 16, 13, b67_actab_44_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_write(wl, 0x0cdc, 0x03a8);
	b67_phy_write(wl, 0x0cdd, 0x1204);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x509, 16, 0x41d4);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x054, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x07, 0x506, 16, 0x61);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, list2, ARRAY_SIZE(list2));
	b67_phy_read(wl, 0x0cdc);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_ac_rewrite(wl, 0x0cee);
	b67_phy_ac_rewrite(wl, 0x0cee);
	b67_radio_ac_rewrite(wl, 0x6db);
	b67_phy_read(wl, 0x0cdc);
	b67_phy_ac_rewrite(wl, 0x0cee);
	b67_radio_ac_rewrite(wl, 0x6b6);
	b67_phy_read(wl, 0x06dc);
	b67_phy_read(wl, 0x06dd);
	b67_phy_ac_mac_check(wl);
	b67_phy_ac_rewrite_list(wl, 0, list3, ARRAY_SIZE(list3));
	b67_phy_write(wl, 0x1244, 0x3344);
	b67_phy_write(wl, 0x1245, 0x262a);
}

static void b67_phy_ac_s23(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	static const u16 list1[] = {
		0x02d1, 0x02d1, 0x02d1, 0x02d1, 0x02d2, 0x02d2, 0x02d2, 0x02d2,
	};
	static const u16 list2[] = {
		0x96a, 0x03c, 0x8ae, 0x8ae, 0x23c, 0x8ae, 0x8ae, 0x43c, 0x8ae,
		0x8ae, 0x63c, 0x8ae, 0x8ae, 0x803,
	};

	b67_phy_write(wl, 0x1246, 0x3344);
	b67_phy_write(wl, 0x1247, 0x262a);
	b67_phy_ac_rewrite_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_mac_check(wl);
	b67_phy_set(wl, B67_PHY_AC_TBL_GATE, B67_PHY_AC_TBL_GATE_LOCK);
	b67_phy_ac_tbl_unlock(wl);
	b67_radio_read(wl, 0x94e);
	b67_radio_ac_rewrite_list(wl, 0, list2, ARRAY_SIZE(list2));
}

static void b67_phy_ac_i11(struct b67_wl *wl)
{
	static const u16 list1[] = {
		0x0e0, 0x0e0, 0x0eb, 0x0e0, 0x0e9,
	};
	static const u16 list2[][2] = {
		{ 0x0fb, 0x00ff }, { 0x0fc, 0x00ff }, { 0x0fd, 0x00ff },
		{ 0x0fe, 0x00ff }, { 0x0ff, 0x00c0 }, { 0x100, 0x00ff },
		{ 0x101, 0x00ff }, { 0x102, 0x00ff }, { 0x103, 0x00b7 },
		{ 0x104, 0x00b5 }, { 0x105, 0x0097 }, { 0x106, 0x0081 },
		{ 0x107, 0x00e5 }, { 0x108, 0x0000 }, { 0x109, 0x0000 },
		{ 0x10a, 0x0000 }, { 0x10b, 0x0000 }, { 0x10c, 0x0000 },
		{ 0x10d, 0x0014 }, { 0x10e, 0x001d }, { 0x10f, 0x0028 },
		{ 0x110, 0x0034 }, { 0x111, 0x0034 }, { 0x112, 0x0034 },
		{ 0x113, 0x0034 }, { 0x114, 0x001d }, { 0x115, 0x0000 },
		{ 0x116, 0x0000 }, { 0x117, 0x0000 }, { 0x118, 0x0000 },
		{ 0x119, 0x0000 }, { 0x11a, 0x0020 }, { 0x11b, 0x0020 },
		{ 0x11c, 0x0020 }, { 0x11d, 0x0020 }, { 0x11e, 0x0020 },
		{ 0x11f, 0x0020 }, { 0x120, 0x0020 }, { 0x121, 0x0020 },
		{ 0x122, 0x0000 }, { 0x123, 0x0000 }, { 0x124, 0x0000 },
		{ 0x125, 0x0000 }, { 0x126, 0x0000 }, { 0x127, 0x0040 },
		{ 0x128, 0x0040 }, { 0x129, 0x0040 }, { 0x12a, 0x0040 },
		{ 0x12b, 0x005b }, { 0x12c, 0x006c }, { 0x12d, 0x0080 },
		{ 0x12e, 0x0080 }, { 0x12f, 0x0000 }, { 0x130, 0x0000 },
		{ 0x131, 0x0000 }, { 0x132, 0x0000 }, { 0x133, 0x0000 },
		{ 0x134, 0x00b5 }, { 0x135, 0x0080 }, { 0x136, 0x005a },
		{ 0x137, 0x0040 }, { 0x138, 0x002d }, { 0x139, 0x0020 },
		{ 0x13a, 0x0017 }, { 0x13b, 0x0000 }, { 0x13c, 0x0100 },
		{ 0x13d, 0x00b5 }, { 0x13e, 0x0080 }, { 0x13f, 0x005b },
		{ 0x140, 0x0040 }, { 0x141, 0x0000 }, { 0x142, 0x0000 },
		{ 0x143, 0x0000 }, { 0x144, 0x0000 }, { 0x145, 0x0000 },
		{ 0x146, 0x0000 }, { 0x147, 0x0000 }, { 0x148, 0x0080 },
		{ 0x149, 0x001f }, { 0x14a, 0x1fe0 }, { 0x14b, 0xf500 },
		{ 0x14c, 0x00ff },
	};
	static const u16 list3[] = {
		0x2e0, 0x2e0, 0x2eb, 0x2e0, 0x2e9,
	};
	static const u16 list4[][2] = {
		{ 0x2fb, 0x00ff }, { 0x2fc, 0x00ff }, { 0x2fd, 0x00ff },
		{ 0x2fe, 0x00ff }, { 0x2ff, 0x00c0 }, { 0x300, 0x00ff },
		{ 0x301, 0x00ff }, { 0x302, 0x00ff }, { 0x303, 0x00b7 },
		{ 0x304, 0x00b5 }, { 0x305, 0x0097 }, { 0x306, 0x0081 },
		{ 0x307, 0x00e5 }, { 0x308, 0x0000 }, { 0x309, 0x0000 },
		{ 0x30a, 0x0000 }, { 0x30b, 0x0000 }, { 0x30c, 0x0000 },
		{ 0x30d, 0x0014 }, { 0x30e, 0x001d }, { 0x30f, 0x0028 },
		{ 0x310, 0x0034 }, { 0x311, 0x0034 }, { 0x312, 0x0034 },
		{ 0x313, 0x0034 }, { 0x314, 0x001d }, { 0x315, 0x0000 },
		{ 0x316, 0x0000 }, { 0x317, 0x0000 }, { 0x318, 0x0000 },
		{ 0x319, 0x0000 }, { 0x31a, 0x0020 }, { 0x31b, 0x0020 },
		{ 0x31c, 0x0020 }, { 0x31d, 0x0020 }, { 0x31e, 0x0020 },
		{ 0x31f, 0x0020 }, { 0x320, 0x0020 }, { 0x321, 0x0020 },
		{ 0x322, 0x0000 }, { 0x323, 0x0000 }, { 0x324, 0x0000 },
		{ 0x325, 0x0000 }, { 0x326, 0x0000 }, { 0x327, 0x0040 },
		{ 0x328, 0x0040 }, { 0x329, 0x0040 }, { 0x32a, 0x0040 },
		{ 0x32b, 0x005b }, { 0x32c, 0x006c }, { 0x32d, 0x0080 },
		{ 0x32e, 0x0080 }, { 0x32f, 0x0000 }, { 0x330, 0x0000 },
		{ 0x331, 0x0000 }, { 0x332, 0x0000 }, { 0x333, 0x0000 },
		{ 0x334, 0x00b5 }, { 0x335, 0x0080 }, { 0x336, 0x005a },
		{ 0x337, 0x0040 }, { 0x338, 0x002d }, { 0x339, 0x0020 },
		{ 0x33a, 0x0017 }, { 0x33b, 0x0000 }, { 0x33c, 0x0100 },
		{ 0x33d, 0x00b5 }, { 0x33e, 0x0080 }, { 0x33f, 0x005b },
		{ 0x340, 0x0040 }, { 0x341, 0x0000 }, { 0x342, 0x0000 },
		{ 0x343, 0x0000 }, { 0x344, 0x0000 }, { 0x345, 0x0000 },
		{ 0x346, 0x0000 }, { 0x347, 0x0000 }, { 0x348, 0x0080 },
		{ 0x349, 0x001f }, { 0x34a, 0x1fe0 }, { 0x34b, 0xf500 },
		{ 0x34c, 0x00ff },
	};
	static const u16 list5[] = {
		0x4e0, 0x4e0, 0x4eb, 0x4e0, 0x4e9,
	};
	static const u16 list6[][2] = {
		{ 0x4fb, 0x00ff }, { 0x4fc, 0x00ff }, { 0x4fd, 0x00ff },
		{ 0x4fe, 0x00ff }, { 0x4ff, 0x00c0 }, { 0x500, 0x00ff },
		{ 0x501, 0x00ff }, { 0x502, 0x00ff }, { 0x503, 0x00b7 },
		{ 0x504, 0x00b5 }, { 0x505, 0x0097 }, { 0x506, 0x0081 },
		{ 0x507, 0x00e5 }, { 0x508, 0x0000 }, { 0x509, 0x0000 },
		{ 0x50a, 0x0000 }, { 0x50b, 0x0000 }, { 0x50c, 0x0000 },
		{ 0x50d, 0x0014 }, { 0x50e, 0x001d }, { 0x50f, 0x0028 },
		{ 0x510, 0x0034 }, { 0x511, 0x0034 }, { 0x512, 0x0034 },
		{ 0x513, 0x0034 }, { 0x514, 0x001d }, { 0x515, 0x0000 },
		{ 0x516, 0x0000 }, { 0x517, 0x0000 }, { 0x518, 0x0000 },
		{ 0x519, 0x0000 }, { 0x51a, 0x0020 }, { 0x51b, 0x0020 },
		{ 0x51c, 0x0020 }, { 0x51d, 0x0020 }, { 0x51e, 0x0020 },
		{ 0x51f, 0x0020 }, { 0x520, 0x0020 }, { 0x521, 0x0020 },
		{ 0x522, 0x0000 }, { 0x523, 0x0000 }, { 0x524, 0x0000 },
		{ 0x525, 0x0000 }, { 0x526, 0x0000 }, { 0x527, 0x0040 },
		{ 0x528, 0x0040 }, { 0x529, 0x0040 }, { 0x52a, 0x0040 },
		{ 0x52b, 0x005b }, { 0x52c, 0x006c }, { 0x52d, 0x0080 },
		{ 0x52e, 0x0080 }, { 0x52f, 0x0000 }, { 0x530, 0x0000 },
		{ 0x531, 0x0000 }, { 0x532, 0x0000 }, { 0x533, 0x0000 },
		{ 0x534, 0x00b5 }, { 0x535, 0x0080 }, { 0x536, 0x005a },
		{ 0x537, 0x0040 }, { 0x538, 0x002d }, { 0x539, 0x0020 },
		{ 0x53a, 0x0017 }, { 0x53b, 0x0000 }, { 0x53c, 0x0100 },
		{ 0x53d, 0x00b5 }, { 0x53e, 0x0080 }, { 0x53f, 0x005b },
		{ 0x540, 0x0040 }, { 0x541, 0x0000 }, { 0x542, 0x0000 },
		{ 0x543, 0x0000 }, { 0x544, 0x0000 }, { 0x545, 0x0000 },
		{ 0x546, 0x0000 }, { 0x547, 0x0000 }, { 0x548, 0x0080 },
		{ 0x549, 0x001f }, { 0x54a, 0x1fe0 }, { 0x54b, 0xf500 },
		{ 0x54c, 0x00ff },
	};
	static const u16 list7[] = {
		0x6e0, 0x6e0, 0x6eb, 0x6e0, 0x6e9,
	};
	static const u16 list8[][2] = {
		{ 0x6fb, 0x00ff }, { 0x6fc, 0x00ff }, { 0x6fd, 0x00ff },
		{ 0x6fe, 0x00ff }, { 0x6ff, 0x00c0 }, { 0x700, 0x00ff },
		{ 0x701, 0x00ff }, { 0x702, 0x00ff }, { 0x703, 0x00b7 },
		{ 0x704, 0x00b5 }, { 0x705, 0x0097 }, { 0x706, 0x0081 },
		{ 0x707, 0x00e5 }, { 0x708, 0x0000 }, { 0x709, 0x0000 },
		{ 0x70a, 0x0000 }, { 0x70b, 0x0000 }, { 0x70c, 0x0000 },
		{ 0x70d, 0x0014 }, { 0x70e, 0x001d }, { 0x70f, 0x0028 },
		{ 0x710, 0x0034 }, { 0x711, 0x0034 }, { 0x712, 0x0034 },
		{ 0x713, 0x0034 }, { 0x714, 0x001d }, { 0x715, 0x0000 },
		{ 0x716, 0x0000 }, { 0x717, 0x0000 }, { 0x718, 0x0000 },
		{ 0x719, 0x0000 }, { 0x71a, 0x0020 }, { 0x71b, 0x0020 },
		{ 0x71c, 0x0020 }, { 0x71d, 0x0020 }, { 0x71e, 0x0020 },
		{ 0x71f, 0x0020 }, { 0x720, 0x0020 }, { 0x721, 0x0020 },
		{ 0x722, 0x0000 }, { 0x723, 0x0000 }, { 0x724, 0x0000 },
		{ 0x725, 0x0000 }, { 0x726, 0x0000 }, { 0x727, 0x0040 },
		{ 0x728, 0x0040 }, { 0x729, 0x0040 }, { 0x72a, 0x0040 },
		{ 0x72b, 0x005b }, { 0x72c, 0x006c }, { 0x72d, 0x0080 },
		{ 0x72e, 0x0080 }, { 0x72f, 0x0000 }, { 0x730, 0x0000 },
		{ 0x731, 0x0000 }, { 0x732, 0x0000 }, { 0x733, 0x0000 },
		{ 0x734, 0x00b5 }, { 0x735, 0x0080 }, { 0x736, 0x005a },
		{ 0x737, 0x0040 }, { 0x738, 0x002d }, { 0x739, 0x0020 },
		{ 0x73a, 0x0017 }, { 0x73b, 0x0000 }, { 0x73c, 0x0100 },
		{ 0x73d, 0x00b5 }, { 0x73e, 0x0080 }, { 0x73f, 0x005b },
		{ 0x740, 0x0040 }, { 0x741, 0x0000 }, { 0x742, 0x0000 },
		{ 0x743, 0x0000 }, { 0x744, 0x0000 }, { 0x745, 0x0000 },
		{ 0x746, 0x0000 }, { 0x747, 0x0000 }, { 0x748, 0x0080 },
		{ 0x749, 0x001f }, { 0x74a, 0x1fe0 }, { 0x74b, 0xf500 },
		{ 0x74c, 0x00ff },
	};

	b67_phy_ac_reset_cca(wl);
	b67_radio_ac_rewrite_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_radio_rmw(wl, 0x0ee, 0x0100, 0x0000);
	b67_radio_rmw(wl, 0x0f2, 0x0400, 0x0400);
	b67_radio_rmw(wl, 0x0e5, 0x0031, 0x0010);
	b67_radio_rmw(wl, 0x0e5, 0x1800, 0x0800);
	b67_radio_rmw(wl, 0x0e6, 0x0018, 0x0008);
	b67_radio_rmw(wl, 0x0e6, 0x1800, 0x0800);
	b67_radio_ac_rewrite(wl, 0x0e7);
	b67_radio_ac_rewrite(wl, 0x0e8);
	b67_radio_ac_rewrite(wl, 0x0e8);
	b67_radio_rmw(wl, 0x0e1, 0x0036, 0x0010);
	b67_radio_rmw(wl, 0x0e2, 0x001f, 0x0001);
	b67_radio_rmw(wl, 0x0e2, 0x1e80, 0x0a80);
	b67_radio_rmw(wl, 0x0e3, 0x0031, 0x0010);
	b67_radio_rmw(wl, 0x0ec, 0x001f, 0x0009);
	b67_radio_rmw(wl, 0x0ec, 0x0e80, 0x0480);
	b67_radio_rmw(wl, 0x0ed, 0x0004, 0x0000);
	b67_radio_rmw(wl, 0x0ed, 0x0180, 0x0100);
	b67_radio_rmw(wl, 0x0e4, 0x0fc0, 0x0a80);
	b67_radio_rmw(wl, 0x0e7, 0x01a8, 0x0108);
	b67_radio_rmw(wl, 0x0e3, 0x1b00, 0x0b00);
	b67_radio_rmw(wl, 0x0ef, 0x0002, 0x0002);
	b67_radio_rmw(wl, 0x0ef, 0x0060, 0x0020);
	b67_radio_ac_write_list(wl, 0, list2, ARRAY_SIZE(list2));
	b67_radio_ac_rewrite_list(wl, 0, list3, ARRAY_SIZE(list3));
	b67_radio_rmw(wl, 0x2ee, 0x0100, 0x0000);
	b67_radio_rmw(wl, 0x2f2, 0x0400, 0x0400);
	b67_radio_rmw(wl, 0x2e5, 0x0031, 0x0010);
	b67_radio_rmw(wl, 0x2e5, 0x1800, 0x0800);
	b67_radio_rmw(wl, 0x2e6, 0x0018, 0x0008);
	b67_radio_rmw(wl, 0x2e6, 0x1800, 0x0800);
	b67_radio_ac_rewrite(wl, 0x2e7);
	b67_radio_ac_rewrite(wl, 0x2e8);
	b67_radio_ac_rewrite(wl, 0x2e8);
	b67_radio_rmw(wl, 0x2e1, 0x0036, 0x0010);
	b67_radio_rmw(wl, 0x2e2, 0x001f, 0x0001);
	b67_radio_rmw(wl, 0x2e2, 0x1e80, 0x0a80);
	b67_radio_rmw(wl, 0x2e3, 0x0031, 0x0010);
	b67_radio_rmw(wl, 0x2ec, 0x001f, 0x0009);
	b67_radio_rmw(wl, 0x2ec, 0x0e80, 0x0480);
	b67_radio_rmw(wl, 0x2ed, 0x0004, 0x0000);
	b67_radio_rmw(wl, 0x2ed, 0x0180, 0x0100);
	b67_radio_rmw(wl, 0x2e4, 0x0fc0, 0x0a80);
	b67_radio_rmw(wl, 0x2e7, 0x01a8, 0x0108);
	b67_radio_rmw(wl, 0x2e3, 0x1b00, 0x0b00);
	b67_radio_rmw(wl, 0x2ef, 0x0002, 0x0002);
	b67_radio_rmw(wl, 0x2ef, 0x0060, 0x0020);
	b67_radio_ac_write_list(wl, 0, list4, ARRAY_SIZE(list4));
	b67_radio_ac_rewrite_list(wl, 0, list5, ARRAY_SIZE(list5));
	b67_radio_rmw(wl, 0x4ee, 0x0100, 0x0000);
	b67_radio_rmw(wl, 0x4f2, 0x0400, 0x0400);
	b67_radio_rmw(wl, 0x4e5, 0x0031, 0x0010);
	b67_radio_rmw(wl, 0x4e5, 0x1800, 0x0800);
	b67_radio_rmw(wl, 0x4e6, 0x0018, 0x0008);
	b67_radio_rmw(wl, 0x4e6, 0x1800, 0x0800);
	b67_radio_ac_rewrite(wl, 0x4e7);
	b67_radio_ac_rewrite(wl, 0x4e8);
	b67_radio_ac_rewrite(wl, 0x4e8);
	b67_radio_rmw(wl, 0x4e1, 0x0036, 0x0010);
	b67_radio_rmw(wl, 0x4e2, 0x001f, 0x0001);
	b67_radio_rmw(wl, 0x4e2, 0x1e80, 0x0a80);
	b67_radio_rmw(wl, 0x4e3, 0x0031, 0x0010);
	b67_radio_rmw(wl, 0x4ec, 0x001f, 0x0009);
	b67_radio_rmw(wl, 0x4ec, 0x0e80, 0x0480);
	b67_radio_rmw(wl, 0x4ed, 0x0004, 0x0000);
	b67_radio_rmw(wl, 0x4ed, 0x0180, 0x0100);
	b67_radio_rmw(wl, 0x4e4, 0x0fc0, 0x0a80);
	b67_radio_rmw(wl, 0x4e7, 0x01a8, 0x0108);
	b67_radio_rmw(wl, 0x4e3, 0x1b00, 0x0b00);
	b67_radio_rmw(wl, 0x4ef, 0x0002, 0x0002);
	b67_radio_rmw(wl, 0x4ef, 0x0060, 0x0020);
	b67_radio_ac_write_list(wl, 0, list6, ARRAY_SIZE(list6));
	b67_radio_ac_rewrite_list(wl, 0, list7, ARRAY_SIZE(list7));
	b67_radio_rmw(wl, 0x6ee, 0x0100, 0x0000);
	b67_radio_rmw(wl, 0x6f2, 0x0400, 0x0400);
	b67_radio_rmw(wl, 0x6e5, 0x0031, 0x0010);
	b67_radio_rmw(wl, 0x6e5, 0x1800, 0x0800);
	b67_radio_rmw(wl, 0x6e6, 0x0018, 0x0008);
	b67_radio_rmw(wl, 0x6e6, 0x1800, 0x0800);
	b67_radio_ac_rewrite(wl, 0x6e7);
	b67_radio_ac_rewrite(wl, 0x6e8);
	b67_radio_ac_rewrite(wl, 0x6e8);
	b67_radio_rmw(wl, 0x6e1, 0x0036, 0x0010);
	b67_radio_rmw(wl, 0x6e2, 0x001f, 0x0001);
	b67_radio_rmw(wl, 0x6e2, 0x1e80, 0x0a80);
	b67_radio_rmw(wl, 0x6e3, 0x0031, 0x0010);
	b67_radio_rmw(wl, 0x6ec, 0x001f, 0x0009);
	b67_radio_rmw(wl, 0x6ec, 0x0e80, 0x0480);
	b67_radio_rmw(wl, 0x6ed, 0x0004, 0x0000);
	b67_radio_rmw(wl, 0x6ed, 0x0180, 0x0100);
	b67_radio_rmw(wl, 0x6e4, 0x0fc0, 0x0a80);
	b67_radio_rmw(wl, 0x6e7, 0x01a8, 0x0108);
	b67_radio_rmw(wl, 0x6e3, 0x1b00, 0x0b00);
	b67_radio_rmw(wl, 0x6ef, 0x0002, 0x0002);
	b67_radio_rmw(wl, 0x6ef, 0x0060, 0x0020);
	b67_radio_ac_write_list(wl, 0, list8, ARRAY_SIZE(list8));
}

static void b67_phy_ac_s24(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	u16 co;

	for_each_core(co) {
		b67_radio_rmw(wl, 0x034 + co, 0x197c, 0x091c);
		b67_radio_rmw(wl, 0x038 + co, 0x0118, 0x0118);
		b67_radio_rmw(wl, 0x035 + co, 0x1d33, 0x1002);
		b67_radio_rmw(wl, 0x036 + co, 0x0dcf, 0x04cf);
		b67_radio_rmw(wl, 0x037 + co, 0x0058, 0x0018);
		b67_radio_rmw(wl, 0x039 + co, 0x00e0, 0x0060);
	}
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0190, 0x0099);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0192, 0x0066);
	for_each_core(co) {
		b67_radio_ac_rewrite(wl, 0x031 + co);
		b67_radio_rmw(wl, 0x03e + co, 0x0008, 0x0008);
		b67_radio_rmw(wl, 0x031 + co, 0x0018, 0x0018);
		b67_radio_rmw(wl, 0x03e + co, 0x0002, 0x0002);
	}
	b67_phy_ac_rewrite(wl, 0x040a);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek(wl, 0x70, t->c->peek_70, 48, 1);
	b67_actab_write(wl, 0x07, 0x100, 16, b67_phy_ac_sel(t, 0xff07, t->c->tab_07_100));
	b67_actab_write(wl, 0x07, 0x103, 16, b67_phy_ac_sel(t, 0x400f, t->c->tab_07_103));
	b67_actab_write(wl, 0x07, 0x106, 16, 0x0);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write(wl, 0x32, 0x063, 16, b67_phy_ac_sel(t, 0x2f, t->c->tab_32_063));
	b67_actab_write(wl, 0x32, 0x073, 16, b67_phy_ac_sel(t, 0x2f, t->c->tab_32_063));
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek(wl, 0x70, t->c->peek_70, 48, 1);
	b67_actab_write(wl, 0x07, 0x101, 16, b67_phy_ac_sel(t, 0xff07, t->c->tab_07_100));
	b67_actab_write(wl, 0x07, 0x104, 16, b67_phy_ac_sel(t, 0x400f, t->c->tab_07_103));
	b67_actab_write(wl, 0x07, 0x107, 16, 0x0);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write(wl, 0x32, 0x067, 16, b67_phy_ac_sel(t, 0x2f, t->c->tab_32_063));
	b67_actab_write(wl, 0x32, 0x077, 16, b67_phy_ac_sel(t, 0x2f, t->c->tab_32_063));
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek(wl, 0x70, t->c->peek_70, 48, 1);
	b67_actab_write(wl, 0x07, 0x102, 16, b67_phy_ac_sel(t, 0xff07, t->c->tab_07_100));
	b67_actab_write(wl, 0x07, 0x105, 16, b67_phy_ac_sel(t, 0x400f, t->c->tab_07_103));
	b67_actab_write(wl, 0x07, 0x108, 16, 0x0);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write(wl, 0x32, 0x06b, 16, b67_phy_ac_sel(t, 0x2f, t->c->tab_32_063));
	b67_actab_write(wl, 0x32, 0x07b, 16, b67_phy_ac_sel(t, 0x2f, t->c->tab_32_063));
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek(wl, 0x70, t->c->peek_70, 48, 1);
	b67_actab_write(wl, 0x07, 0x501, 16, b67_phy_ac_sel(t, 0xff07, t->c->tab_07_100));
	b67_actab_write(wl, 0x07, 0x504, 16, b67_phy_ac_sel(t, 0x400f, t->c->tab_07_103));
	b67_actab_write(wl, 0x07, 0x507, 16, 0x0);
	b67_phy_read(wl, 0x019e);
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_actab_write(wl, 0x32, 0x06f, 16, b67_phy_ac_sel(t, 0x2f, t->c->tab_32_063));
	b67_actab_write(wl, 0x32, 0x07f, 16, b67_phy_ac_sel(t, 0x2f, t->c->tab_32_063));
	b67_phy_ac_rewrite(wl, 0x019e);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_read(wl, 0x0070);
}

static void b67_phy_ac_w04(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	u16 co;

	for_each_core(co) {
		t->tpc_est[co / B67_PHY_AC_CORE_STRIDE] = b67_phy_read(wl, 0x0640 + co);
	}
}

static void b67_phy_ac_s25(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	u16 co;

	b67_phy_rmw(wl, 0x0070, 0xe000, 0x0000);
	b67_phy_read(wl, 0x0070);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x0678 + co, 0x0004, 0x0004);
	}
	b67_phy_write(wl, 0x4641, 0x7f80);
	b67_phy_ac_rewrite(wl, 0x0072);
	b67_phy_rmw(wl, 0x01a5, 0x0004, 0x0004);
	b67_phy_ac_rewrite(wl, 0x0168);
	b67_phy_rmw(wl, 0x01a5, 0x0004, 0x0000);
	b67_phy_rmw(wl, 0x0727, 0x0004, 0x0004);
	b67_phy_ac_rewrite(wl, 0x073c);
	b67_phy_ac_rewrite(wl, 0x0072);
	b67_phy_rmw(wl, 0x01a5, 0x0004, 0x0004);
	b67_phy_ac_rewrite(wl, 0x0168);
	b67_phy_rmw(wl, 0x01a5, 0x0004, 0x0000);
	b67_phy_rmw(wl, 0x0927, 0x0004, 0x0004);
	b67_phy_ac_rewrite(wl, 0x093c);
	b67_phy_ac_rewrite(wl, 0x0072);
	b67_phy_rmw(wl, 0x01a5, 0x0004, 0x0004);
	b67_phy_ac_rewrite(wl, 0x0168);
	b67_phy_rmw(wl, 0x01a5, 0x0004, 0x0000);
	b67_phy_rmw(wl, 0x0b27, 0x0004, 0x0004);
	b67_phy_ac_rewrite(wl, 0x0b3c);
	b67_phy_ac_rewrite(wl, 0x0072);
	b67_phy_rmw(wl, 0x01a5, 0x0004, 0x0004);
	b67_phy_ac_rewrite(wl, 0x0168);
	b67_phy_rmw(wl, 0x01a5, 0x0004, 0x0000);
	b67_phy_rmw(wl, 0x0d27, 0x0004, 0x0004);
	b67_phy_ac_rewrite(wl, 0x0d3c);
	b67_radio_rmw(wl, 0x06f, 0x0001, 0x0001);
	b67_radio_ac_rewrite(wl, 0x06d);
	b67_radio_ac_rewrite(wl, 0x06e);
	b67_radio_ac_rewrite(wl, 0x06d);
	b67_radio_ac_rewrite(wl, 0x06e);
	for_each_core(co) {
		b67_radio_rmw(wl, 0x08c + co, 0x0020, 0x0020);
		b67_radio_ac_rewrite(wl, 0x08c + co);
		b67_radio_rmw(wl, 0x08c + co, 0x0002, 0x0002);
		b67_radio_ac_rewrite(wl, 0x0d8 + co);
		b67_radio_ac_rewrite(wl, 0x0d4 + co);
		b67_radio_rmw(wl, 0x06a + co, 0x0002, 0x0002);
		b67_radio_rmw(wl, 0x068 + co, 0x0001, 0x0001);
		b67_radio_rmw(wl, 0x06a + co, 0x0008, 0x0008);
		b67_radio_rmw(wl, 0x068 + co, 0x0004, 0x0004);
	}
	b67_phy_rmw(wl, 0x0070, 0xe000, 0xe000);
}

static void b67_phy_ac_w05(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	u16 co;

	for_each_core(co) {
		b67_phy_rmw(wl, 0x0644 + co, 0x107f, b67_phy_ac_tpc_start(t, co / B67_PHY_AC_CORE_STRIDE));
	}
}

static void b67_phy_ac_s26(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	u16 co;

	b67_phy_read(wl, 0x0070);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x0678 + co, 0x0004, 0x0000);
	}
}

static void b67_phy_ac_i12(struct b67_wl *wl)
{
	u16 co;

	b67_phy_rmw(wl, 0x0402, 0x8000, 0x8000);
	b67_phy_rmw(wl, 0x0001, 0x0080, 0x0000);
	b67_phy_rmw(wl, 0x0001, 0x001a, 0x000a);
	b67_phy_ac_rewrite(wl, 0x0402);
	for_each_core(co) {
		b67_radio_ac_rewrite(wl, 0x0df + co);
		b67_radio_ac_rewrite(wl, 0x0df + co);
		b67_radio_rmw(wl, 0x0df + co, 0x8000, 0x0000);
		b67_radio_ac_rewrite(wl, 0x0df + co);
		b67_radio_rmw(wl, 0x0d7 + co, 0x0080, 0x0080);
		b67_radio_rmw(wl, 0x0d7 + co, 0x0008, 0x0008);
	}
	b67_phy_rmw(wl, 0x06ba, 0x000c, 0x0008);
	b67_phy_rmw(wl, 0x06ba, 0x0001, 0x0001);
	b67_phy_ac_rewrite(wl, 0x06ba);
	b67_phy_ac_rewrite(wl, 0x06ba);
	b67_phy_rmw(wl, 0x08ba, 0x0001, 0x0001);
	b67_phy_ac_rewrite(wl, 0x08ba);
	b67_phy_rmw(wl, 0x08ba, 0x000c, 0x0008);
	b67_phy_rmw(wl, 0x0aba, 0x0001, 0x0001);
	b67_phy_ac_rewrite(wl, 0x0aba);
	b67_phy_rmw(wl, 0x0aba, 0x000c, 0x0008);
	b67_phy_rmw(wl, 0x0cba, 0x0001, 0x0001);
	b67_phy_ac_rewrite(wl, 0x0cba);
	b67_phy_rmw(wl, 0x0cba, 0x000c, 0x0008);
	b67_phy_rmw(wl, 0x1081, 0x000d, 0x000d);
	b67_phy_rmw(wl, 0x1082, 0x0006, 0x0002);
	b67_phy_rmw(wl, 0x1083, 0x0002, 0x0000);
	b67_phy_rmw(wl, 0x1084, 0x000d, 0x0005);
	b67_phy_rmw(wl, 0x1085, 0x000c, 0x0004);
	b67_phy_rmw(wl, 0x1086, 0x0004, 0x0000);
	b67_phy_rmw(wl, 0x1087, 0x00fe, 0x0000);
	b67_phy_ac_rewrite(wl, 0x1088);
	b67_phy_ac_rewrite(wl, 0x1089);
	b67_phy_ac_rewrite(wl, 0x108a);
	b67_phy_ac_rewrite(wl, 0x108b);
	b67_phy_rmw(wl, 0x108c, 0x0044, 0x0004);
}

static void b67_phy_ac_s27(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	static const u16 list1[] = {
		0x1140, 0x1140, 0x1156, 0x1141, 0x1142, 0x1143, 0x1144, 0x1144,
		0x1145, 0x1145, 0x1146, 0x1146, 0x1147, 0x1147, 0x1159, 0x1153,
		0x125a,
	};

	b67_phy_ac_reset_cca(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x45, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x44, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x45, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x44, 0x010, 16, 7, b67_actab_44_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x45, 0x020, 16, 13, b67_actab_45_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x44, 0x020, 16, 13, b67_actab_44_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x65, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x64, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x65, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x64, 0x010, 16, 7, b67_actab_44_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x65, 0x020, 16, 13, b67_actab_45_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x64, 0x020, 16, 13, b67_actab_44_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x85, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x84, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x85, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x84, 0x010, 16, 7, b67_actab_44_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x85, 0x020, 16, 13, b67_actab_45_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0x84, 0x020, 16, 13, b67_actab_44_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa5, 0x008, 16, 6, b67_actab_45_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa4, 0x008, 16, 6, b67_actab_44_008);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa5, 0x010, 16, 7, b67_actab_45_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa4, 0x010, 16, 7, b67_actab_44_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa5, 0x020, 16, 13, b67_actab_45_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, 0xa4, 0x020, 16, 13, b67_actab_44_020_3);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_rewrite_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_write(wl, 0x1244, 0x3344);
	b67_phy_write(wl, 0x1245, 0x262a);
	b67_phy_write(wl, 0x1246, 0x3344);
	b67_phy_write(wl, 0x1247, 0x262a);
}

static void b67_phy_ac_i13(struct b67_wl *wl)
{
	static const u16 list1[] = {
		0x02d8, 0x02d8, 0x02d7, 0x02d7, 0x02d7, 0x02d7, 0x02d6, 0x02d6,
		0x02d6, 0x02d6,
	};

	b67_phy_ac_rewrite_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_write(wl, 0x02a0, 0x037f);
	b67_phy_write(wl, 0x02a1, 0x5ec0);
}

static void b67_phy_ac_s28(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	static const u16 list1[][2] = {
		{ 0x0081, 0x0006 }, { 0x0082, 0x012b }, { 0x0083, 0x0256 },
		{ 0x0084, 0x012b }, { 0x0085, 0x01c2 }, { 0x0086, 0x005c },
		{ 0x0087, 0x01a8 }, { 0x0088, 0x034f }, { 0x0089, 0x01a8 },
		{ 0x008a, 0x018d }, { 0x008b, 0x0029 }, { 0x008c, 0x0006 },
		{ 0x008d, 0x0042 }, { 0x008e, 0x0083 }, { 0x008f, 0x0042 },
		{ 0x0090, 0x0134 }, { 0x0091, 0x006f }, { 0x0092, 0x004a },
		{ 0x0093, 0x0095 }, { 0x0094, 0x004a }, { 0x0095, 0x0132 },
		{ 0x0096, 0x0058 }, { 0x0097, 0x0006 }, { 0x0098, 0x0011 },
		{ 0x0099, 0x0023 }, { 0x009a, 0x0011 }, { 0x009b, 0x0112 },
		{ 0x009c, 0x0077 }, { 0x009d, 0x0014 }, { 0x009e, 0x0028 },
		{ 0x009f, 0x0014 }, { 0x00a0, 0x0118 }, { 0x00a1, 0x006a },
	};
	u16 co;

	b67_phy_rmw(wl, 0x0080, 0x0008, 0x0008);
	b67_phy_ac_rewrite(wl, 0x0080);
	b67_phy_ac_rewrite(wl, 0x0080);
	b67_phy_rmw(wl, 0x0080, 0x0001, 0x0000);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x0660 + co, 0x0080, 0x0080);
	}
	b67_phy_ac_write_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x001, 32, 0x0);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x041, 32, 0x0);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x002, 32, 0x0);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x042, 32, 0x0);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x003, 32, 0x0);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x043, 32, 0x0);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x004, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x005, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x006, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x007, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x008, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x009, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x00a, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x00b, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x00c, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x00d, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x00e, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x00f, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x010, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x011, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x012, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x013, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x014, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x015, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x016, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x017, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x018, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x019, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x01a, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x01b, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x01c, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x01d, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x01e, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
}

static void b67_phy_ac_s29(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	u16 co;

	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x01f, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x020, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x021, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x044, 32, 0x5782bc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x045, 32, 0x5782bc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x046, 32, 0x5782bc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x047, 32, 0x5782bc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x048, 32, 0x89844c);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x049, 32, 0x89844c);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x04a, 32, 0x89844c);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x04b, 32, 0x89844c);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x04c, 32, 0x5782bc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x04d, 32, 0x5782bc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x04e, 32, 0x5782bc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x04f, 32, 0x89844c);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x050, 32, 0x89844c);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x051, 32, 0x89844c);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x052, 32, 0x89844c);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x053, 32, 0x89844c);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x054, 32, 0x5782bc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x055, 32, 0x5782bc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x056, 32, 0x5782bc);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x057, 32, 0x89844c);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x058, 32, 0x89844c);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x059, 32, 0x89844c);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x05a, 32, 0x89844c);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x05b, 32, 0x89844c);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x05c, 32, 0x9604b0);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x05d, 32, 0x9604b0);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x05e, 32, 0x9604b0);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x05f, 32, 0x9604b0);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x060, 32, 0x0);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x020, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x061, 32, 0xc8064);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x021, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x040, 32, 0x12c096);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x000, 32, 0x80);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_read(wl, 0x0140);
	b67_phy_write(wl, 0x0140, 0x0df6);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x167d + co, 0x0010, 0x0010);
		b67_phy_rmw(wl, 0x167c + co, 0x0010, 0x0010);
		b67_phy_rmw(wl, 0x167f + co, 0x0010, 0x0010);
		b67_phy_rmw(wl, 0x167e + co, 0x0010, 0x0010);
	}
	for_each_core(co) {
		b67_phy_clear(wl, 0x06d4 + co, 0x4000);
	}
	b67_phy_write(wl, 0x0339, 0x0fff);
	b67_phy_ac_rewrite(wl, 0x06ba);
	b67_phy_rmw(wl, 0x06ba, 0x0020, 0x0020);
	b67_phy_rmw(wl, 0x06ba, 0x0020, 0x0000);
	b67_phy_ac_rewrite(wl, 0x06ba);
	b67_phy_ac_rewrite(wl, 0x08ba);
	b67_phy_rmw(wl, 0x08ba, 0x0020, 0x0020);
}

static void b67_phy_ac_s30(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	static const u16 list1[] = {
		0x046a, 0x1140, 0x1140, 0x1156, 0x1141, 0x1142, 0x1143, 0x1144,
		0x1144, 0x1145, 0x1145, 0x1146, 0x1146, 0x1147, 0x1147, 0x1159,
		0x1153, 0x125a,
	};
	static const u16 list2[][2] = {
		{ 0x47d0, 0xae00 }, { 0x47d1, 0x4d00 }, { 0x47d2, 0x001e },
		{ 0x47d3, 0x0010 }, { 0x47d6, 0x001a }, { 0x47d7, 0x001c },
		{ 0x47d8, 0x001e }, { 0x47d9, 0x000a }, { 0x573a, 0x2400 },
		{ 0x5738, 0xffff }, { 0x5739, 0xffff }, { 0x47d0, 0x5300 },
		{ 0x47d1, 0x3e00 }, { 0x47dc, 0x0019 },
	};
	u16 co;

	b67_phy_rmw(wl, 0x08ba, 0x0020, 0x0000);
	b67_phy_ac_rewrite(wl, 0x08ba);
	b67_phy_ac_rewrite(wl, 0x0aba);
	b67_phy_rmw(wl, 0x0aba, 0x0020, 0x0020);
	b67_phy_rmw(wl, 0x0aba, 0x0020, 0x0000);
	b67_phy_ac_rewrite(wl, 0x0aba);
	b67_phy_ac_rewrite(wl, 0x0cba);
	b67_phy_rmw(wl, 0x0cba, 0x0020, 0x0020);
	b67_phy_rmw(wl, 0x0cba, 0x0020, 0x0000);
	b67_phy_ac_rewrite(wl, 0x0cba);
	b67_phy_ac_mac_check(wl);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x0739 + co, 0x0001, 0x0001);
		b67_phy_ac_rewrite(wl, 0x073a + co);
		b67_phy_rmw(wl, 0x073a + co, 0x0008, 0x0008);
		b67_phy_rmw(wl, 0x0725 + co, 0x0001, 0x0001);
		b67_phy_rmw(wl, 0x0725 + co, 0x0200, 0x0200);
		b67_phy_rmw(wl, 0x0725 + co, 0x0040, 0x0040);
	}
	for_each_core(co) {
		b67_phy_rmw(wl, 0x0601 + co, 0x0100, 0x0100);
		b67_phy_rmw(wl, 0x0601 + co, 0x0400, 0x0400);
		b67_phy_rmw(wl, 0x0601 + co, 0x0800, 0x0800);
	}
	b67_phy_rmw(wl, 0x0173, 0x0010, 0x0010);
	b67_phy_rmw(wl, 0x0173, 0x0020, 0x0020);
	b67_phy_rmw(wl, 0x0173, 0x0080, 0x0080);
	b67_phy_rmw(wl, 0x0173, 0x0400, 0x0400);
	b67_phy_rmw(wl, 0x0173, 0x0200, 0x0200);
	b67_phy_ac_rewrite(wl, 0x0173);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x0601 + co, 0x1000, 0x0000);
	}
	b67_phy_rmw(wl, 0x0173, 0x0040, 0x0040);
	b67_phy_ac_rewrite_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_write(wl, 0x1244, 0x3344);
	b67_phy_write(wl, 0x1245, 0x262a);
	b67_phy_write(wl, 0x1246, 0x3344);
	b67_phy_write(wl, 0x1247, 0x262a);
	b67_phy_rmw(wl, 0x1260, 0x0001, 0x0001);
	b67_phy_write(wl, 0x1040, 0xf041);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x06f8 + co, 0x03c0, 0x01c0);
	}
	b67_phy_write(wl, 0x0141, 0x0a00);
	b67_phy_write(wl, 0x1041, 0x2bbf);
	b67_phy_write(wl, 0x015e, 0x3840);
	b67_phy_write(wl, 0x1043, 0x0018);
	b67_phy_ac_tbl_lock(wl);
	b67_phy_ac_write_list(wl, 0, list2, ARRAY_SIZE(list2));
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0188, 0x0019);
	b67_phy_ac_tbl_unlock(wl);
}

static void b67_phy_ac_i14(struct b67_wl *wl)
{
	static const u16 list1[][2] = {
		{ 0x5740, 0x0100 }, { 0x5741, 0x8000 }, { 0x5742, 0x0300 },
		{ 0x5743, 0x0100 }, { 0x5744, 0x8000 }, { 0x5745, 0x0300 },
	};
	static const u16 list2[][2] = {
		{ 0x47d0, 0xae00 }, { 0x47d1, 0x4d00 }, { 0x47d2, 0x001e },
		{ 0x47d3, 0x0010 }, { 0x47d6, 0x001a }, { 0x47d7, 0x001c },
		{ 0x47d8, 0x001e }, { 0x47d9, 0x000a }, { 0x573a, 0x2400 },
		{ 0x5738, 0xffff }, { 0x5739, 0xffff }, { 0x47d0, 0x5300 },
		{ 0x47d1, 0x3e00 }, { 0x47dc, 0x0019 },
	};
	u16 co;

	b67_phy_rmw(wl, 0x1030, 0x0100, 0x0100);
	b67_phy_ac_rewrite(wl, 0x05ab);
	b67_phy_ac_rewrite(wl, 0x05ab);
	b67_phy_rmw(wl, 0x05ab, 0x0010, 0x0010);
	b67_phy_rmw(wl, 0x05ab, 0x0080, 0x0080);
	b67_phy_write(wl, 0x05ae, 0x0000);
	b67_phy_rmw(wl, 0x05a1, 0x000e, 0x000e);
	b67_phy_rmw(wl, 0x05a1, 0x00e0, 0x00e0);
	b67_phy_rmw(wl, 0x05a0, 0x00d0, 0x00d0);
	b67_phy_rmw(wl, 0x05a0, 0x0d00, 0x0d00);
	b67_phy_rmw(wl, 0x05cb, 0x0001, 0x0000);
	b67_phy_rmw(wl, 0x05cb, 0x0030, 0x0020);
	b67_phy_rmw(wl, 0x05c1, 0x0001, 0x0001);
	b67_phy_ac_rewrite(wl, 0x05ab);
	b67_phy_rmw(wl, 0x05b2, 0x0040, 0x0040);
	b67_phy_ac_rewrite(wl, 0x05b2);
	b67_phy_ac_rewrite(wl, 0x05b2);
	b67_phy_ac_write_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_rmw(wl, 0x05a1, 0x8000, 0x8000);
	b67_phy_rmw(wl, 0x05a0, 0x0001, 0x0001);
	b67_phy_rmw(wl, 0x1092, 0x0001, 0x0001);
	b67_phy_rmw(wl, 0x1092, 0x0001, 0x0000);
	b67_phy_rmw(wl, 0x05ab, 0x4000, 0x4000);
	b67_phy_write(wl, 0x1040, 0xf041);
	for_each_core(co) {
		b67_phy_ac_rewrite(wl, 0x06f8 + co);
	}
	b67_phy_write(wl, 0x0141, 0x0a00);
	b67_phy_write(wl, 0x1041, 0x2bbf);
	b67_phy_write(wl, 0x015e, 0x3840);
	b67_phy_write(wl, 0x1043, 0x0018);
	b67_phy_ac_tbl_lock(wl);
	b67_phy_ac_write_list(wl, 0, list2, ARRAY_SIZE(list2));
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0188, 0x0019);
	b67_phy_ac_tbl_unlock(wl);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0092);
	b67_shm_write16(wl, 2, 0x0003, 0x000f);
	b67_shm_write16(wl, 2, 0x0004, 0x03ff);
	b67_write16(wl, 0x684, 0x0207);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0010, 0x0009);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0052, 0x000b);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0050, 0x0021);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d6);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0572);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0572, 0x0044);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01de);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0588);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0588, 0x003c);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d4);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x059e);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x059e, 0x0034);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01dc);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x05b4);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x05b4, 0x0030);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d2);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x05ca);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x05ca, 0x002c);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01da);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x05e0);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x05e0, 0x002c);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d0);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x05f6);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x05f6, 0x0028);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d8);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x060c);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x060c, 0x0028);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0094, 0x0400);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0064, 0x0480);
	b67_phy_ac_rewrite(wl, 0x0173);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x29, 0x0e4, 32, 0x1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x29, 0x0e0, 32, 0x1);
	b67_phy_ac_tbl_unlock(wl);
	b67_write32(wl, 0x12c, 0x00000000);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x002e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01c0);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01c2);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01c4);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01c6);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01c8);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01ca);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01cc);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01ce);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d0);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d2);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d4);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d6);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d8);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01da);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01dc);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01de);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0200);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0202);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0204);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0206);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0208);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x020a);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x020c);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x020e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0210);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0212);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0214);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0216);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0218);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x021a);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x021c);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x021e);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x00b6, 0x0000);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0020, 0x0750);
	b67_write16(wl, 0x8d0, 0x0750);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x00b0);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x03f0);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x03f2, 0x186a);
	b67_shm_read16(wl, 9, 0x0008);
	b67_shm_write16(wl, 9, 0x0010, 0x0000);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x03f6, 0x0003);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0398, 0x030f);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x039a, 0x0f07);
	b67_phy_ac_rewrite(wl, 0x10f7);
	b67_phy_ac_rewrite(wl, 0x10f7);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0030);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0034);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x106a);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1068);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x106a);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x106e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x106c);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x106e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1072);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1070);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1072);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1076);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1074);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1076);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x107a);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1078);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x107a);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x107e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x107c);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x107e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1082);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1080);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1082);
	b67_read16(wl, 0x684);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x10c2);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x10c0);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x10c2);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x10c6);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x10c4);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x10c6);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x10be);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x10bc);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x10be);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x10b6);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x10b8);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x10ba);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x015a);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x10a6);
	b67_read32(wl, 0x180);
	b67_read32(wl, 0x184);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x00e0);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0110);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x010e);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x018a, 0xffce);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x018c, 0xffba);
	b67_shm_read32(wl, 4, 0x007e);
	b67_shm_read32(wl, 4, 0x007f);
	b67_shm_write32(wl, 4, 0x007e, 0xd31bd1e8);
	b67_shm_write32(wl, 4, 0x007f, 0x800894a9);
	b67_write32(wl, 0x130, 0x00000048);
	b67_phy_ac_mac_check(wl);
	b67_write32(wl, 0x134, 0xd31bd1e8);
	b67_write32(wl, 0x134, 0x000094a9);
	b67_shm_read32(wl, 4, 0x007c);
	b67_shm_read32(wl, 4, 0x007d);
	b67_shm_write32(wl, 4, 0x007c, 0x00000000);
	b67_shm_write32(wl, 4, 0x007d, 0x00000000);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x010e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0158);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x010c);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x015e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x106a);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1068);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x106a);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x106e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x106c);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x106e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1072);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1070);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1072);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1076);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1074);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1076);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x107a);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1078);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x107a);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x107e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x107c);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x107e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1082);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1080);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1082);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1086);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1084);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1086);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x108a);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x1088);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x108a);
}

static void b67_phy_ac_s31(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	static const u16 list1[] = {
		0x06f, 0x06d, 0x06e, 0x06d, 0x06e, 0x08c, 0x08c, 0x08c, 0x0d8,
		0x0d4, 0x06a, 0x068, 0x06a, 0x068, 0x28c, 0x28c, 0x28c, 0x2d8,
		0x2d4, 0x26a, 0x268, 0x26a, 0x268, 0x48c, 0x48c, 0x48c, 0x4d8,
		0x4d4, 0x46a, 0x468, 0x46a, 0x468, 0x68c, 0x68c, 0x68c, 0x6d8,
		0x6d4, 0x66a,
	};
	u16 co;

	b67_phy_ac_mac_check(wl);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0394, 0x000f);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0396, 0x000f);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0098, 0x03c5);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0214);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x061e);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x061e, t->c->shm_061e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0208);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x063a);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x063a, t->c->shm_061e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x020e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0656);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0656, t->c->shm_061e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d6);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x056e);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x056e, t->c->shm_056e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01de);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0584);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0584, t->c->shm_056e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x021c);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0672);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0672, t->c->shm_061e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d4);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x059a);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x059a, t->c->shm_056e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01dc);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x05b0);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x05b0, t->c->shm_056e);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d2);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x05c6);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x05c6, t->c->shm_05c6);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01da);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x05dc);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x05dc, t->c->shm_05dc);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d0);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x05f2);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x05f2, t->c->shm_05f2);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d8);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0608);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0608, t->c->shm_0608);
	b67_phy_ac_tbl_lock(wl);
	b67_phy_rmw(wl, 0x0072, 0x0001, 0x0001);
	b67_phy_rmw(wl, 0x0070, 0x8000, 0x0000);
	b67_phy_ac_rewrite(wl, 0x0070);
	b67_phy_rmw(wl, 0x0072, 0x4000, 0x0000);
	b67_phy_rmw(wl, 0x0072, 0x4000, 0x4000);
	b67_phy_ac_rewrite(wl, 0x0070);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x0644 + co, 0x107f, b67_phy_ac_tpc_start(t, co / B67_PHY_AC_CORE_STRIDE));
	}
	b67_phy_rmw(wl, 0x0078, 0x4000, 0x0000);
	b67_phy_rmw(wl, 0x0072, 0x0008, 0x0000);
	b67_phy_rmw(wl, 0x0077, 0x8000, 0x8000);
	b67_phy_rmw(wl, 0x0077, 0x4000, 0x4000);
	b67_phy_rmw(wl, 0x0077, 0x00c8, 0x00c8);
	b67_phy_ac_rewrite(wl, 0x0077);
	b67_phy_rmw(wl, 0x0079, 0x00c8, 0x00c8);
	b67_phy_ac_rewrite(wl, 0x0079);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x06b1 + co, 0x0300, 0x0200);
	}
	b67_phy_rmw(wl, 0x0071, 0x00c8, 0x00c8);
	b67_phy_rmw(wl, 0x0071, 0x0500, 0x0100);
	b67_phy_ac_rewrite(wl, 0x0074);
	b67_phy_ac_rewrite(wl, 0x0070);
	b67_phy_ac_rewrite(wl, 0x0070);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x0646 + co, 0x007e, t->c->phy_0646);
	}
	b67_actab_write_bulk(wl, 0x40, 0x000, 32, 128, t->c->tab_40_000);
	b67_actab_write_bulk(wl, 0x60, 0x000, 32, 128, t->c->tab_60_000);
	b67_actab_write_bulk(wl, 0x80, 0x000, 32, 128, t->c->tab_80_000);
	b67_actab_write_bulk(wl, 0xa0, 0x000, 32, 128, t->c->tab_a0_000);
	b67_actab_write_bulk(wl, 0x71, 0x000, 32, 40, b67_actab_71_000);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_rewrite(wl, 0x0072);
	b67_phy_rmw(wl, 0x01a5, 0x0004, 0x0004);
	b67_phy_ac_rewrite(wl, 0x0168);
	b67_phy_rmw(wl, 0x01a5, 0x0004, 0x0000);
	b67_phy_ac_rewrite(wl, 0x0727);
	b67_phy_ac_rewrite(wl, 0x073c);
	b67_phy_ac_rewrite(wl, 0x0072);
	b67_phy_rmw(wl, 0x01a5, 0x0004, 0x0004);
	b67_phy_ac_rewrite(wl, 0x0168);
	b67_phy_rmw(wl, 0x01a5, 0x0004, 0x0000);
	b67_phy_ac_rewrite(wl, 0x0927);
	b67_phy_ac_rewrite(wl, 0x093c);
	b67_phy_ac_rewrite(wl, 0x0072);
	b67_phy_rmw(wl, 0x01a5, 0x0004, 0x0004);
	b67_phy_ac_rewrite(wl, 0x0168);
	b67_phy_rmw(wl, 0x01a5, 0x0004, 0x0000);
	b67_phy_ac_rewrite(wl, 0x0b27);
	b67_phy_ac_rewrite(wl, 0x0b3c);
	b67_phy_ac_rewrite(wl, 0x0072);
	b67_phy_rmw(wl, 0x01a5, 0x0004, 0x0004);
	b67_phy_ac_rewrite(wl, 0x0168);
	b67_phy_rmw(wl, 0x01a5, 0x0004, 0x0000);
	b67_phy_ac_rewrite(wl, 0x0d27);
	b67_phy_ac_rewrite(wl, 0x0d3c);
	b67_radio_ac_rewrite_list(wl, 0, list1, ARRAY_SIZE(list1));
}

static void b67_phy_ac_s32(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	u16 co;

	b67_radio_ac_rewrite(wl, 0x668);
	b67_radio_ac_rewrite(wl, 0x66a);
	b67_radio_ac_rewrite(wl, 0x668);
	b67_phy_rmw(wl, 0x0070, 0x8000, 0x8000);
	b67_phy_read(wl, 0x0070);
	for_each_core(co) {
		b67_phy_ac_rewrite(wl, 0x0678 + co);
	}
}

static void b67_phy_ac_w06(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_phy_ac_mac_check(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write(wl, 0x30, 0x8000, 32, 0x4);
	b67_actab_write_bulk(wl, 0x30, 0xe90, 32, 8, t->c->tab_30_e90);
	b67_actab_write_bulk(wl, 0x30, 0xe98, 32, 8, t->c->tab_30_e98);
	b67_actab_write_bulk(wl, 0x30, 0xea0, 32, 8, t->c->tab_30_ea0);
	b67_actab_write_bulk(wl, 0x30, 0xea8, 32, 8, t->c->tab_30_ea8);
	b67_actab_write_bulk(wl, 0x30, 0xeb0, 32, 8, t->c->tab_30_eb0);
	b67_actab_write_bulk(wl, 0x30, 0xeb8, 32, 8, b67_actab_30_eb8);
	b67_actab_write_bulk(wl, 0x30, 0xec0, 32, 8, b67_actab_30_eb8);
	b67_actab_write_bulk(wl, 0x30, 0xec8, 32, 8, b67_actab_30_eb8);
	b67_actab_write_bulk(wl, 0x30, 0xed0, 32, 8, b67_actab_30_eb8);
	b67_actab_write_bulk(wl, 0x30, 0xed8, 32, 8, b67_actab_30_eb8);
	b67_actab_write_bulk(wl, 0x30, 0xee0, 32, 8, b67_actab_30_eb8);
	b67_actab_write_bulk(wl, 0x30, 0xee8, 32, 8, b67_actab_30_eb8);
	b67_actab_write_bulk(wl, 0x30, 0xef0, 32, 8, b67_actab_30_eb8);
	b67_actab_write_bulk(wl, 0x30, 0xef8, 32, 8, b67_actab_30_eb8);
	b67_actab_write_bulk(wl, 0x30, 0xf00, 32, 8, b67_actab_30_eb8);
	b67_shm_read16(wl, 9, 0x0008);
	b67_shm_read16(wl, 9, 0x00e1);
	b67_shm_write16(wl, 9, 0x00e1, t->c->shm_0384);
	b67_phy_ac_tbl_unlock(wl);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0394, 0x000f);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0396, 0x000f);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0098, 0x03c5);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x00a4, 0x0000);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x00b4, 0x0000);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x00d6, 0x0000);
}

static void b67_phy_ac_s33(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d6);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0572);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0572, 0x0044);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01de);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0588);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0588, 0x003c);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d4);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x059e);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x059e, 0x0034);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01dc);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x05b4);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x05b4, 0x0030);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d2);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x05ca);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x05ca, 0x002c);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01da);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x05e0);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x05e0, 0x002c);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d0);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x05f6);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x05f6, 0x0028);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x01d8);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x060c);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x060c, 0x0028);
}

static void b67_phy_ac_i15(struct b67_wl *wl)
{
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0074, 0x0000);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0082, 0x2710);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x00ba, 0xffff);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x003c, 0x000a);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0394, 0x000f);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0396, 0x000f);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0098, 0x03c5);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x01f6, 0x02b0);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x01fe, 0x02b0);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x01f4, 0x02c6);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x01fc, 0x02c6);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x01f2, 0x02dc);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x01fa, 0x02dc);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x01f0, 0x02dc);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x01f8, 0x02dc);
	b67_read16(wl, 0x688);
	b67_write16(wl, 0x688, 0x0f07);
}

static void b67_phy_ac_w07(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_shm_write16(wl, B67_SHM_SHARED, 0x005a, 0x0f0f);
	b67_write16(wl, 0x6c6, 0x0f0f);
	b67_phy_ac_rewrite(wl, 0x0042);
}

static void b67_phy_ac_s34(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	b67_phy_ac_mac_check(wl);
}

/* The steps of an init (!t->sw) or a switch, in turn */
static int b67_phy_ac_run_phases(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	unsigned int timeouts = wl->ac.timeouts;

	if (!t->sw)
		b67_phy_ac_up_begin(wl);
	if (t->sw)
		b67_phy_ac_w01(wl, t);
	b67_phy_ac_s01(wl, t);
	if (!t->sw)
		b67_phy_ac_i02(wl);
	b67_phy_ac_s02(wl, t);
	if (t->sw)
		b67_phy_ac_w02(wl, t);
	b67_phy_ac_s03(wl, t);
	if (!t->sw)
		b67_phy_ac_i03(wl);
	b67_phy_ac_s04(wl, t);
	if (!t->sw)
		b67_phy_ac_i04(wl);
	b67_phy_ac_s05(wl, t);
	if (!t->sw)
		b67_phy_ac_i05(wl);
	b67_phy_ac_s06(wl, t);
	b67_phy_ac_s07(wl, t);
	b67_phy_ac_s08(wl, t);
	if (!t->sw)
		b67_phy_ac_i06(wl);
	b67_phy_ac_s09(wl, t);
	if (!t->sw)
		b67_phy_ac_i07(wl);
	b67_phy_ac_s10(wl, t);
	if (!t->sw)
		b67_phy_ac_i08(wl);
	b67_phy_ac_s11(wl, t);
	if (!t->sw)
		b67_phy_ac_i09(wl);
	b67_phy_ac_s12(wl, t);
	if (!t->sw)
		b67_phy_ac_i10(wl);
	b67_phy_ac_s13(wl, t);
	if (t->sw)
		b67_phy_ac_w03(wl, t);
	b67_phy_ac_s14(wl, t);
	b67_phy_ac_s15(wl, t);
	b67_phy_ac_s16(wl, t);
	b67_phy_ac_s17(wl, t);
	b67_phy_ac_s18(wl, t);
	b67_phy_ac_s19(wl, t);
	b67_phy_ac_s20(wl, t);
	b67_phy_ac_s21(wl, t);
	b67_phy_ac_s22(wl, t);
	b67_phy_ac_s23(wl, t);
	if (!t->sw)
		b67_phy_ac_i11(wl);
	b67_phy_ac_s24(wl, t);
	if (t->sw)
		b67_phy_ac_w04(wl, t);
	b67_phy_ac_s25(wl, t);
	if (t->sw)
		b67_phy_ac_w05(wl, t);
	b67_phy_ac_s26(wl, t);
	if (!t->sw)
		b67_phy_ac_i12(wl);
	b67_phy_ac_s27(wl, t);
	if (!t->sw)
		b67_phy_ac_i13(wl);
	b67_phy_ac_s28(wl, t);
	b67_phy_ac_s29(wl, t);
	b67_phy_ac_s30(wl, t);
	if (!t->sw)
		b67_phy_ac_i14(wl);
	b67_phy_ac_s31(wl, t);
	b67_phy_ac_s32(wl, t);
	if (t->sw)
		b67_phy_ac_w06(wl, t);
	b67_phy_ac_s33(wl, t);
	if (!t->sw)
		b67_phy_ac_i15(wl);
	if (t->sw)
		b67_phy_ac_w07(wl, t);
	b67_phy_ac_s34(wl, t);

	return wl->ac.timeouts == timeouts ? 0 : -ETIMEDOUT;
}
/* gen.py: end */

static const struct b67_phy_ac_chan *b67_phy_ac_find_chan(u16 chanspec)
{
	unsigned int i;

	for (i = 0; i < b67_phy_ac_n_chans; i++)
		if (b67_phy_ac_chans[i].chanspec == chanspec)
			return &b67_phy_ac_chans[i];
	return NULL;
}

int b67_phy_ac_init_chanspec(struct b67_wl *wl, u16 chanspec)
{
	struct b67_phy_ac_tune t = { .c = b67_phy_ac_find_chan(chanspec) };

	if (!t.c)
		return -EINVAL;
	return b67_phy_ac_run_phases(wl, &t);
}

int b67_phy_ac_switch_chanspec(struct b67_wl *wl, u16 chanspec)
{
	struct b67_phy_ac_tune t = {
		.c = b67_phy_ac_find_chan(chanspec),
		.sw = true,
	};

	if (!t.c)
		return -EINVAL;
	return b67_phy_ac_run_phases(wl, &t);
}
