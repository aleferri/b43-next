// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Broadcom 802.11ax wireless driver
 * The AC-PHY of the BCM4366c0
 *
 * The init of an up on 5 GHz at 20, 40 and 80 MHz, and the channel switch
 * at 20 MHz, for the chanspecs of b67_phy_ac_chans[]: 36 to 64, 100 to 144
 * and 149 to 165 at 20 MHz, those of the ups at 40 and 80 MHz. They follow
 * the accesses of the chip's own firmware one by one, in its order
 * (b43-next-traces bcm43664-rev4/askey-rtv1907: traces/efw-full, a scan at
 * 20 MHz, and the ups of traces/efw-sweep and efw-sweep-dfs20).
 *
 * The sequence is the firmware's, op for op, against its captures
 * (test/b67_phy_ac). Its phases are named after b43's AC-PHY rev 1, the
 * AX-PHY's in phy_ax.c and wl's of this family, where the capture's
 * accesses match them; "Inference" marks a name the capture alone does not
 * prove. A value is a constant where every chanspec has the same, the
 * bandwidth's (b67_phy_ac_bws[]) where each bandwidth has one, otherwise a
 * field of the chanspec's row; where the init has its own, it is
 * b67_phy_ac_sel()'s. The mask of a read-modify-write has the bits that some
 * capture changes; a rewrite is one that changes none anywhere. Where the
 * meaning of a register or a value is not known, it stays a number.
 *
 * The calibration that follows, with the MAC suspended, is phy_ac_cal.c's
 * b67_phy_ac_calibrate().
 *
 * Not here:
 *
 * - what the firmware does on chipcommon and the PMU meanwhile: the captures
 *   watched the 802.11 core's window alone;
 * - where the second write of each core's TX power loop start index comes
 *   from: it is the estimate's, as the first one, where on 6 of the 25
 *   switches of the capture the firmware writes another index;
 * - a switch to or from 40 or 80 MHz, which no capture has;
 * - the start index of each core's TX power loop that an init of another
 *   chanspec than the last one writes when it turns the loop on, before its
 *   own: the loop's estimate at the down before, which the captures do not
 *   show;
 * - the values that the firmware measures as the AP runs and an init writes
 *   (0x0324 to 0x0336, 0x0910 to 0x0d13 and 0x1640 to 0x1c48, the radio's
 *   0x0e2 and 0x0e3): the row's are those of the scan.
 */

#include <linux/bitfield.h>
#include <linux/delay.h>

#include "b67.h"
#include "main.h"
#include "phy_ac.h"
#include "tables_phy_ac.h"

#define B67_PHY_AC_POLL_LIMIT	1000

#define for_each_pll(co) \
	for ((co) = 0; (co) < B67_RADIO_AC_PLLS * B67_RADIO_AC_CORE_STRIDE; \
	     (co) += B67_RADIO_AC_CORE_STRIDE)

/* The channel an init or a channel switch is for */
struct b67_phy_ac_tune {
	const struct b67_phy_ac_chan *c;
	const struct b67_phy_ac_bw *bw;
	unsigned int mhz;
	bool sw;	/* a channel switch: no init went before */
	bool changed;	/* another chanspec than the last one programmed */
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

int b67_phy_ac_poll(struct b67_wl *wl, u16 reg, u16 mask, u16 val)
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
void b67_phy_ac_mac_check(struct b67_wl *wl)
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

void b67_phy_ac_reset_cca(struct b67_wl *wl)
{
	__b67_phy_ac_reset_cca(wl, 0);
}

/*
 * One RF sequence of @trigger, forced with the sequencer's overrides and bit
 * 0 of the table gate, both put back as they were: b43's
 * b43_phy_ac_force_rf_sequence() on the AC-PHY rev 1.
 */
int b67_phy_ac_rfseq(struct b67_wl *wl, u16 trigger)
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

/*
 * The index a core's TX power loop starts from: that of its estimate, at an
 * init its own
 */
static u16 b67_phy_ac_tpc_start(const struct b67_phy_ac_tune *t,
				unsigned int core)
{
	return B67_PHY_AC_TPC_START_SET |
	       FIELD_PREP(B67_PHY_AC_TPC_START_INDEX,
			  b67_phy_ac_sel(t, B67_PHY_AC_TPC_START_INIT,
					 FIELD_GET(B67_PHY_AC_TPC_EST_INDEX,
						   t->tpc_est[core])));
}

/* A read of a register, and a write of what it read */
void b67_phy_ac_rewrite(struct b67_wl *wl, u16 reg)
{
	b67_phy_rmw(wl, reg, 0, 0);
}

void b67_radio_ac_rewrite(struct b67_wl *wl, u16 reg)
{
	b67_radio_rmw(wl, reg, 0, 0);
}

/* The writes of @list in turn, each {register, value}, at offset co */
void b67_phy_ac_write_list(struct b67_wl *wl, u16 co, const u16 (*list)[2],
			   unsigned int n)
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

void b67_phy_ac_rewrite_list(struct b67_wl *wl, u16 co, const u16 *regs,
			     unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		b67_phy_ac_rewrite(wl, regs[i] + co);
}

void b67_radio_ac_rewrite_list(struct b67_wl *wl, u16 co, const u16 *regs,
			       unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		b67_radio_ac_rewrite(wl, regs[i] + co);
}

/* The writes of @vals to the @n registers from @reg on */
static void b67_radio_ac_write_run(struct b67_wl *wl, u16 reg,
				   const u16 *vals, unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		b67_radio_write(wl, reg + i, vals[i]);
}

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
	b67_radio_clear(wl, 0xc31, 0x0001);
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

/* Each core's 0x1688 to 0x1697, which an init writes before and after */
static void b67_phy_ac_1688_write(struct b67_wl *wl)
{
	static const u16 regs[][2] = {
		{ 0x1688, 0x043f }, { 0x1689, 0x043f }, { 0x168a, 0x043f },
		{ 0x168b, 0x043f }, { 0x168c, 0x043f }, { 0x168d, 0x043f },
		{ 0x168e, 0x043f }, { 0x168f, 0x043f }, { 0x1690, 0x03bf },
		{ 0x1691, 0x03bf }, { 0x1692, 0x03bf }, { 0x1693, 0x03bf },
		{ 0x1694, 0x03bf }, { 0x1695, 0x03bf }, { 0x1696, 0x03bf },
		{ 0x1697, 0x03bf },
	};
	u16 co;

	for_each_core(co)
		b67_phy_ac_write_list(wl, co, regs, ARRAY_SIZE(regs));
}

static void b67_phy_ac_1688_setup(struct b67_wl *wl)
{
	b67_phy_set(wl, 0x040a, 0x0200);
	b67_phy_ac_1688_write(wl);
}

/*
 * The RF controls' overrides of each core cleared, and their counterparts
 * set, around a channel's setup: b67_phy_ac_override_set() puts them back.
 * The AX-PHY's b67_phy_ax_override_clear() has the same bits of 0x0601 and
 * 0x0173.
 */
void b67_phy_ac_override_clear(struct b67_wl *wl)
{
	u16 co;

	b67_phy_ac_mac_check(wl);
	for_each_core(co) {
		b67_phy_clear(wl, 0x0725 + co, 0x0001);
		b67_phy_clear(wl, 0x0725 + co, 0x0200);
		b67_phy_clear(wl, 0x0725 + co, 0x0040);
	}
	for_each_core(co) {
		b67_phy_clear(wl, 0x0601 + co, 0x0100);
		b67_phy_clear(wl, 0x0601 + co, 0x0400);
		b67_phy_clear(wl, 0x0601 + co, 0x0800);
	}
	b67_phy_clear(wl, B67_PHY_AC_UNK_173, 0x0010);
	b67_phy_clear(wl, B67_PHY_AC_UNK_173, 0x0020);
	b67_phy_clear(wl, B67_PHY_AC_UNK_173, 0x0080);
	b67_phy_clear(wl, B67_PHY_AC_UNK_173, 0x0400);
	b67_phy_clear(wl, B67_PHY_AC_UNK_173, 0x0200);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_UNK_173);
	for_each_core(co)
		b67_phy_set(wl, 0x0601 + co, 0x1000);
	b67_phy_clear(wl, B67_PHY_AC_UNK_173, 0x0040);
	b67_phy_set(wl, 0x046a, 0x001e);
}

void b67_phy_ac_override_set(struct b67_wl *wl)
{
	u16 co;

	b67_phy_ac_mac_check(wl);
	for_each_core(co) {
		b67_phy_set(wl, 0x0739 + co, 0x0001);
		b67_phy_ac_rewrite(wl, 0x073a + co);
		b67_phy_set(wl, 0x073a + co, 0x0008);
		b67_phy_set(wl, 0x0725 + co, 0x0001);
		b67_phy_set(wl, 0x0725 + co, 0x0200);
		b67_phy_set(wl, 0x0725 + co, 0x0040);
	}
	for_each_core(co) {
		b67_phy_set(wl, 0x0601 + co, 0x0100);
		b67_phy_set(wl, 0x0601 + co, 0x0400);
		b67_phy_set(wl, 0x0601 + co, 0x0800);
	}
	b67_phy_set(wl, B67_PHY_AC_UNK_173, 0x0010);
	b67_phy_set(wl, B67_PHY_AC_UNK_173, 0x0020);
	b67_phy_set(wl, B67_PHY_AC_UNK_173, 0x0080);
	b67_phy_set(wl, B67_PHY_AC_UNK_173, 0x0400);
	b67_phy_set(wl, B67_PHY_AC_UNK_173, 0x0200);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_UNK_173);
	for_each_core(co)
		b67_phy_clear(wl, 0x0601 + co, 0x1000);
	b67_phy_set(wl, B67_PHY_AC_UNK_173, 0x0040);
}

/* The classifier's CCK and OFDM off, then OFDM alone on */
static void b67_phy_ac_classifier(struct b67_wl *wl, bool on)
{
	if (on)
		b67_phy_set(wl, B67_PHY_AC_CLASSCTL, B67_PHY_AC_CLASSCTL_OFDMEN);
	else
		b67_phy_clear(wl, B67_PHY_AC_CLASSCTL,
			      B67_PHY_AC_CLASSCTL_CCKEN |
			      B67_PHY_AC_CLASSCTL_OFDMEN);
}

/* Each core's clip detection, as b43's b43_phy_ac_clip_det() */
static void b67_phy_ac_clip_det(struct b67_wl *wl, bool on)
{
	u16 co;

	for_each_core(co)
		b67_phy_rmw(wl, 0x06d4 + co, B67_PHY_AC_CLIP_OFF,
			    on ? 0 : B67_PHY_AC_CLIP_OFF);
}

/*
 * The carrier search of the classifier and of each core, the clip
 * detection and the CCA, as the AX-PHY's b67_phy_ax_carrier_search(): the
 * classifier's CCK and OFDM off, then OFDM alone on
 */
void b67_phy_ac_carrier_search(struct b67_wl *wl, bool on)
{
	static const u16 regs[] = { 0x167d, 0x167c, 0x167f, 0x167e };
	unsigned int i;
	u16 co;

	b67_phy_ac_classifier(wl, on);
	for_each_core(co)
		for (i = 0; i < ARRAY_SIZE(regs); i++)
			b67_phy_rmw(wl, regs[i] + co, 0x0010, on ? 0x0010 : 0);
	b67_phy_ac_clip_det(wl, on);
	b67_phy_write(wl, B67_PHY_AC_CCA_OFF, on ? 0x0fff : 0);
}

/* What a switch keeps of the TX power loops, for their start */
static void b67_phy_ac_tpc_save(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	unsigned int core;
	u16 co;

	for (core = 0; core < B67_PHY_AC_CORES; core++) {
		co = core * B67_PHY_AC_CORE_STRIDE;
		t->tpc_est[core] = b67_phy_read(wl, B67_PHY_AC_TPC_EST + co);
		b67_phy_read(wl, B67_PHY_AC_TPC_TARGET + co);
	}
	b67_phy_ac_rewrite(wl, 0x0071);
	b67_phy_ac_rewrite(wl, 0x0074);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x00e0);
}

/*
 * The chanspec for the microcode and the RX stopped, up to the PLL. Bit 0
 * of the table gate is set until the PLL is tuned.
 */
static void b67_phy_ac_chanspec_begin(struct b67_wl *wl,
				      struct b67_phy_ac_tune *t)
{
	if (t->sw)
		b67_shm_write16(wl, B67_SHM_SHARED, B67_SHM_SH_CHAN,
				t->c->chanspec);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0024, 0xffff);
	b67_phy_read(wl, B67_PHY_AC_CORECAP);
	if (!t->sw)
		b67_phy_ac_1688_setup(wl);
	b67_phy_ac_override_clear(wl);
	b67_phy_ac_tbl_lock(wl);
	__b67_phy_ac_reset_cca(wl, B67_PHY_AC_RFSEQ_MODE_TROVER);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_read(wl, B67_PHY_AC_TBL_GATE);
	b67_phy_set(wl, B67_PHY_AC_TBL_GATE, B67_PHY_AC_TBL_GATE_BIT0);
	b67_phy_set(wl, B67_PHY_AC_BANDCTL, B67_PHY_AC_BANDCTL_5GHZ);
	b67_phy_ac_carrier_search(wl, false);
	b67_phy_ac_reset_cca(wl);
	if (t->sw)
		b67_phy_ac_tpc_save(wl, t);
	b67_phy_set(wl, B67_PHY_AC_TPC, 0x1000);
	b67_phy_clear(wl, B67_PHY_AC_TPC, 0x1000);
	if (!t->sw) {
		b67_radio_set(wl, 0x8a5, 0x0001);
		b67_radio_clear(wl, 0x8a5, 0x0001);
	}
}

/* The steps of an init (!t->sw) or a switch, in turn */
/*
 * The PLL's and the LO's values of the channel, many of the row's: which
 * of them come from a formula of the frequency is not known.
 */
static void b67_radio_ac_pll_setup(struct b67_wl *wl,
				   const struct b67_phy_ac_tune *t)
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
	static const u16 regs_89c[] = {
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
	b67_radio_ac_rewrite_list(wl, 0, regs_89c, ARRAY_SIZE(regs_89c));
	b67_radio_rmw(wl, 0xe08, 0x0080, 0x0080);
	b67_radio_rmw(wl, 0xe2c, 0x0020, 0x0020);
	b67_radio_rmw(wl, 0xe2c, 0x000b, 0x0008);
	b67_radio_rmw(wl, 0xe2d, 0x000b, 0x0008);
	b67_radio_ac_rewrite(wl, 0xc2f);
	b67_radio_rmw(wl, 0xe08, 0x0080, t->c->radio_e08);
	b67_radio_rmw(wl, 0xe09, 0x0100, 0x0100);
	b67_radio_rmw(wl, 0xe04, 0x0160, t->c->radio_e04);
}

/*
 * Inference: the VCO's calibration. What the microcode does with the three
 * values of 0x94d it is given is not known.
 */
static void b67_radio_ac_vcocal(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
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
	b67_radio_ac_poll(wl, B67_RADIO_AC_VCOCAL_STAT, B67_RADIO_AC_VCOCAL_DONE,
			  B67_RADIO_AC_VCOCAL_DONE);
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
}

/* Each core's LO path on, which a switch leaves on */
static void b67_radio_ac_lo_setup(struct b67_wl *wl,
				  const struct b67_phy_ac_tune *t)
{
	unsigned int core;

	for (core = 0; core < B67_PHY_AC_CORES; core++) {
		b67_radio_ac_rewrite(wl, 0x03c + core * B67_RADIO_AC_CORE_STRIDE);
		b67_radio_set(wl, 0x8ae, 0x1000 << core);
		b67_radio_set(wl, 0x8ae, 0x0100 << core);
	}
	b67_radio_clear(wl, 0x803, 0x0380);
	if (!t->sw)
		b67_radio_ac_rewrite(wl, 0x8ae);
}

/* Bit 0 of the table gate, set by b67_phy_ac_chanspec_begin(), cleared */
static void b67_radio_ac_chan_tune(struct b67_wl *wl,
				   struct b67_phy_ac_tune *t)
{
	b67_radio_ac_pll_setup(wl, t);
	b67_radio_ac_vcocal(wl, t);
	b67_radio_ac_lo_setup(wl, t);
	b67_phy_clear(wl, B67_PHY_AC_TBL_GATE, B67_PHY_AC_TBL_GATE_BIT0);
}

/*
 * Inference: bits of the table gate, which a switch leaves as they are, and
 * the RF sequence from reset to RX
 */
static void b67_phy_ac_reset2rx(struct b67_wl *wl)
{
	u16 co;

	b67_phy_rmw(wl, B67_PHY_AC_TBL_GATE, 0x0040, 0x0040);
	b67_phy_rmw(wl, B67_PHY_AC_TBL_GATE, 0x0080, 0x0080);
	b67_phy_rmw(wl, B67_PHY_AC_TBL_GATE, 0x0100, 0x0100);
	b67_phy_rmw(wl, B67_PHY_AC_TBL_GATE, 0x0400, 0x0400);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_TBL_GATE);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_TBL_GATE);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_TBL_GATE);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_TBL_GATE);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x0600 + co, 0x0008, 0x0008);
	}
	b67_phy_rmw(wl, B67_PHY_AC_TBL_GATE, 0x0200, 0x0200);
	b67_phy_rmw(wl, B67_PHY_AC_TBL_GATE, 0x0010, 0x0010);
	b67_phy_rmw(wl, B67_PHY_AC_TBL_GATE, 0x0001, 0x0001);
	b67_phy_rmw(wl, B67_PHY_AC_TBL_GATE, 0x0001, 0x0000);
	b67_phy_write(wl, 0x01f2, 0x00c8);
	b67_phy_write(wl, 0x0025, 0x0030);
	b67_phy_ac_rfseq(wl, B67_PHY_AC_RFSEQ_RESET2RX);
}

/* The registers that an up sets once, before its tables (b43's
 * b43_phy_ac_set_reg_on_reset() has 0x02d1, 0x02d2 and 0x0358 to 0x035a)
 */
static void b67_phy_ac_regs_on_reset(struct b67_wl *wl)
{
	static const u16 regs[] = {
		0x0401, 0x0401, 0x0401, 0x0401, 0x0160, 0x0160, 0x01b0,
	};
	u16 co;

	b67_phy_ac_rewrite(wl, 0x040f);
	b67_phy_rmw(wl, 0x0298, 0x2e00, 0x2600);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x167c + co, 0x0020, 0x0000);
		b67_phy_rmw(wl, 0x167d + co, 0x0020, 0x0000);
		b67_phy_rmw(wl, 0x167e + co, 0x0020, 0x0000);
		b67_phy_rmw(wl, 0x167f + co, 0x0020, 0x0000);
		b67_phy_rmw(wl, 0x1668 + co, 0x0018, 0x0010);
		b67_phy_rmw(wl, 0x1669 + co, 0x0018, 0x0010);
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
	b67_phy_ac_rewrite_list(wl, 0, regs, ARRAY_SIZE(regs));
	b67_phy_rmw(wl, B67_PHY_AC_RFSEQ_TRIGGER, 0x8000, 0x0000);
	b67_phy_rmw(wl, 0x001c, 0x0001, 0x0000);
	b67_phy_rmw(wl, 0x029e, 0x0002, 0x0002);
	b67_phy_write(wl, B67_PHY_AC_RFSEQ_MODE, 0x0000);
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
	b67_phy_ac_rewrite(wl, B67_PHY_AC_RXCORES);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_RXCORES);
	b67_phy_rmw(wl, B67_PHY_AC_RFSEQ_MODE, 0x0200, 0x0200);
	b67_phy_write(wl, 0x01eb, 0x0208);
	b67_phy_rmw(wl, 0x01ce, 0x0800, 0x0800);
	b67_phy_rmw(wl, 0x01ce, 0x0400, 0x0000);
	b67_phy_write(wl, 0x02dc, 0x0000);
	b67_phy_rmw(wl, 0x1128, 0x8000, 0x8000);
	b67_phy_rmw(wl, 0x112a, 0x0002, 0x0002);
	b67_phy_rmw(wl, 0x112a, 0x0001, 0x0001);
	b67_phy_rmw(wl, 0x112a, 0x0020, 0x0020);
}

/* Each core's FEM control table, at its own 0x100 of table 0x0a */
static void b67_phy_ac_femctrl_tables(struct b67_wl *wl)
{
	unsigned int core;
	u16 gate;

	gate = b67_phy_ac_tbl_lock(wl);
	for (core = 0; core < B67_PHY_AC_CORES; core++)
		b67_actab_write_bulk(wl, B67_ACTAB_FEMCTRL, core * 0x100, 16, 32,
				     b67_actab_0a_000);
	b67_phy_ac_tbl_restore(wl, gate);
}

/*
 * The TX DAC buffer's cap in the RF sequencer's table: nine stages of each
 * core in five cells, each read before it is written, as b43's
 * b43_phy_ac_analog_on_reset() on the AC-PHY rev 1. Inference: core 3's cells.
 */
static void b67_phy_ac_dacbuf_cap(struct b67_wl *wl)
{
	static const u16 blocks[B67_PHY_AC_CORES] = {
		0x3fa, 0x06a, 0x0da, 0x57a,
	};
	static const u8 words[] = { 1, 2, 4, 5 };
	unsigned int core, i;
	u16 gate, off;

	gate = b67_phy_ac_tbl_lock(wl);
	for (core = 0; core < B67_PHY_AC_CORES; core++) {
		for (i = 0; i < ARRAY_SIZE(words); i++) {
			off = blocks[core] + words[i];
			b67_actab_peek(wl, B67_ACTAB_RFSEQ, off, 16, 1);
			b67_actab_write(wl, B67_ACTAB_RFSEQ, off, 16, 0xb38);
			b67_actab_peek(wl, B67_ACTAB_RFSEQ, off, 16, 1);
			b67_actab_write(wl, B67_ACTAB_RFSEQ, off, 16, 0xe38);
		}
		b67_actab_peek(wl, B67_ACTAB_RFSEQ, blocks[core], 16, 1);
		b67_actab_write(wl, B67_ACTAB_RFSEQ, blocks[core], 16, 0x38);
	}
	b67_phy_ac_tbl_restore(wl, gate);
}

/*
 * The commands and delays of the RF sequencer's reset to RX, RX to TX and TX
 * to RX sequences (b43's offsets on the AC-PHY rev 1)
 */
static void b67_phy_ac_rfseq_tables(struct b67_wl *wl)
{
	b67_actab_write_bulk(wl, B67_ACTAB_RFSEQ, 0x020, 16, 16, b67_actab_07_020);
	b67_actab_write_bulk(wl, B67_ACTAB_RFSEQ, 0x090, 16, 16, b67_actab_07_090);
	b67_actab_write_bulk(wl, B67_ACTAB_RFSEQ, 0x000, 16, 16, b67_actab_07_000);
	b67_actab_write_bulk(wl, B67_ACTAB_RFSEQ, 0x070, 16, 16, b67_actab_07_070);
	b67_actab_write_bulk(wl, B67_ACTAB_RFSEQ, 0x010, 16, 16, b67_actab_07_010);
	b67_actab_write_bulk(wl, B67_ACTAB_RFSEQ, 0x080, 16, 16, b67_actab_07_080);
}

/* Tables 0x19, 0x14, 0x30 and 0x10, after the RF sequencer's */
static void b67_phy_ac_tables_on_reset(struct b67_wl *wl)
{
	b67_actab_write_bulk(wl, 0x19, 0x000, 32, 64, b67_actab_19_000_2);
	b67_actab_write(wl, B67_ACTAB_RFSEQ, 0x0e8, 16, 0x2b);
	b67_actab_write(wl, B67_ACTAB_RFSEQ, 0x0e7, 16, 0x28);
	b67_actab_write(wl, B67_ACTAB_RFSEQ, 0x14b, 16, 0x82c0);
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
}

/*
 * Inference: table 0x70 is the TX gain table, 128 cells of 48 bits as b43's
 * on the AC-PHY rev 1, loaded once a core; then each core's table 0x32
 * cells 0x60 to 0x62 and 0x06a0 and 0x06a1
 */
static void b67_phy_ac_txgain_table(struct b67_wl *wl)
{
	static const u16 radio_regs[] = {
		0x890, 0x891, 0x891, 0x89c, 0x89c, 0x89e, 0x89e, 0x896, 0x896,
		0x89c, 0x8a1, 0x89c, 0x8a2, 0x8a2, 0x8a1, 0x8a2, 0x8a3, 0x8a4,
		0x8a3, 0x8a3, 0x8a4, 0x8a4, 0x8a7, 0x8a9, 0x8ab, 0x8ad, 0x89c,
		0x89c,
	};
	u16 co;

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
	b67_radio_ac_rewrite_list(wl, 0, radio_regs, ARRAY_SIZE(radio_regs));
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
}

/*
 * The registers of the bandwidth, and the sequencer's second commands and
 * delays, at 0x030 to 0x0c0
 */
static void b67_phy_ac_bw_setup(struct b67_wl *wl,
				const struct b67_phy_ac_tune *t)
{
	const struct b67_phy_ac_bw *bw = t->bw;
	u16 co;

	b67_phy_ac_tbl_lock(wl);
	b67_phy_rmw(wl, 0x0076, 0x0010, 0x0010);
	b67_phy_rmw(wl, 0x0076, 0x0003, bw->phy_0076);
	b67_phy_rmw(wl, B67_PHY_AC_CLASSCTL, B67_PHY_AC_CLASSCTL_BW20,
		    bw->phy_0140);
	b67_phy_rmw(wl, 0x0164, 0x0010, bw->phy_0164);
	b67_phy_rmw(wl, 0x0180, 0x001e, bw->phy_0180);
	b67_phy_rmw(wl, 0x1141, 0x03ff, bw->phy_1141);
	b67_phy_rmw(wl, 0x1142, 0x0ebf, bw->phy_1142);
	b67_phy_rmw(wl, 0x1143, 0x003d, bw->phy_1143);
	b67_phy_rmw(wl, 0x1144, 0x0037, bw->phy_1144);
	b67_phy_rmw(wl, 0x1144, 0x3f00, bw->phy_1144_2);
	b67_phy_rmw(wl, 0x1145, 0x003b, bw->phy_1145);
	b67_phy_rmw(wl, 0x1145, 0x1b00, bw->phy_1145_2);
	b67_phy_rmw(wl, 0x1146, 0x0037, bw->phy_1144);
	b67_phy_rmw(wl, 0x1146, 0x3f00, bw->phy_1144_2);
	b67_phy_rmw(wl, 0x1147, 0x003b, bw->phy_1145);
	b67_phy_rmw(wl, 0x1147, 0x1b00, bw->phy_1145_2);
	b67_phy_rmw(wl, 0x1159, 0x0060, bw->phy_1159);
	b67_phy_rmw(wl, 0x1159, 0xec00, bw->phy_1159_2);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x1643 + co, 0x0010, bw->phy_1643);
		b67_phy_rmw(wl, 0x1644 + co, 0x1000, bw->phy_1644);
	}
	for_each_core(co)
		b67_phy_rmw(wl, 0x1645 + co, 0x00cb, bw->phy_1645);
	b67_phy_rmw(wl, 0x01ae, 0x00dc, bw->phy_01ae);
	b67_phy_rmw(wl, 0x01ae, 0x7800, bw->phy_01ae_2);
	b67_phy_rmw(wl, 0x0271, 0x003c, bw->phy_0271);
	b67_phy_rmw(wl, 0x1249, 0x012c, bw->phy_1249);
	b67_phy_rmw(wl, 0x124a, 0x01f3, bw->phy_124a);
	b67_phy_rmw(wl, 0x1259, 0x0007, bw->phy_1259);
	b67_phy_rmw(wl, 0x1259, 0x0040, bw->phy_1259_2);
	b67_phy_rmw(wl, 0x01b5, 0x001c, bw->phy_01b5);
	b67_phy_rmw(wl, 0x0250, 0x002b, bw->phy_0250);
	b67_phy_rmw(wl, 0x0261, 0x003c, bw->phy_0271);
	b67_phy_rmw(wl, 0x0262, 0x0158, bw->phy_0262);
	b67_phy_rmw(wl, 0x0263, 0x002b, bw->phy_0250);
	b67_phy_rmw(wl, 0x0312, 0x001a, bw->phy_0312);
	b67_phy_rmw(wl, 0x0313, 0x1a00, bw->phy_0313);
	for_each_core(co) {
		b67_phy_rmw(wl, 0x06ed + co, 0x001e, bw->phy_06ed);
		b67_phy_rmw(wl, 0x06ef + co, 0x007f, bw->phy_06ef);
		b67_phy_rmw(wl, 0x06ef + co, 0x3a00, bw->phy_06ef_2);
	}
	b67_phy_rmw(wl, 0x0176, 0x0020, bw->phy_0176);
	for_each_core(co)
		b67_phy_rmw(wl, 0x06ef + co, 0x007c, bw->phy_06ef_3);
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
	b67_phy_write(wl, 0x0171, bw->phy_0171);
	b67_phy_rmw(wl, 0x016e, 0x0008, bw->phy_016e);
	b67_phy_rmw(wl, 0x016e, 0x0004, bw->phy_016e_2);
	b67_phy_write(wl, 0x0197, bw->phy_0197);
	b67_phy_write(wl, 0x0198, bw->phy_0198);
	b67_phy_ac_rewrite(wl, 0x0176);
	if (t->mhz == 20) {
		b67_phy_write(wl, 0x5669, 0x2055);
		b67_phy_write(wl, 0x5668, 0x2055);
		b67_phy_rmw(wl, 0x0014, 0x0008, 0x0008);
	}
	b67_phy_rmw(wl, 0x02e0, 0x0400, bw->phy_02e0);
	b67_phy_ac_tbl_unlock(wl);
}

/* The PHY's registers and tables that an up sets once, after the PLL */
static void b67_phy_ac_on_reset(struct b67_wl *wl,
				const struct b67_phy_ac_tune *t)
{
	b67_phy_ac_reset2rx(wl);
	b67_phy_ac_regs_on_reset(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_phy_ac_femctrl_tables(wl);
	b67_phy_ac_dacbuf_cap(wl);
	b67_phy_ac_rfseq_tables(wl);
	b67_phy_ac_tables_on_reset(wl);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_txgain_table(wl);
	b67_phy_ac_bw_setup(wl, t);
}

/*
 * The channel's registers: the row's of the PHY and the radio, an RX to TX
 * and a TX to RX sequence with each core's 0x062, 0x05c and 0x073e forced,
 * and patches of the RF sequencer's table
 */
static void b67_phy_ac_chan_regs(struct b67_wl *wl,
				 const struct b67_phy_ac_tune *t)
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
	for_each_core(co)
		b67_phy_rmw(wl, 0x1637 + co, 0x4000, t->bw->phy_1637);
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
	if (t->mhz != 80)
		b67_phy_rmw(wl, 0x0164, 0x0010, 0x0000);
	b67_phy_ac_rewrite(wl, 0x030f);
	for_each_core(co) {
		b67_phy_write(wl, 0x1660 + co, 0x01ff);
		b67_phy_write(wl, 0x1661 + co, 0x01ff);
		b67_phy_write(wl, 0x1662 + co, 0x01ff);
		b67_phy_write(wl, 0x1663 + co, 0x01ff);
	}
	b67_phy_ac_rewrite(wl, 0x0164);
	b67_phy_read(wl, B67_PHY_AC_RFSEQ_CORES);
}

/*
 * The RF sequencer's TX cores, none and then all four, with an RX to TX and
 * a TX to RX sequence: as b43's b43_phy_ac_rxcore_setstate() on the AC-PHY
 * rev 1. The classifier stays as it was; the CCA is reset.
 */
static void b67_phy_ac_rxcore_setstate(struct b67_wl *wl)
{
	u16 classctl, mode;

	b67_phy_ac_mac_check(wl);
	b67_phy_read(wl, B67_PHY_AC_RXCORES);
	classctl = b67_phy_read(wl, B67_PHY_AC_CLASSCTL);
	b67_phy_read(wl, B67_PHY_AC_CLASSCTL);
	b67_phy_write(wl, B67_PHY_AC_CLASSCTL, classctl);
	b67_phy_read(wl, B67_PHY_AC_TBL_GATE);
	b67_phy_ac_tbl_lock(wl);
	b67_phy_set(wl, B67_PHY_AC_TBL_GATE, B67_PHY_AC_TBL_GATE_BIT0);
	b67_phy_read(wl, B67_PHY_AC_RFSEQ_CORES);
	mode = b67_phy_read(wl, B67_PHY_AC_RFSEQ_MODE);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_RXCORES);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_RFSEQ_CORES);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_RFSEQ_CORES);
	b67_phy_clear(wl, B67_PHY_AC_RFSEQ_CORES, B67_PHY_AC_RFSEQ_CORES_TX);
	b67_phy_set(wl, B67_PHY_AC_RFSEQ_MODE, B67_PHY_AC_RFSEQ_MODE_CORES);
	b67_phy_ac_rfseq(wl, B67_PHY_AC_RFSEQ_RX2TX);
	b67_phy_ac_rfseq(wl, B67_PHY_AC_RFSEQ_TX2RX);
	b67_phy_set(wl, B67_PHY_AC_RFSEQ_CORES, B67_PHY_AC_RFSEQ_CORES_TX);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_RFSEQ_CORES);
	b67_phy_write(wl, B67_PHY_AC_RFSEQ_MODE, mode);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_clear(wl, B67_PHY_AC_TBL_GATE, B67_PHY_AC_TBL_GATE_BIT0);
	b67_phy_write(wl, B67_PHY_AC_CLASSCTL, classctl);
	b67_phy_ac_reset_cca(wl);
}

/*
 * The CRS minimum power: 0x0321 to 0x0336, the threshold, and each core's
 * bank at 0x0710 to 0x0713, core 0's cleared, as b43's
 * b43_phy_ac_crs_min_pwr() and _prog_bank_0910() on the AC-PHY rev 1
 */
static void b67_phy_ac_crs_min_pwr(struct b67_wl *wl,
				   const struct b67_phy_ac_tune *t)
{
	static const u16 regs_071x[][2] = {
		{ 0x0710, 0x0300 }, { 0x0710, 0x0003 }, { 0x0712, 0x0300 },
		{ 0x0712, 0x0003 }, { 0x0711, 0x0003 }, { 0x0711, 0x0300 },
		{ 0x0713, 0x0003 }, { 0x0713, 0x0300 },
	};
	unsigned int i;
	u16 co;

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
	for (i = 0; i < ARRAY_SIZE(regs_071x); i++)
		b67_phy_clear(wl, regs_071x[i][0], regs_071x[i][1]);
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
}

/* 0x1640 to 0x1648 of each core, of the row and, at an init, of its own */
static void b67_phy_ac_1640_setup(struct b67_wl *wl,
				  const struct b67_phy_ac_tune *t)
{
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
}

/*
 * Inference: the RP calibration's coefficients, as b43's of table 0x11 on
 * the AC-PHY rev 1 (b43_phy_ac_rpcal_coeff()): each cell holds the
 * rotations of two bytes, one pair of cells per 5 GHz sub-band here. Where
 * the bytes come from is not known: the board's SROM rev 13 maps have other
 * rpcal words, or none.
 */
static void b67_phy_ac_rpcal_load(struct b67_wl *wl,
				  const struct b67_phy_ac_tune *t)
{
	unsigned int k;

	for (k = 0; k < 0x100; k += 2) {
		b67_actab_write_bulk(wl, B67_ACTAB_RPCAL, k, 48, 1,
				     t->c->tab_11_000);
		b67_actab_write_bulk(wl, B67_ACTAB_RPCAL, k + 1, 48, 1,
				     t->c->tab_11_001);
		b67_actab_write_bulk(wl, B67_ACTAB_RPCAL, k + 0x40, 48, 1,
				     t->c->tab_11_000);
		b67_actab_write_bulk(wl, B67_ACTAB_RPCAL, k + 0x41, 48, 1,
				     t->c->tab_11_001);
	}
}

/*
 * The channel's tables: b43's chan_tables() on the AC-PHY rev 1 has the
 * same coefficients at 0x00ec to 0x00f5 before table 0x11
 */
static void b67_phy_ac_chan_tables(struct b67_wl *wl,
				   const struct b67_phy_ac_tune *t)
{
	static const u16 regs[][2] = {
		{ 0x00ec, 0x0edb }, { 0x00ed, 0x01ab }, { 0x00ee, 0x0003 },
		{ 0x00ef, 0x0d1d }, { 0x00f0, 0x0172 }, { 0x00f1, 0x0003 },
		{ 0x00f2, 0x0c77 }, { 0x00f3, 0x00a9 }, { 0x00f4, 0x0003 },
		{ 0x00f5, 0x0082 },
	};

	b67_phy_ac_rewrite(wl, B67_PHY_AC_RFSEQ_CORES);
	b67_phy_ac_rewrite(wl, 0x03a9);
	b67_phy_ac_write_list(wl, 0, regs, ARRAY_SIZE(regs));
	b67_phy_ac_tbl_lock(wl);
	b67_phy_ac_rpcal_load(wl, t);
	b67_phy_ac_tbl_unlock(wl);
	b67_radio_ac_rewrite(wl, 0xcbd);
	b67_radio_ac_rewrite(wl, 0xcb3);
	b67_radio_ac_rewrite(wl, 0xccc);
	b67_radio_ac_rewrite(wl, 0xcc0);
}

/* The channel's PHY; an up reads the TSF after it, a switch later */
static void b67_phy_ac_chan_setup(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	if (!t->sw)
		b67_phy_ac_on_reset(wl, t);
	b67_phy_ac_chan_regs(wl, t);
	b67_phy_ac_rxcore_setstate(wl);
	b67_phy_ac_crs_min_pwr(wl, t);
	b67_phy_ac_1640_setup(wl, t);
	b67_phy_ac_rxcore_setstate(wl);
	b67_phy_ac_chan_tables(wl, t);
	if (!t->sw) {
		b67_read32(wl, B67_MMIO_REV3PLUS_TSF_LOW);
		b67_read32(wl, B67_MMIO_REV3PLUS_TSF_HIGH);
	}
}

/* Table 0x15's cells of each core at 0x008, and its 0x0730 */
static void b67_phy_ac_tab15_load(struct b67_wl *wl)
{
	unsigned int core;

	for (core = 0; core < B67_PHY_AC_CORES; core++) {
		b67_actab_write_cells(wl, 0x15, 0x008 + core * 0x18, 16, 6,
				      b67_actab_15_008);
		b67_phy_ac_rewrite(wl, 0x0730 + core * B67_PHY_AC_CORE_STRIDE);
	}
}

/* Table 0x5e of a core, at 0x010 to 0x060 */
static void b67_phy_ac_tab5e_load(struct b67_wl *wl, unsigned int core)
{
	u16 id = 0x5e + core * B67_ACTAB_CORE_STRIDE;

	b67_actab_write_bulk(wl, id, 0x010, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, id, 0x050, 16, 7, b67_actab_5e_010);
	b67_actab_write_bulk(wl, id, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, id, 0x060, 16, 13, b67_actab_5e_020);
}

/*
 * Every core's gains of table 0x5e and its gain tables at 0x008 and 0x010,
 * and with @mixers at 0x020: as the AX-PHY's b67_phy_ax_gainlimits()
 */
static void b67_phy_ac_gainlimits(struct b67_wl *wl, bool mixers)
{
	unsigned int core, pass;
	u16 gate;

	for (pass = 0; pass < 2; pass++)
		for (core = 0; core < B67_PHY_AC_CORES; core++)
			b67_phy_ac_tab5e_load(wl, core);
	gate = b67_phy_ac_tbl_lock(wl);
	b67_phy_ac_tab15_load(wl);
	for (core = 0; core < B67_PHY_AC_CORES; core++) {
		b67_actab_write_bulk(wl, B67_ACTAB_GAIN(core), 0x008, 16, 6,
				     b67_actab_44_008);
		b67_actab_write_bulk(wl, B67_ACTAB_GAINBITS(core), 0x008, 16, 6,
				     b67_actab_45_008);
	}
	b67_phy_ac_tbl_restore(wl, gate);
	gate = b67_phy_ac_tbl_lock(wl);
	b67_phy_ac_tab15_load(wl);
	for (core = 0; core < B67_PHY_AC_CORES; core++) {
		b67_actab_write_bulk(wl, B67_ACTAB_GAIN(core), 0x010, 16, 7,
				     b67_actab_44_010);
		b67_actab_write_bulk(wl, B67_ACTAB_GAINBITS(core), 0x010, 16, 7,
				     b67_actab_45_010);
	}
	b67_phy_ac_tbl_restore(wl, gate);
	if (!mixers)
		return;
	gate = b67_phy_ac_tbl_lock(wl);
	for (core = 0; core < B67_PHY_AC_CORES; core++) {
		u16 id = 0x5e + core * B67_ACTAB_CORE_STRIDE;

		b67_actab_write_bulk(wl, B67_ACTAB_GAIN(core), 0x020, 16, 13,
				     b67_actab_44_020);
		b67_actab_write_bulk(wl, B67_ACTAB_GAINBITS(core), 0x020, 16, 13,
				     b67_actab_45_020);
		b67_actab_write_bulk(wl, id, 0x020, 16, 13, b67_actab_5e_020);
		b67_actab_write_bulk(wl, id, 0x060, 16, 13, b67_actab_5e_020);
	}
	b67_phy_ac_tbl_restore(wl, gate);
}

/*
 * A core's gain tables, with every core's again in between; an init then
 * reads some of them back. As the AX-PHY's b67_phy_ax_gaintbl_setup().
 */
static void b67_phy_ac_gaintbl_core(struct b67_wl *wl,
				    const struct b67_phy_ac_tune *t,
				    unsigned int core)
{
	u16 co = core * B67_PHY_AC_CORE_STRIDE;
	u16 gain = B67_ACTAB_GAIN(core), bits = B67_ACTAB_GAINBITS(core);
	u16 id = 0x5e + core * B67_ACTAB_CORE_STRIDE;

	b67_phy_clear(wl, 0x06f9 + co, 0x0900);
	b67_phy_ac_rewrite(wl, 0x06f9 + co);
	b67_actab_write_bulk(wl, gain, 0x000, 16, 2, b67_actab_44_000);
	b67_actab_write_bulk(wl, gain, 0x000, 16, 2, b67_actab_44_000);
	b67_actab_write_bulk(wl, bits, 0x000, 16, 2, b67_actab_32_060);
	b67_actab_write_bulk(wl, id, 0x000, 16, 2, b67_actab_32_060);
	b67_actab_write_bulk(wl, id, 0x040, 16, 2, b67_actab_32_060);
	b67_actab_write_bulk(wl, 0x15, 0x010 + core * 0x18, 16, 7,
			     b67_actab_15_010);
	b67_phy_ac_gainlimits(wl, true);
	b67_actab_write_bulk(wl, gain, 0x070, 16, 3, b67_actab_44_070);
	b67_actab_write_bulk(wl, bits, 0x070, 16, 3, b67_actab_45_070);
	b67_actab_write_bulk(wl, id, 0x070, 16, 3, b67_actab_5e_070);
	b67_actab_write_bulk(wl, id, 0x0b0, 16, 3, b67_actab_5e_070);
	b67_phy_write(wl, 0x06fa + co, 0x001d);
	b67_phy_ac_rewrite(wl, 0x040f);
	b67_actab_write(wl, 0x15, 0x00e + core * 0x18, 16, 0x6);
	b67_actab_write(wl, bits, 0x006, 16, 0x6);
	if (t->sw)
		return;
	b67_actab_peek(wl, bits, 0x000, 16, 1);
	b67_actab_peek(wl, bits, 0x020, 16, 10);
	b67_actab_peek(wl, gain, 0x060, 16, 8);
	b67_actab_peek(wl, gain, 0x070, 16, 8);
	b67_actab_peek(wl, bits, 0x060, 16, 8);
	b67_actab_peek(wl, bits, 0x070, 16, 8);
}

/* The RX gain tables. A switch then reads the TSF, as an init earlier. */
static void b67_phy_ac_gain_tables(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	unsigned int core;
	u16 saved;

	b67_phy_ac_tbl_lock(wl);
	saved = b67_phy_read(wl, B67_PHY_AC_UNK_16C);
	b67_phy_set(wl, B67_PHY_AC_UNK_16C, 0x0040);
	b67_phy_ac_gainlimits(wl, false);
	for (core = 0; core < B67_PHY_AC_CORES; core++)
		b67_phy_ac_gaintbl_core(wl, t, core);
	b67_phy_write(wl, B67_PHY_AC_UNK_16C, saved);
	b67_phy_ac_tbl_unlock(wl);
	if (t->sw) {
		b67_read32(wl, B67_MMIO_REV3PLUS_TSF_LOW);
		b67_read32(wl, B67_MMIO_REV3PLUS_TSF_HIGH);
	}
}

/*
 * Inference: the AGC's two settings, which an up and a switch load one after
 * the other, with the RX gain tables and each core's clip thresholds of
 * each (the AX-PHY's b67_phy_ax_06dc_setup() is alike)
 */
struct b67_phy_ac_agc {
	u16 r0730;
	const u16 *gain_010, *bits_010, *gain_020, *bits_020;
	const u16 *core_gain_020, *core_bits_020;
	u16 r06dc, r06dd;
	u16 rfseq_f9, rfseq_f6;
	u16 r06de, r06e0, r06e4, r06e2;
};

static const struct b67_phy_ac_agc b67_phy_ac_agcs[] = {
	{
		.r0730 = 0x0008,
		.gain_010 = b67_actab_44_010_2, .bits_010 = b67_actab_45_010_2,
		.gain_020 = b67_actab_44_020_2, .bits_020 = b67_actab_45_020_2,
		.core_gain_020 = b67_actab_44_020_2,
		.core_bits_020 = b67_actab_45_020_2,
		.r06dc = 0x0398, .r06dd = 0x3204,
		.rfseq_f9 = 0x41cc, .rfseq_f6 = 0x0063,
		.r06de = 0x0386, .r06e0 = 0x0382, .r06e4 = 0x0384, .r06e2 = 0x0384,
	}, {
		.r0730 = 0x0010,
		.gain_010 = b67_actab_44_010, .bits_010 = b67_actab_45_010,
		.gain_020 = b67_actab_44_020, .bits_020 = b67_actab_45_020,
		.core_gain_020 = b67_actab_44_020_3,
		.core_bits_020 = b67_actab_45_020_3,
		.r06dc = 0x03a8, .r06dd = 0x1204,
		.rfseq_f9 = 0x41d4, .rfseq_f6 = 0x0061,
		.r06de = 0x00a8, .r06e0 = 0x00a4, .r06e4 = 0x0028, .r06e2 = 0x0028,
	},
};

/* The RF sequencer's words of each core: core 3's are elsewhere */
static const u16 b67_phy_ac_rfseq_f9[B67_PHY_AC_CORES] = {
	0x0f9, 0x0fa, 0x0fb, 0x509,
};

static const u16 b67_phy_ac_rfseq_f6[B67_PHY_AC_CORES] = {
	0x0f6, 0x0f7, 0x0f8, 0x506,
};

/* Every core's RX gains of a setting */
static void b67_phy_ac_agc_gains(struct b67_wl *wl,
				 const struct b67_phy_ac_agc *p)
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
	b67_phy_rmw(wl, 0x0730, 0x0018, p->r0730);
	b67_actab_write_cells(wl, 0x15, 0x020, 16, 6, b67_actab_15_008);
	b67_phy_rmw(wl, 0x0930, 0x0018, p->r0730);
	b67_actab_write_cells(wl, 0x15, 0x038, 16, 6, b67_actab_15_008);
	b67_phy_rmw(wl, 0x0b30, 0x0018, p->r0730);
	b67_actab_write_cells(wl, 0x15, 0x050, 16, 6, b67_actab_15_008);
	b67_phy_rmw(wl, 0x0d30, 0x0018, p->r0730);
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
	b67_actab_write_bulk(wl, 0x44, 0x010, 16, 7, p->gain_010);
	b67_actab_write_bulk(wl, 0x45, 0x010, 16, 7, p->bits_010);
	b67_actab_write_bulk(wl, 0x64, 0x010, 16, 7, p->gain_010);
	b67_actab_write_bulk(wl, 0x65, 0x010, 16, 7, p->bits_010);
	b67_actab_write_bulk(wl, 0x84, 0x010, 16, 7, p->gain_010);
	b67_actab_write_bulk(wl, 0x85, 0x010, 16, 7, p->bits_010);
	b67_actab_write_bulk(wl, 0xa4, 0x010, 16, 7, p->gain_010);
	b67_actab_write_bulk(wl, 0xa5, 0x010, 16, 7, p->bits_010);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk(wl, 0x44, 0x020, 16, 13, p->gain_020);
	b67_actab_write_bulk(wl, 0x45, 0x020, 16, 13, p->bits_020);
	b67_actab_write_bulk(wl, 0x5e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x5e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x64, 0x020, 16, 13, p->gain_020);
	b67_actab_write_bulk(wl, 0x65, 0x020, 16, 13, p->bits_020);
	b67_actab_write_bulk(wl, 0x7e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x7e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x84, 0x020, 16, 13, p->gain_020);
	b67_actab_write_bulk(wl, 0x85, 0x020, 16, 13, p->bits_020);
	b67_actab_write_bulk(wl, 0x9e, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0x9e, 0x060, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xa4, 0x020, 16, 13, p->gain_020);
	b67_actab_write_bulk(wl, 0xa5, 0x020, 16, 13, p->bits_020);
	b67_actab_write_bulk(wl, 0xbe, 0x020, 16, 13, b67_actab_5e_020);
	b67_actab_write_bulk(wl, 0xbe, 0x060, 16, 13, b67_actab_5e_020);
	b67_phy_ac_tbl_unlock(wl);
}

/* A table write under its own lock */
static void b67_phy_ac_agc_tab(struct b67_wl *wl, u16 id, u16 offset,
			       size_t len, const u16 *cells)
{
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_bulk_locked(wl, id, offset, 16, len, cells);
	b67_phy_ac_tbl_unlock(wl);
}

/*
 * A core's gains and clip thresholds of a setting, with its bandwidth's bit
 * 2 of 0x06ee and the radio's 0x0b6. The second time a setting is loaded its
 * read-modify-writes change nothing.
 */
static void b67_phy_ac_agc_core(struct b67_wl *wl,
				const struct b67_phy_ac_agc *p,
				unsigned int core, u16 r06ee, u16 radio_0b6)
{
	u16 co = core * B67_PHY_AC_CORE_STRIDE;
	u16 gain = B67_ACTAB_GAIN(core), bits = B67_ACTAB_GAINBITS(core);
	const u16 regs[][2] = {
		{ 0x06de + co, p->r06de }, { 0x06df + co, 0x0204 },
		{ 0x06e0 + co, p->r06e0 }, { 0x06e1 + co, 0x0204 },
		{ 0x06e4 + co, p->r06e4 }, { 0x06e5 + co, 0x0208 },
		{ 0x06e2 + co, p->r06e2 }, { 0x06e3 + co, 0x0208 },
	};
	unsigned int i;

	b67_phy_ac_agc_tab(wl, bits, 0x008, 6, b67_actab_45_008);
	b67_phy_ac_agc_tab(wl, gain, 0x008, 6, b67_actab_44_008);
	b67_phy_ac_agc_tab(wl, bits, 0x010, 7, p->bits_010);
	b67_phy_ac_agc_tab(wl, gain, 0x010, 7, p->gain_010);
	b67_phy_ac_agc_tab(wl, bits, 0x020, 13, p->core_bits_020);
	b67_phy_ac_agc_tab(wl, gain, 0x020, 13, p->core_gain_020);
	b67_phy_write(wl, 0x06dc + co, p->r06dc);
	b67_phy_write(wl, 0x06dd + co, p->r06dd);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, B67_ACTAB_RFSEQ, b67_phy_ac_rfseq_f9[core],
			       16, p->rfseq_f9);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_peek_locked(wl, 0x15, 0x00c + core * 0x18, 16, 1);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, B67_ACTAB_RFSEQ, b67_phy_ac_rfseq_f6[core],
			       16, p->rfseq_f6);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_write_list(wl, 0, regs, ARRAY_SIZE(regs));
	for (i = 0; i < 5; i++)
		b67_phy_read(wl, 0x06dc + co);
	b67_phy_rmw(wl, 0x06ee + co, 0x0003, 0x0002);
	b67_phy_set(wl, 0x06ee + co, 0x0010);
	b67_radio_set(wl, 0x0db + core * B67_RADIO_AC_CORE_STRIDE, 0x0200);
	b67_phy_read(wl, 0x06dc + co);
	b67_phy_rmw(wl, 0x06ee + co, 0x0004, r06ee);
	b67_radio_rmw(wl, 0x0b6 + core * B67_RADIO_AC_CORE_STRIDE, 0x0030,
		      radio_0b6);
}

/*
 * A setting loaded twice into every core, then 0x0321 to 0x125a, those of
 * the bandwidth's
 */
static void b67_phy_ac_agc_setting(struct b67_wl *wl,
				   const struct b67_phy_ac_tune *t,
				   const struct b67_phy_ac_agc *p,
				   u16 r06ee, u16 radio_0b6)
{
	const struct b67_phy_ac_bw *bw = t->bw;
	unsigned int core, pass;

	for (pass = 0; pass < 2; pass++) {
		b67_phy_ac_rewrite(wl, 0x01aa);
		b67_phy_read(wl, 0x06e8);
		for (core = 0; core < B67_PHY_AC_CORES; core++)
			b67_phy_ac_agc_core(wl, p, core, r06ee, radio_0b6);
		b67_phy_read(wl, 0x06dc);
		b67_phy_read(wl, 0x06dd);
	}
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
	b67_phy_rmw(wl, 0x1141, 0x028c, bw->phy_1141_2);
	b67_phy_rmw(wl, 0x1142, 0x0ff3, bw->phy_1142_2);
	b67_phy_rmw(wl, 0x1143, 0x0028, bw->phy_1143_2);
	b67_phy_rmw(wl, 0x1144, 0x007f, bw->phy_1144_3);
	b67_phy_rmw(wl, 0x1144, 0x3f00, bw->phy_1144_4);
	b67_phy_rmw(wl, 0x1145, 0x000f, bw->phy_1145_3);
	b67_phy_rmw(wl, 0x1145, 0x3f00, bw->phy_1145_4);
	b67_phy_rmw(wl, 0x1146, 0x007f, bw->phy_1144_3);
	b67_phy_rmw(wl, 0x1146, 0x3f00, bw->phy_1144_4);
	b67_phy_rmw(wl, 0x1147, 0x000f, bw->phy_1145_3);
	b67_phy_rmw(wl, 0x1147, 0x3f00, bw->phy_1145_4);
	b67_phy_ac_rewrite(wl, 0x1159);
	b67_phy_rmw(wl, 0x1153, 0x001a, 0x001a);
	b67_phy_rmw(wl, 0x125a, 0x0019, 0x0011);
	b67_phy_write(wl, 0x1244, 0x3344);
	b67_phy_write(wl, 0x1245, 0x262a);
}

/*
 * Each core's AGC registers copied to its bank at 0x1720 (the AX-PHY's
 * b67_phy_ax_1720_copy()), between the two settings
 */
static void b67_phy_ac_agc_copy(struct b67_wl *wl)
{
	static const u16 list1[] = {
		0x02d1, 0x02d1, 0x02d1, 0x02d1, 0x02d2, 0x02d2, 0x02d2, 0x02d2,
	};
	static const u16 regs[] = {
		0x06ed, 0x06ef, 0x06ee, 0x06dc, 0x06dd, 0x06de, 0x06df, 0x06e0,
		0x06e1, 0x06e2, 0x06e3, 0x06e4, 0x06e5, 0x079b, 0x06fe, 0x06e8,
		0x06d0, 0x06d1, 0x06d3, 0x06d7, 0x06ea, 0x06f2, 0x06f0, 0x06e6,
	};
	unsigned int i;
	u16 co;

	b67_phy_write(wl, 0x1246, 0x3344);
	b67_phy_write(wl, 0x1247, 0x262a);
	b67_phy_ac_rewrite_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_read(wl, B67_PHY_AC_TBL_GATE);
	b67_phy_ac_mac_check(wl);
	b67_phy_set(wl, B67_PHY_AC_TBL_GATE, B67_PHY_AC_TBL_GATE_LOCK);
	for_each_core(co)
		for (i = 0; i < ARRAY_SIZE(regs); i++)
			b67_phy_write(wl, 0x1720 + i + co,
				      b67_phy_read(wl, regs[i] + co));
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

static void b67_phy_ac_agc_end(struct b67_wl *wl)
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
	b67_phy_read(wl, B67_PHY_AC_TBL_GATE);
	b67_phy_ac_mac_check(wl);
	b67_phy_set(wl, B67_PHY_AC_TBL_GATE, B67_PHY_AC_TBL_GATE_LOCK);
	b67_phy_ac_tbl_unlock(wl);
	b67_radio_read(wl, 0x94e);
	b67_radio_ac_rewrite_list(wl, 0, list2, ARRAY_SIZE(list2));
}

/*
 * The AGC's first setting, kept in each core's bank, then the second; an up
 * and a switch alike
 */
static void b67_phy_ac_agc(struct b67_wl *wl, const struct b67_phy_ac_tune *t)
{
	b67_phy_ac_agc_gains(wl, &b67_phy_ac_agcs[0]);
	b67_phy_ac_agc_setting(wl, t, &b67_phy_ac_agcs[0], t->bw->phy_06ee,
			       t->bw->radio_0b6);
	b67_phy_ac_agc_copy(wl);
	b67_phy_ac_agc_gains(wl, &b67_phy_ac_agcs[1]);
	b67_phy_ac_agc_setting(wl, t, &b67_phy_ac_agcs[1], 0,
			       t->bw->radio_0b6_2);
	b67_phy_ac_agc_end(wl);
}

/*
 * Inference: each core's filters of the bandwidth, which an up sets once.
 * 0x0e2, 0x0e3 and 0x0e7 take values of the RC calibration's results, which
 * are measured: these are those of most ups, at 20 and at 40 MHz.
 */
struct b67_radio_ac_rxlpf_rc {
	u16 r0e2, r0e2_2, r0e3, r0e7;
};

static const struct b67_radio_ac_rxlpf_rc b67_radio_ac_rxlpf_rcs[] = {
	{ .r0e2 = 0x0021, .r0e2_2 = 0x0a80, .r0e3 = 0x0010, .r0e7 = 0x010c },
	{ .r0e2 = 0x0041, .r0e2_2 = 0x1480, .r0e3 = 0x0023, .r0e7 = 0x00a0 },
};

static void b67_radio_ac_rxlpf_20_40(struct b67_wl *wl,
				     const struct b67_phy_ac_tune *t, u16 co)
{
	const struct b67_radio_ac_rxlpf_rc *rc =
		&b67_radio_ac_rxlpf_rcs[t->mhz == 40];
	const struct b67_phy_ac_bw *bw = t->bw;

	b67_radio_clear(wl, 0x0ee + co, 0x0100);
	b67_radio_set(wl, 0x0f2 + co, 0x0400);
	b67_radio_rmw(wl, 0x0e5 + co, 0x0071, bw->radio_0e5);
	b67_radio_rmw(wl, 0x0e5 + co, 0x7800, bw->radio_0e5_2);
	b67_radio_rmw(wl, 0x0e6 + co, 0x0058, bw->radio_0e6);
	b67_radio_rmw(wl, 0x0e6 + co, 0x5800, bw->radio_0e6_2);
	b67_radio_ac_rewrite(wl, 0x0e7 + co);
	b67_radio_ac_rewrite(wl, 0x0e8 + co);
	b67_radio_ac_rewrite(wl, 0x0e8 + co);
	b67_radio_rmw(wl, 0x0e1 + co, 0x02b7, bw->radio_0e1);
	b67_radio_rmw(wl, 0x0e2 + co, 0x007f, rc->r0e2);
	b67_radio_rmw(wl, 0x0e2 + co, 0x1f80, rc->r0e2_2);
	b67_radio_rmw(wl, 0x0e3 + co, 0x0033, rc->r0e3);
	b67_radio_rmw(wl, 0x0ec + co, 0x001f, bw->radio_0ec);
	b67_radio_rmw(wl, 0x0ec + co, 0x0e80, bw->radio_0ec_2);
	b67_radio_rmw(wl, 0x0ed + co, 0x001f, bw->radio_0ed);
	b67_radio_rmw(wl, 0x0ed + co, 0x0180, 0x0100);
	b67_radio_rmw(wl, 0x0e4 + co, 0x0fc0, bw->radio_0e4);
	b67_radio_rmw(wl, 0x0e7 + co, 0x01ac, rc->r0e7);
	b67_radio_rmw(wl, 0x0e3 + co, 0x1b00, 0x0b00);
	b67_radio_rmw(wl, 0x0ef + co, 0x0002, bw->radio_0ef);
	b67_radio_rmw(wl, 0x0ef + co, 0x0060, bw->radio_0ef_2);
}

/* At 80 MHz: 0x0ee and 0x0ea instead of 0x0ec, 0x0ed and 0x0ef */
static void b67_radio_ac_rxlpf_80(struct b67_wl *wl, u16 co)
{
	b67_radio_ac_rewrite(wl, 0x0e0 + co);
	b67_radio_ac_rewrite(wl, 0x0e0 + co);
	b67_radio_rmw(wl, 0x0e5 + co, 0x0041, 0x0040);
	b67_radio_rmw(wl, 0x0e5 + co, 0x7000, 0x6000);
	b67_radio_rmw(wl, 0x0e6 + co, 0x0050, 0x0040);
	b67_radio_rmw(wl, 0x0e6 + co, 0x5000, 0x4000);
	b67_radio_ac_rewrite(wl, 0x0e7 + co);
	b67_radio_ac_rewrite(wl, 0x0e8 + co);
	b67_radio_ac_rewrite(wl, 0x0e8 + co);
	b67_radio_ac_rewrite(wl, 0x0e9 + co);
	b67_radio_set(wl, 0x0ee + co, 0x0040);
	b67_radio_set(wl, 0x0ee + co, 0x3000);
	b67_radio_set(wl, 0x0ee + co, 0x0600);
	b67_radio_set(wl, 0x0f2 + co, 0x0400);
	b67_radio_ac_rewrite(wl, 0x0ee + co);
	b67_radio_ac_rewrite(wl, 0x0ea + co);
	b67_radio_rmw(wl, 0x0e1 + co, 0x0066, 0x0040);
	b67_radio_set(wl, 0x0e1 + co, 0x0280);
	b67_radio_rmw(wl, 0x0e2 + co, 0x007f, 0x0047);
	b67_radio_rmw(wl, 0x0e2 + co, 0x3080, 0x2080);
	b67_radio_rmw(wl, 0x0e3 + co, 0x001b, 0x001a);
	b67_radio_rmw(wl, 0x0e3 + co, 0x3700, 0x2700);
	b67_radio_set(wl, 0x0e4 + co, 0x0031);
	b67_radio_clear(wl, 0x0e4 + co, 0x0440);
	b67_radio_clear(wl, 0x0e7 + co, 0x00b4);
}

static void b67_radio_ac_rxlpf_setup(struct b67_wl *wl,
				     const struct b67_phy_ac_tune *t)
{
	static const u16 regs_0e0[] = { 0x0e0, 0x0e0, 0x0eb };
	u16 co;

	b67_phy_ac_reset_cca(wl);
	for_each_core(co) {
		b67_radio_ac_rewrite_list(wl, co, regs_0e0, ARRAY_SIZE(regs_0e0));
		b67_radio_set(wl, 0x0e0 + co, 0x0020);
		b67_radio_ac_rewrite(wl, 0x0e9 + co);
		if (t->mhz == 80)
			b67_radio_ac_rxlpf_80(wl, co);
		else
			b67_radio_ac_rxlpf_20_40(wl, t, co);
		b67_radio_ac_write_run(wl, 0x0fb + co, t->bw->radio_0fb, 82);
	}
}

/*
 * Inference: each core's TX LPF in the radio, the same at every width on 5
 * GHz. The receiver's is the radio's own, set with the bandwidth at an up.
 */
static void b67_phy_ac_txlpf(struct b67_wl *wl)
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
}

/*
 * Inference: the TX gains, each core's radio TX path and the RF sequencer's
 * gain words (the AX-PHY's b67_phy_ax_txgain() writes the same words of
 * table 0x07). A switch's are those of table 0x70's nominal entry of the
 * subband programmed before; an init's are its own, after a read of its
 * subband's entry: so in every capture. At 80 MHz 0x00c4 to 0x00cb too:
 * the first up at 80 MHz after 40 MHz writes others.
 */
static void b67_phy_ac_txgain(struct b67_wl *wl,
			      const struct b67_phy_ac_tune *t)
{
	static const u16 regs_80[][2] = {
		{ 0x00c4, 0x0f93 }, { 0x00c5, 0x036e }, { 0x00c7, 0x0df7 },
		{ 0x00c8, 0x0257 }, { 0x00ca, 0x0be2 }, { 0x00cb, 0x016c },
	};
	/* An init's, at either subband: entry 0x30's of table 0x70 */
	static const struct b67_phy_ac_gain init_gain = {
		.rf = { 0xff07, 0x400f, 0x0000 },
		.bbmult = 0x002f,
	};
	unsigned int core;
	u16 index;
	u16 co;

	b67_shm_write16(wl, B67_SHM_SHARED, 0x0190, 0x0099);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0192, 0x0066);
	if (t->mhz == 80)
		b67_phy_ac_write_list(wl, 0, regs_80, ARRAY_SIZE(regs_80));
	for_each_core(co) {
		b67_radio_ac_rewrite(wl, 0x031 + co);
		b67_radio_rmw(wl, 0x03e + co, 0x0008, 0x0008);
		b67_radio_rmw(wl, 0x031 + co, 0x0018, 0x0018);
		b67_radio_rmw(wl, 0x03e + co, 0x0002, 0x0002);
	}
	b67_phy_ac_rewrite(wl, 0x040a);
	index = b67_phy_ac_txgain_nominal(t->sw ? wl->ac.chanspec :
						  t->c->chanspec);
	for (core = 0; core < B67_PHY_AC_CORES; core++) {
		b67_phy_ac_tbl_lock(wl);
		if (t->sw)
			b67_phy_ac_txgain_load(wl, core, index);
		else
			b67_phy_ac_txgain_set(wl, core, index, &init_gain);
		b67_phy_ac_tbl_unlock(wl);
		b67_phy_ac_tbl_lock(wl);
		b67_phy_ac_tbl_unlock(wl);
	}
	wl->ac.txgain_index = index;
	b67_phy_read(wl, B67_PHY_AC_TPC);
}

static void b67_phy_ac_tpc_est_read(struct b67_wl *wl,
				    struct b67_phy_ac_tune *t)
{
	unsigned int core;

	for (core = 0; core < B67_PHY_AC_CORES; core++)
		t->tpc_est[core] = b67_phy_read(wl, B67_PHY_AC_TPC_EST +
						core * B67_PHY_AC_CORE_STRIDE);
}

static void b67_phy_ac_tpc_start_write(struct b67_wl *wl,
				       const struct b67_phy_ac_tune *t)
{
	unsigned int core;

	for (core = 0; core < B67_PHY_AC_CORES; core++)
		b67_phy_rmw(wl, B67_PHY_AC_TPC_START +
			    core * B67_PHY_AC_CORE_STRIDE,
			    B67_PHY_AC_TPC_START_SET |
			    B67_PHY_AC_TPC_START_INDEX,
			    b67_phy_ac_tpc_start(t, core));
}

/*
 * The hardware TX power loop off, each core's TSSI path in the radio and a
 * TX pulse of each core (the AX-PHY's __b67_phy_ax_tx_pulse()), the loop on
 * again. A switch keeps each core's estimate and restarts its loop there.
 */
static void b67_phy_ac_tssi_setup(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	u16 co;

	if (t->sw)
		b67_phy_ac_tpc_est_read(wl, t);
	b67_phy_clear(wl, B67_PHY_AC_TPC, B67_PHY_AC_TPC_ON);
	b67_phy_read(wl, B67_PHY_AC_TPC);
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
	b67_phy_rmw(wl, B67_PHY_AC_TPC, 0xe000, 0xe000);
	if (t->sw)
		b67_phy_ac_tpc_start_write(wl, t);
	b67_phy_read(wl, B67_PHY_AC_TPC);
	for_each_core(co)
		b67_phy_clear(wl, 0x0678 + co, 0x0004);
}

/*
 * What an up sets once after the TSSI: 0x0402, 0x06ba, 0x1081 to 0x108c,
 * those of the bandwidth's
 */
static void b67_phy_ac_1081_setup(struct b67_wl *wl,
				  const struct b67_phy_ac_tune *t)
{
	const struct b67_phy_ac_bw *bw = t->bw;
	u16 co;

	b67_phy_rmw(wl, B67_PHY_AC_RFSEQ_TRIGGER, 0x8000, 0x8000);
	b67_phy_rmw(wl, 0x0001, 0x0080, 0x0000);
	b67_phy_rmw(wl, 0x0001, 0x001a, 0x000a);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_RFSEQ_TRIGGER);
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
	b67_phy_rmw(wl, 0x1082, 0x0007, bw->phy_1082);
	b67_phy_rmw(wl, 0x1083, 0x0003, bw->phy_1083);
	b67_phy_rmw(wl, 0x1084, 0x000f, bw->phy_1084);
	b67_phy_rmw(wl, 0x1085, 0x000f, bw->phy_1085);
	b67_phy_rmw(wl, 0x1086, 0x0007, bw->phy_1083);
	b67_phy_rmw(wl, 0x1087, 0x00fe, 0x0000);
	b67_phy_rmw(wl, 0x1088, 0x00ff, bw->phy_1088);
	b67_phy_rmw(wl, 0x1089, 0x00ff, bw->phy_1088);
	b67_phy_rmw(wl, 0x108a, 0x00ff, bw->phy_1088);
	b67_phy_rmw(wl, 0x108b, 0x00ff, bw->phy_1088);
	b67_phy_rmw(wl, 0x108c, 0x007c, bw->phy_108c);
}

/* Every core's RX gains again, as the AGC's second setting has them */
static void b67_phy_ac_gain_reload(struct b67_wl *wl)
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

static void b67_phy_ac_02a0_setup(struct b67_wl *wl)
{
	static const u16 list1[] = {
		0x02d8, 0x02d8, 0x02d7, 0x02d7, 0x02d7, 0x02d7, 0x02d6, 0x02d6,
		0x02d6, 0x02d6,
	};

	b67_phy_ac_rewrite_list(wl, 0, list1, ARRAY_SIZE(list1));
	b67_phy_write(wl, 0x02a0, 0x037f);
	b67_phy_write(wl, 0x02a1, 0x5ec0);
}

/*
 * Each core's 0x0660 and table 0x0d, of which the meaning is not known; ten
 * of its cells are the bandwidth's
 */
static void b67_phy_ac_tab0d_setup(struct b67_wl *wl,
				   const struct b67_phy_ac_tune *t)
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
	b67_actab_write_locked(wl, 0x0d, 0x044, 32,
			       t->bw->tab_0d_044);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x045, 32,
			       t->bw->tab_0d_044);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x046, 32,
			       t->bw->tab_0d_044);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x047, 32,
			       t->bw->tab_0d_044);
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
	b67_actab_write_locked(wl, 0x0d, 0x04c, 32,
			       t->bw->tab_0d_044);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x04d, 32,
			       t->bw->tab_0d_044);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x04e, 32,
			       t->bw->tab_0d_044);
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
	b67_actab_write_locked(wl, 0x0d, 0x054, 32,
			       t->bw->tab_0d_044);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x055, 32,
			       t->bw->tab_0d_044);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write_locked(wl, 0x0d, 0x056, 32,
			       t->bw->tab_0d_044);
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
}

/* A pulse of bit 5 of each core's 0x06ba */
void b67_phy_ac_06ba_pulse(struct b67_wl *wl)
{
	u16 co;

	for_each_core(co) {
		b67_phy_ac_rewrite(wl, 0x06ba + co);
		b67_phy_set(wl, 0x06ba + co, 0x0020);
		b67_phy_clear(wl, 0x06ba + co, 0x0020);
		b67_phy_ac_rewrite(wl, 0x06ba + co);
	}
}

/* The LPFs, the TX gains and the TSSI, and table 0x0d */
static void b67_phy_ac_tx_setup(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	if (!t->sw)
		b67_radio_ac_rxlpf_setup(wl, t);
	b67_phy_ac_txlpf(wl);
	b67_phy_ac_txgain(wl, t);
	b67_phy_ac_tssi_setup(wl, t);
	if (!t->sw)
		b67_phy_ac_1081_setup(wl, t);
	b67_phy_ac_gain_reload(wl);
	if (!t->sw)
		b67_phy_ac_02a0_setup(wl);
	b67_phy_ac_tab0d_setup(wl, t);
}

/* The carrier search, the clip detection and the CCA on again */
static void b67_phy_ac_rx_on(struct b67_wl *wl)
{
	b67_phy_ac_carrier_search(wl, true);
	b67_phy_ac_06ba_pulse(wl);
}

/*
 * 0x1040 to 0x1043 and each core's 0x07d0 bank, as the AX-PHY's
 * b67_phy_ax_07d0_setup(); the second time the modifies change nothing
 */
static void b67_phy_ac_07d0_setup(struct b67_wl *wl, bool again)
{
	static const u16 regs[][2] = {
		{ 0x07d0, 0xae00 }, { 0x07d1, 0x4d00 }, { 0x07d2, 0x001e },
		{ 0x07d3, 0x0010 }, { 0x07d6, 0x001a }, { 0x07d7, 0x001c },
		{ 0x07d8, 0x001e }, { 0x07d9, 0x000a }, { 0x173a, 0x2400 },
		{ 0x1738, 0xffff }, { 0x1739, 0xffff }, { 0x07d0, 0x5300 },
		{ 0x07d1, 0x3e00 }, { 0x07dc, 0x0019 },
	};
	u16 co;

	b67_phy_write(wl, 0x1040, 0xf041);
	for_each_core(co) {
		if (again)
			b67_phy_ac_rewrite(wl, 0x06f8 + co);
		else
			b67_phy_rmw(wl, 0x06f8 + co, 0x03c0, 0x01c0);
	}
	b67_phy_write(wl, 0x0141, 0x0a00);
	b67_phy_write(wl, 0x1041, 0x2bbf);
	b67_phy_write(wl, 0x015e, 0x3840);
	b67_phy_write(wl, 0x1043, 0x0018);
	b67_phy_ac_tbl_lock(wl);
	b67_phy_ac_write_list(wl, B67_PHY_AC_ALL_CORES, regs, ARRAY_SIZE(regs));
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0188, 0x0019);
	b67_phy_ac_tbl_unlock(wl);
}

/* Whether a 20 MHz channel of @chanspec is one of 52 to 144 */
static bool b67_phy_ac_dfs(u16 chanspec)
{
	unsigned int chan = FIELD_GET(B67_CHANSPEC_CHAN, chanspec);
	unsigned int half = (2 << b67_chanspec_bw(chanspec)) - 2;

	return b67_chanspec_5g(chanspec) && chan + half >= 52 &&
	       chan - half <= 144;
}

/*
 * The radar detector of each width, its second one (0x1160 on) and table
 * 0x10, as b43's b43_phy_ac_radar_block[] on the AC-PHY rev 1. Inference:
 * 0x025c is on from the first init on a chanspec with a DFS channel, also
 * in the ups after it on others (efw-sweep from 52/80 on)
 */
static void b67_phy_ac_radar_setup(struct b67_wl *wl,
				   const struct b67_phy_ac_tune *t)
{
	static const u32 tab_10_1000[] = {
		0x12001000, 0x16001400, 0x1a001800, 0x1e001c00,
	};
	static const u32 tab_10_1040[] = {
		0x019003af, 0x019003af, 0x01d10390, 0x008f03f6,
		0x012b03d3, 0x008f03f6, 0x00e603e6, 0x011a03d8,
		0x02d402d4, 0x02d402d4, 0x02d402d4, 0x02d402d4,
		0x00000400, 0x00000400, 0x00000400, 0x00000400,
		0x019003af, 0x019003af, 0x01d10390, 0x008f03f6,
		0x012b03d3, 0x008f03f6, 0x00e603e6, 0x011a03d8,
		0x02d402d4, 0x02d402d4, 0x02d402d4, 0x02d402d4,
		0x00000400, 0x00000400, 0x00000400, 0x00000400,
		0x018003b5, 0x018003b5, 0x01a003a7, 0x00b203f0,
		0x00f803e2, 0x008f03f6, 0x00c303ed, 0x00e603e6,
		0x02d402d4, 0x02d402d4, 0x02d402d4, 0x02d402d4,
		0x00000400, 0x00000400, 0x00000400, 0x00000400,
		0x01d10390, 0x01d10390, 0x02d402d4, 0x00000400,
		0x023d0351, 0x012b03d3, 0x01f00380, 0x022e035b,
		0x02d402d4, 0x02d402d4, 0x02d402d4, 0x02d402d4,
		0x00000400, 0x00000400, 0x00000400, 0x00000400,
	};
	unsigned int k = t->mhz / 20;
	u16 thresh = k == 4 ? 0x001f : 0x0008 * k;

	b67_phy_ac_tbl_lock(wl);
	b67_phy_write(wl, 0x10f8, 0x1000);
	b67_phy_write(wl, 0x10fa, 0x1000);
	b67_phy_write(wl, 0x1121, 0x1000);
	b67_phy_write(wl, 0x10f9, 0x2000);
	b67_phy_write(wl, 0x10fb, 0x2000);
	b67_phy_write(wl, 0x1122, 0x2000);
	b67_phy_set(wl, 0x10f7, 0x0010);
	b67_phy_set(wl, 0x1120, 0x0004);
	b67_phy_set(wl, 0x10f0, 0x0008);
	b67_phy_set(wl, 0x10f0, 0x0010);
	b67_actab_write_bulk(wl, 0x10, 0x1000, 32, ARRAY_SIZE(tab_10_1000),
			     tab_10_1000);
	b67_actab_write_bulk(wl, 0x10, 0x1040, 32, ARRAY_SIZE(tab_10_1040),
			     tab_10_1040);
	b67_actab_write(wl, 0x10, 0x1020, 32, 0x0e000c00);
	b67_phy_ac_tbl_unlock(wl);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_RFSEQ_MODE);
	if (b67_phy_ac_dfs(t->c->chanspec))
		wl->ac.radar = true;
	b67_phy_write(wl, 0x025c, wl->ac.radar);
	b67_phy_write(wl, 0x025e, 0x34a3);
	b67_phy_write(wl, 0x0260, 0x3237);
	b67_phy_write(wl, 0x0261, 0x0014);
	b67_phy_write(wl, 0x025b, thresh);
	b67_phy_write(wl, 0x0262, 200 * k);
	b67_phy_write(wl, 0x0263, 25 * k);
	b67_phy_write(wl, 0x0250, 0xac00 | 25 * k);
	b67_phy_write(wl, 0x0262, 600 * k);
	b67_phy_write(wl, 0x116b, thresh);
	b67_phy_write(wl, 0x1172, 600 * k);
	b67_phy_write(wl, 0x1173, 25 * k);
	b67_phy_write(wl, 0x1160, 0x8000 | 25 * k);
	b67_phy_write(wl, 0x116e, 0x34a0);
	b67_phy_write(wl, 0x1170, 0x3207);
	b67_phy_write(wl, 0x1171, 0x0014);
	b67_phy_write(wl, 0x117f, 0x043d);
	b67_phy_write(wl, 0x116f, 0xa000);
	b67_phy_ac_mac_check(wl);
	b67_shm_read16(wl, B67_SHM_SHARED, 0x0038);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x10d0, 0x0000);
}

/*
 * The overrides back, 0x046a to 0x125a and the 0x07d0 banks; at an init,
 * the idle TSSI and the radar detector in between
 */
static void b67_phy_ac_chanspec_restore(struct b67_wl *wl,
					const struct b67_phy_ac_tune *t)
{
	static const u16 regs[] = {
		0x046a, 0x1140, 0x1140, 0x1156, 0x1141, 0x1142, 0x1143, 0x1144,
		0x1144, 0x1145, 0x1145, 0x1146, 0x1146, 0x1147, 0x1147, 0x1159,
		0x1153, 0x125a,
	};

	b67_phy_ac_override_set(wl);
	b67_phy_ac_rewrite_list(wl, 0, regs, ARRAY_SIZE(regs));
	b67_phy_write(wl, 0x1244, 0x3344);
	b67_phy_write(wl, 0x1245, 0x262a);
	b67_phy_write(wl, 0x1246, 0x3344);
	b67_phy_write(wl, 0x1247, 0x262a);
	b67_phy_rmw(wl, 0x1260, 0x0001, 0x0001);
	if (!t->sw) {
		b67_phy_ac_1688_write(wl);
		b67_phy_ac_idle_tssi(wl);
		b67_phy_ac_radar_setup(wl, t);
	}
	b67_phy_ac_07d0_setup(wl, false);
}

/*
 * What an up sets once at its end: 0x1030, 0x05a0 to 0x05cb, the MAC's
 * interframe slot and words of the microcode, and table 0x29 (the AX-PHY's
 * VASIP control)
 */
static void b67_phy_ac_up_regs(struct b67_wl *wl)
{
	static const u16 list1[][2] = {
		{ 0x5740, 0x0100 }, { 0x5741, 0x8000 }, { 0x5742, 0x0300 },
		{ 0x5743, 0x0100 }, { 0x5744, 0x8000 }, { 0x5745, 0x0300 },
	};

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
	b67_phy_ac_07d0_setup(wl, true);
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
	b67_phy_ac_rewrite(wl, B67_PHY_AC_UNK_173);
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

/*
 * The TX power control: the microcode's power words of each rate, of the
 * row; each core's loop start and target; each core's estimated power table
 * of the 5 GHz sub-band (b43's B43_ACTAB_ESTPWR); table 0x71
 */
static void b67_phy_ac_txpwrctrl_setup(struct b67_wl *wl,
				       const struct b67_phy_ac_tune *t)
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
	b67_phy_rmw(wl, B67_PHY_AC_TPC, 0x8000, 0x0000);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_TPC);
	b67_phy_rmw(wl, 0x0072, 0x4000, 0x0000);
	b67_phy_rmw(wl, 0x0072, 0x4000, 0x4000);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_TPC);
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
	b67_phy_ac_rewrite(wl, B67_PHY_AC_TPC);
	b67_phy_ac_rewrite(wl, B67_PHY_AC_TPC);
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

static void b67_phy_ac_txpwrctrl_on(struct b67_wl *wl)
{
	u16 co;

	b67_radio_ac_rewrite(wl, 0x668);
	b67_radio_ac_rewrite(wl, 0x66a);
	b67_radio_ac_rewrite(wl, 0x668);
	b67_phy_set(wl, B67_PHY_AC_TPC, 0x8000);
	b67_phy_read(wl, B67_PHY_AC_TPC);
	for_each_core(co) {
		b67_phy_ac_rewrite(wl, 0x0678 + co);
	}
}

/*
 * Table 0x30 of the row and a word of the PSM-X's microcode, which a switch
 * writes, and an init of another chanspec than the last one programmed
 * (the up after the attach on the same one does not)
 */
static void b67_phy_ac_tab30_load(struct b67_wl *wl,
				  const struct b67_phy_ac_tune *t)
{
	const struct b67_phy_ac_chan *c = t->c;

	b67_phy_ac_mac_check(wl);
	b67_phy_ac_tbl_lock(wl);
	b67_actab_write(wl, 0x30, 0x8000, 32, 0x4);
	b67_actab_write_bulk(wl, 0x30, 0xe90, 32, 8, c->tab_30_e90);
	b67_actab_write_bulk(wl, 0x30, 0xe98, 32, 8, c->tab_30_e98);
	b67_actab_write_bulk(wl, 0x30, 0xea0, 32, 8, c->tab_30_ea0);
	b67_actab_write_bulk(wl, 0x30, 0xea8, 32, 8, c->tab_30_ea8);
	b67_actab_write_bulk(wl, 0x30, 0xeb0, 32, 8, c->tab_30_eb0);
	b67_actab_write_bulk(wl, 0x30, 0xeb8, 32, 8, c->tab_30_eb8);
	b67_actab_write_bulk(wl, 0x30, 0xec0, 32, 8, c->tab_30_ec0);
	b67_actab_write_bulk(wl, 0x30, 0xec8, 32, 8, c->tab_30_ec8);
	b67_actab_write_bulk(wl, 0x30, 0xed0, 32, 8, c->tab_30_ed0);
	b67_actab_write_bulk(wl, 0x30, 0xed8, 32, 8, c->tab_30_ed8);
	b67_actab_write_bulk(wl, 0x30, 0xee0, 32, 8, c->tab_30_ee0);
	b67_actab_write_bulk(wl, 0x30, 0xee8, 32, 8, c->tab_30_ee8);
	b67_actab_write_bulk(wl, 0x30, 0xef0, 32, 8, c->tab_30_ef0);
	b67_actab_write_bulk(wl, 0x30, 0xef8, 32, 8, c->tab_30_ef8);
	b67_actab_write_bulk(wl, 0x30, 0xf00, 32, 8, c->tab_30_f00);
	b67_shm_read16(wl, 9, 0x0008);
	b67_shm_read16(wl, 9, 0x00e1);
	b67_shm_write16(wl, 9, 0x00e1, c->shm_0384);
	b67_phy_ac_tbl_unlock(wl);
}

/* What only a switch has at its end: words of the microcode */
static void b67_phy_ac_switch_shm_words(struct b67_wl *wl)
{
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0394, 0x000f);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0396, 0x000f);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x0098, 0x03c5);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x00a4, 0x0000);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x00b4, 0x0000);
	b67_shm_write16(wl, B67_SHM_SHARED, 0x00d6, 0x0000);
}

/*
 * Inference: the microcode's power words of each rate, as the TX power
 * control reads them
 */
static void b67_phy_ac_shm_rates(struct b67_wl *wl)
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

static void b67_phy_ac_up_shm(struct b67_wl *wl)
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

static void b67_phy_ac_switch_shm(struct b67_wl *wl)
{
	b67_shm_write16(wl, B67_SHM_SHARED, 0x005a, 0x0f0f);
	b67_write16(wl, 0x6c6, 0x0f0f);
	b67_phy_ac_rewrite(wl, 0x0042);
}

/* From the overrides back to the microcode's words */
static void b67_phy_ac_chanspec_end(struct b67_wl *wl,
				    struct b67_phy_ac_tune *t)
{
	b67_phy_ac_chanspec_restore(wl, t);
	if (!t->sw)
		b67_phy_ac_up_regs(wl);
	b67_phy_ac_txpwrctrl_setup(wl, t);
	b67_phy_ac_txpwrctrl_on(wl);
	if (t->sw || t->changed)
		b67_phy_ac_tab30_load(wl, t);
	if (t->sw)
		b67_phy_ac_switch_shm_words(wl);
	b67_phy_ac_shm_rates(wl);
	if (!t->sw)
		b67_phy_ac_up_shm(wl);
	else
		b67_phy_ac_switch_shm(wl);
	b67_phy_ac_mac_check(wl);
}

/*
 * An up's init and a switch, one sequence: what only one of them does is in
 * its own branch of each phase
 */
static int b67_phy_ac_run_phases(struct b67_wl *wl, struct b67_phy_ac_tune *t)
{
	unsigned int timeouts = wl->ac.timeouts;

	if (!t->sw)
		b67_phy_ac_up_begin(wl);
	b67_phy_ac_chanspec_begin(wl, t);
	b67_radio_ac_chan_tune(wl, t);
	b67_phy_ac_chan_setup(wl, t);
	b67_phy_ac_gain_tables(wl, t);
	b67_phy_ac_agc(wl, t);
	b67_phy_ac_tx_setup(wl, t);
	b67_phy_ac_rx_on(wl);
	b67_phy_ac_chanspec_end(wl, t);

	return wl->ac.timeouts == timeouts ? 0 : -ETIMEDOUT;
}

static const struct b67_phy_ac_chan *b67_phy_ac_find_chan(u16 chanspec)
{
	unsigned int i;

	for (i = 0; i < b67_phy_ac_n_chans; i++)
		if (b67_phy_ac_chans[i].chanspec == chanspec)
			return &b67_phy_ac_chans[i];
	return NULL;
}

static int b67_phy_ac_set_chanspec(struct b67_wl *wl, u16 chanspec, bool sw)
{
	struct b67_phy_ac_tune t = {
		.c = b67_phy_ac_find_chan(chanspec),
		.bw = &b67_phy_ac_bws[b67_chanspec_bw(chanspec)],
		.mhz = 20 << b67_chanspec_bw(chanspec),
		.sw = sw,
		.changed = chanspec != wl->ac.chanspec,
	};
	int err;

	if (!t.c)
		return -EINVAL;
	err = b67_phy_ac_run_phases(wl, &t);
	if (!err)
		wl->ac.chanspec = chanspec;
	return err;
}

/* The check of B67_PHY_AC_REQUIRE(): true when @func must return */
bool b67_phy_ac_require_failed(struct b67_wl *wl, u16 want, u16 forbid,
			       const char *func)
{
	u16 st = wl->ac.status;

	if (st & B67_PHY_AC_STATE_FAULTED)
		return true;
	if ((st & want) == want && !(st & forbid))
		return false;
	dev_err(&wl->core->dev, "%s: precondition failed: status 0x%04x, want 0x%04x, forbid 0x%04x\n",
		func, st, want, forbid);
	wl->ac.status |= B67_PHY_AC_STATE_FAULTED;
	return true;
}

static int b67_phy_ac_update_state(struct b67_wl *wl, int err)
{
	if (err)
		wl->ac.status &= ~B67_PHY_AC_STATE_TUNED;
	else
		wl->ac.status |= B67_PHY_AC_STATE_TUNED;
	return err;
}

/* With the MAC initialised and suspended */
int b67_phy_ac_init_chanspec(struct b67_wl *wl, u16 chanspec)
{
	B67_PHY_AC_REQUIRE_RET(wl, B67_PHY_AC_STATE_UCODE,
			       B67_PHY_AC_STATE_MAC_EN, -EIO);
	return b67_phy_ac_update_state(wl, b67_phy_ac_set_chanspec(wl, chanspec, false));
}

/*
 * At 20 MHz after an init at 20 MHz, the MAC suspended: the only switches
 * the captures have
 */
int b67_phy_ac_switch_chanspec(struct b67_wl *wl, u16 chanspec)
{
	B67_PHY_AC_REQUIRE_RET(wl, B67_PHY_AC_STATE_RUNNING,
			       B67_PHY_AC_STATE_MAC_EN, -EIO);
	if (b67_chanspec_bw(chanspec) || !wl->ac.chanspec ||
	    b67_chanspec_bw(wl->ac.chanspec))
		return -EOPNOTSUPP;
	return b67_phy_ac_update_state(wl, b67_phy_ac_set_chanspec(wl, chanspec, true));
}
