// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Broadcom B43 wireless driver
 * IEEE 802.11ac AC-PHY revision 18, the BCM43602
 *
 * The functions that b43_phyops_ac_rev18 has in the place of those of
 * b43_phyops_ac. The functions that do the same on every revision stay in
 * phy_ac.c, whose conventions apply here too.
 *
 * A function here is the one of the same name in phy_ac.c as this chip needs it.
 * Its comment says what differs. The values that no comment gives a source for
 * come from there.
 *
 * The numbers in a [capture-ref: ...] of vfio-sta-2g6-20 are the op numbers
 * (#N) of its vfio-sta-redacted-ops.txt.gz. Where the reference names
 * vfio-boot, they are those of vfio-boot-redacted-ops.txt.gz.
 */

#include <linux/bitfield.h>
#include <linux/iopoll.h>
#include "b43.h"
#include "phy_ac.h"
#include "phy_ac_common.h"
#include "phy_common.h"
#include "tables_phy_ac.h"
#include "radio_2069.h"
#include "main.h"
#include "rates.h"
#include "calstat.h"
#include "calibrate.h"

/* The place of radio 0x065e in radio_raw[], see r2069_chantab_regs[] */
#define R2069_CHANTAB_065E	37

/*
 * As b43_phy_ac_tbl_write_lock() and unlock(), but a gate that is locked
 * already is read and not written.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20]
 */
static u16 b43_phy_ac_rev18_gate_lock(struct b43_wldev *dev)
{
	u16 saved = b43_phy_read_log(dev, B43_PHY_AC_REG_TBL_WRITE_GATE);

	if (!(saved & B43_PHY_AC_TBL_WRITE_GATE_LOCK))
		b43_phy_ac_tbl_write_gate(dev, true);
	return saved;
}

static void b43_phy_ac_rev18_gate_unlock(struct b43_wldev *dev, u16 saved)
{
	if (!(saved & B43_PHY_AC_TBL_WRITE_GATE_LOCK))
		b43_phy_ac_tbl_write_gate(dev, false);
}

/*
 * As b43_phy_ac_cca_pulse(), with the table write gate locked around the pulse
 * and a readback after it. The gate register's bit 0x0001 is set for the pulse
 * as well. All 11 pulses of the capture's last chip start are the same. 0x0403
 * reads 0 and 0x01f0 reads 0x0101 each time. A few pulses outside of a chip
 * start read 0x2020 from 0x0403 first, and macOS then reads it once more. This
 * function does not.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
 *   318711-318736]
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20 vfio-boot;
 *   119947-119952]
 */
static void b43_phy_ac_rev18_reset_cca(struct b43_wldev *dev)
{
	B43_AC_FN();
	struct b43_phy_ac *ac = dev->phy.ac;
	unsigned int i;
	u16 gate;

	b43_phy_ac_force_clock(dev, true);
	gate = b43_phy_ac_rev18_gate_lock(dev);
	b43_phy_maskset(dev, B43_PHY_AC_REG_TBL_WRITE_GATE,
			(u16)~B43_PHY_AC_RF_SEQ_OVERRIDE_GATE,
			B43_PHY_AC_RF_SEQ_OVERRIDE_GATE);

	b43_phy_maskset(dev, B43_PHY_AC_BBCFG, (u16)~B43_PHY_AC_BBCFG_RSTCCA,
			B43_PHY_AC_BBCFG_RSTCCA);
	ac->status_mask |= B43_PHY_AC_STATE_CCA_RESET;
	udelay(1);
	b43_phy_maskset(dev, B43_PHY_AC_BBCFG, (u16)~B43_PHY_AC_BBCFG_RSTCCA,
			0);
	ac->status_mask &= ~B43_PHY_AC_STATE_CCA_RESET;

	for (i = 0; i < 2; i++)
		b43_phy_read_log(dev, 0x0403);
	for (i = 0; i < 3; i++)
		b43_phy_read_log(dev, 0x01f0);

	b43_phy_maskset(dev, B43_PHY_AC_REG_TBL_WRITE_GATE,
			(u16)~B43_PHY_AC_RF_SEQ_OVERRIDE_GATE, 0);
	b43_phy_ac_rev18_gate_unlock(dev, gate);
	b43_phy_ac_force_clock(dev, false);
	udelay(2);
}

/*
 * As b43_phy_ac_channel_switch_prep() for 2.4 GHz, with the CCA reset of
 * rev 18.
 */
static void b43_phy_ac_rev18_channel_switch_prep(struct b43_wldev *dev)
{
	B43_AC_FN();
	struct b43_phy_ac *ac = dev->phy.ac;
	u16 cur;

	ac->gate_prep_saved =
		b43_phy_read_log(dev, B43_PHY_AC_REG_TBL_WRITE_GATE);
	b43_phy_maskset(dev, B43_PHY_AC_REG_TBL_WRITE_GATE,
			(u16)~B43_PHY_AC_RF_SEQ_OVERRIDE_GATE,
			B43_PHY_AC_RF_SEQ_OVERRIDE_GATE);
	b43_phy_maskset(dev, B43_PHY_AC_BANDCTL, (u16)~B43_PHY_AC_BANDCTL_5GHZ,
			0);

	cur = b43_phy_read_log(dev, B43_PHY_AC_CLASSCTL);
	b43_phy_write(dev, B43_PHY_AC_CLASSCTL,
		      (cur & ~0x0007) | B43_PHY_AC_CLASSCTL_WAITEDEN);

	b43_phy_ac_adc_hold(dev, false);
	b43_phy_ac_clip_det(dev, false);
	b43_phy_write(dev, 0x0339, 0x0000);
	b43_phy_ac_rev18_reset_cca(dev);

	ac->status_mask = (ac->status_mask & ~B43_PHY_AC_STATE_RX_ANY) |
			  B43_PHY_AC_STATE_RX_WAITED;
}

/*
 * As b43_phy_ac_rx_gate_with_adc_hold(), with one read of the classifier
 * control before its write and not two.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20]
 */
static void b43_phy_ac_rev18_rx_gate(struct b43_wldev *dev, bool arm)
{
	b43_phy_ac_classctl_write(dev, arm);
	b43_phy_ac_adc_hold(dev, !arm);
	b43_phy_ac_clip_det(dev, !arm);
}

/* As b43_phy_ac_bbmult_write(), with the table gate of rev 18. */
static void b43_phy_ac_rev18_bbmult_write(struct b43_wldev *dev,
					  unsigned int core, u16 val)
{
	u16 gate = b43_phy_ac_rev18_gate_lock(dev);

	b43_actab_write_bulk(dev, B43_ACTAB_IQLOCAL, 0x0063 + 4 * core, 16, 1,
			     &val);
	b43_actab_write_bulk(dev, B43_ACTAB_IQLOCAL, 0x0073 + 4 * core, 16, 1,
			     &val);
	b43_phy_ac_rev18_gate_unlock(dev, gate);
}

/*
 * Hold Bluetooth off the front end during an idle-TSSI measurement on 2.4 GHz.
 * Without the hold core 1 reads an empty 0x0800, with it 0x0951 to 0x095f.
 * macOS holds in all 2.4 GHz measurements of the captures. What 0x06f0 does is
 * not known.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20; 24296-24307,
 *   24545-24547]
 */
static void b43_phy_ac_rev18_btcoex_hold(struct b43_wldev *dev, bool hold)
{
	if (b43_current_band(dev->wl) != NL80211_BAND_2GHZ)
		return;

	b43_maskset16(dev, B43_MMIO_BTCOEX_CTL, (u16)~0x0003, 0x0003);
	b43_maskset16(dev, B43_MMIO_BTCOEX_TXCTL, (u16)~0x00c0, 0);
	if (!hold)
		return;
	b43_write16(dev, 0x06f0, 0x0001);
	b43_read16(dev, 0x06f2);
	b43_read16(dev, B43_MMIO_BTCOEX_STAT);
	b43_maskset16(dev, B43_MMIO_BTCOEX_TXCTL, (u16)~0x00c0, 0x00c0);
	b43_maskset16(dev, B43_MMIO_BTCOEX_CTL, (u16)~0x0003, 0x0003);
	b43_maskset16(dev, B43_MMIO_BTCOEX_TXCTL, (u16)~0x00c0, 0x00c0);
}

static void b43_phy_ac_rev18_samp_play_set(struct b43_wldev *dev, u16 bits)
{
	u16 gate = b43_phy_ac_rev18_gate_lock(dev);

	b43_phy_set(dev, B43_PHY_AC_SAMP_PLAY_CTL, bits);
	b43_phy_ac_rev18_gate_unlock(dev, gate);
}

/*
 * As b43_phy_ac_run_samples() with one sample and no IQ mode.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20; 13435-13455]
 */
static void b43_phy_ac_rev18_play_sample(struct b43_wldev *dev)
{
	u16 rfctl1;

	b43_phy_mask(dev, 0x0471, (u16)~0x0001);
	b43_phy_write(dev, B43_PHY_AC_SAMP_PLAY_NSAMP, 0x0000);
	b43_phy_write(dev, B43_PHY_AC_SAMP_PLAY_LOOPS, 0xffff);
	b43_phy_write(dev, B43_PHY_AC_SAMP_PLAY_WAIT, 0x003c);
	rfctl1 = b43_phy_read_log(dev, B43_PHY_AC_RFCTL1);
	b43_phy_set(dev, B43_PHY_AC_RFCTL1, 0x0001);
	b43_phy_mask(dev, B43_PHY_AC_SAMP_PLAY_CTL, (u16)~0x0004);
	b43_phy_mask(dev, B43_PHY_AC_SAMP_PLAY_CTL,
		     (u16)~B43_PHY_AC_SAMP_PLAY_START);
	b43_phy_mask(dev, 0x0382, (u16)~0xc000);
	b43_phy_ac_rev18_samp_play_set(dev, B43_PHY_AC_SAMP_PLAY_START);

	if (!b43_phy_ac_rfseq_wait_done(dev, 0x0001,
					B43_PHY_AC_RUN_SAMPLES_TURNS))
		b43err(dev->wl, "AC-PHY: sample play timeout\n");

	b43_phy_write(dev, B43_PHY_AC_RFCTL1, rfctl1);
}

/*
 * The idle-TSSI reading of @core, as the base index; the arithmetic is that of
 * b43_phy_ac_idle_tssi_meas().
 */
static u16 b43_phy_ac_rev18_idle_tssi_sample(struct b43_wldev *dev,
					     unsigned int core)
{
	unsigned int i, passes = b43_phy_ac_idle_tssi_passes(dev);
	u32 sum = 0;

	for (i = 0; i < passes; i++) {
		u16 ctl = b43_phy_read(dev, 0x0393);
		u16 r013, r012;

		b43_phy_write(dev, 0x0394, 0x0110 | core);
		b43_phy_write(dev, 0x0393, ctl | 0x8000);
		r013 = b43_phy_read(dev, 0x0013);
		r012 = b43_phy_read(dev, 0x0012);
		b43_cal_report(dev, AC_CAL_IDLE_TSSI_PASS, core, i, r013, r012);
		sum += (r012 & B43_PHY_AC_IDLE_TSSI_MEAS) >> 2;
	}
	b43_cal_report(dev, AC_CAL_IDLE_TSSI_SUM, core, sum, passes);
	return (B43_PHY_AC_IDLE_TSSI_BASE + sum / passes) & 0x03ff;
}

/*
 * As b43_phy_ac_idle_tssi_meas(). Rev 18 differs in the CCA reset, in the table
 * gate, which is locked for the start and the stop of the sample play as well,
 * and in 0x040f, of which it puts back bit 0x0200 only.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20]
 */
void b43_phy_ac_rev18_idle_tssi_meas(struct b43_wldev *dev)
{
	static const u16 saved_regs[] = {
		0x0747, 0x0732, 0x0733, 0x0734, 0x0722, 0x0727, 0x073c,
	};
	static const u8 restore_order[] = { 1, 2, 0, 4, 3, 5, 6 };
	struct b43_phy_ac *ac = dev->phy.ac;
	struct {
		u16 reg[ARRAY_SIZE(saved_regs)];
		u16 r739, r73a, r725, r4e, r166, inner;
	} st[B43_PHY_AC_MAX_CORES] = { 0 };
	unsigned int core, c, i;
	u16 seq_mode;

	B43_AC_FN();
	if (!b43_phy_ac_may_calibrate_tx(dev))
		return;

	b43_cal_begin(dev, B43_CAL_IDLE_TSSI);

	for_each_set_bit(c, &ac->coremask, ac->num_cores) {
		b43_phy_maskset(dev, 0x0072, (u16)~0x0004, 0x0004);
		b43_phy_maskset(dev, 0x0727 + c * 0x200, (u16)~0x0004, 0x0004);
		b43_phy_maskset(dev, 0x073c + c * 0x200, (u16)~0x0010, 0x0000);
	}
	b43_phy_ac_radio_percore_setup_1(dev);
	seq_mode = b43_phy_read_log(dev, B43_PHY_AC_RF_SEQ_MODE);
	b43_phy_maskset(dev, B43_PHY_AC_RF_SEQ_MODE, (u16)~0x0007,
			ac->coremask);
	b43_phy_maskset(dev, B43_PHY_AC_RF_SEQ_MODE, (u16)~0x7000,
			(u16)(ac->coremask << 12));

	for_each_set_bit(core, &ac->coremask, ac->num_cores) {
		u16 r040f, r0394, r0393, r0464, gate, index;

		b43_phy_read_log(dev, B43_PHY_AC_REG_TBL_WRITE_GATE);
		r040f = b43_phy_read(dev, 0x040f);
		b43_phy_maskset(dev, 0x040f, (u16)~0x0200, 0);
		r0394 = b43_phy_read(dev, 0x0394);
		r0393 = b43_phy_read(dev, 0x0393);
		gate = b43_phy_ac_rev18_gate_lock(dev);

		for_each_set_bit(c, &ac->coremask, ac->num_cores) {
			b43_actab_read_bulk(dev, B43_ACTAB_IQLOCAL,
					    0x0063 + 4 * c, 16, 1,
					    &ac->bbmult_saved[c]);
			for (i = 0; i < ARRAY_SIZE(saved_regs); i++)
				st[c].reg[i] = b43_phy_read(dev, saved_regs[i] +
							    c * 0x200);
		}

		for_each_set_bit(c, &ac->coremask, ac->num_cores) {
			u16 s = c * 0x200;

			b43_phy_write(dev, 0x0732 + s, 0x0000);
			b43_phy_write(dev, 0x0733 + s, 0x0000);
			b43_phy_write(dev, 0x0747 + s, 0x0000);
			b43_phy_maskset(dev, 0x0734 + s, (u16)~0x0038, 0);
			b43_phy_maskset(dev, 0x0722 + s, (u16)~0x0001, 0x0001);
			b43_phy_maskset(dev, 0x0722 + s, (u16)~0x0008, 0x0008);
			b43_phy_ac_rev18_bbmult_write(dev, c, 0);
			st[c].r4e = b43_radio_read(dev, 0x004e + s);
			st[c].r166 = b43_radio_read(dev, 0x0166 + s);
			b43_actab_read_log(dev, B43_ACTAB_RFSEQ,
					   0x017e + 0x10 * c, 1);
			b43_radio_maskset(dev, 0x004e + s, (u16)~0x0e00, 0);
			b43_radio_maskset(dev, 0x0166 + s, (u16)~0x0002, 0x0002);
		}
		b43_phy_ac_rev18_gate_unlock(dev, gate);
		b43_phy_ac_rev18_btcoex_hold(dev, true);
		fsleep(100);

		for_each_set_bit(c, &ac->coremask, ac->num_cores) {
			b43_actab_read_bulk(dev, B43_ACTAB_IQLOCAL,
					    0x0063 + 4 * c, 16, 1,
					    &st[c].inner);
			b43_phy_ac_tbl_write_gate(dev, false);
		}
		for_each_set_bit(c, &ac->coremask, ac->num_cores)
			b43_phy_ac_rev18_bbmult_write(dev, c, st[c].inner);

		b43_phy_ac_rev18_reset_cca(dev);
		b43_phy_ac_rev18_play_sample(dev);
		fsleep(100);

		for_each_set_bit(c, &ac->coremask, ac->num_cores) {
			u16 s = c * 0x200;

			st[c].r739 = b43_phy_read(dev, B43_PHY_AC_AFE_C1_OVER + s);
			b43_phy_write(dev, B43_PHY_AC_AFE_C1_OVER + s,
				      st[c].r739 | 0x0080);
			st[c].r73a = b43_phy_read(dev, 0x073a + s);
			b43_phy_write(dev, 0x073a + s, st[c].r73a);
			st[c].r725 = b43_phy_read(dev, B43_PHY_AC_AFE_C1 + s);
			b43_phy_write(dev, B43_PHY_AC_AFE_C1 + s,
				      st[c].r725 | 0x0004);
		}
		udelay(1);
		for (c = ac->num_cores; c-- > 0; ) {
			u16 s = c * 0x200;

			if (!(ac->coremask & BIT(c)))
				continue;
			b43_phy_write(dev, B43_PHY_AC_AFE_C1 + s, st[c].r725);
			b43_phy_write(dev, 0x073a + s, st[c].r73a);
			b43_phy_write(dev, B43_PHY_AC_AFE_C1_OVER + s,
				      st[c].r739);
		}
		fsleep(100);

		index = b43_phy_ac_rev18_idle_tssi_sample(dev, core);

		r0464 = b43_phy_read(dev, 0x0464);
		b43_phy_ac_rev18_samp_play_set(dev, B43_PHY_AC_SAMP_PLAY_STOP);
		b43_phy_mask(dev, B43_PHY_AC_SAMP_PLAY_CTL, (u16)~0x0004);
		for_each_set_bit(c, &ac->coremask, ac->num_cores)
			b43_phy_ac_rev18_bbmult_write(dev, c, 0);
		b43_phy_ac_rev18_reset_cca(dev);
		b43_phy_ac_rev18_btcoex_hold(dev, false);

		for_each_set_bit(c, &ac->coremask, ac->num_cores) {
			u16 s = c * 0x200;

			for (i = 0; i < ARRAY_SIZE(restore_order); i++)
				b43_phy_write(dev,
					      saved_regs[restore_order[i]] + s,
					      st[c].reg[restore_order[i]]);
			b43_phy_ac_rev18_bbmult_write(dev, c,
						      ac->bbmult_saved[c]);
			b43_radio_write(dev, 0x004e + s, st[c].r4e);
			b43_radio_write(dev, 0x0166 + s, st[c].r166);
		}
		b43_phy_ac_tbl_write_gate(dev, true);
		b43_phy_write(dev, 0x0394, r0394);
		b43_phy_write(dev, 0x0393, r0393);
		b43_phy_maskset(dev, 0x040f, (u16)~0x0200, r040f & 0x0200);
		b43_phy_ac_tbl_write_gate(dev, false);

		b43_phy_maskset(dev, 0x0645 + core * 0x200, (u16)~0x03ff, index);
		b43dbg(dev->wl, "phy-ac: idle-tssi c%u index 0x%04x 0x464=0x%04x\n",
		       core, index, r0464);
		b43_cal_report(dev, AC_CAL_IDLE_TSSI_IDX, core, index, r0464);
	}

	b43_phy_write(dev, B43_PHY_AC_RF_SEQ_MODE, seq_mode);
	b43_phy_ac_rev18_rx_gate(dev, false);
}

/*
 * The kernel's bcma does not read the words that SROM rev 12 adds, and its
 * struct ssb_sprom has no field for them. They read as absent there.
 */
static const u16 *b43_phy_ac_rev18_pa2ga(struct b43_wldev *dev,
					 unsigned int core)
{
#ifdef CONFIG_B43_NEXT_KERNEL_BUS
	return NULL;
#else
	return dev->dev->bus_sprom->core_pwr_info[core].pa2ga_r12;
#endif
}

/*
 * The board values come from SROM rev 12, and the FEM control table is that of
 * femctrl 2, sub-type 4, the MacBook Pro 2015. No capture shows the table of
 * another front end, so other boards do not start.
 */
int b43_phy_ac_rev18_op_allocate(struct b43_wldev *dev)
{
	const struct ssbn_sprom *sprom = dev->dev->bus_sprom;
	u8 sub = sprom->boardflags3 & B43_BFL3_FEMCTRL_SUB;
	unsigned int core;

	if (sprom->revision != 12) {
		b43err(dev->wl, "AC-PHY rev 18: SROM revision %u, not 12\n",
		       sprom->revision);
		return -EOPNOTSUPP;
	}
	if (sprom->femctrl != 2 || sub != 4) {
		b43err(dev->wl,
		       "AC-PHY rev 18: no FEM control table for femctrl %u, sub-type %u\n",
		       sprom->femctrl, sub);
		return -EOPNOTSUPP;
	}
	for (core = 0; core < B43_PHY_AC_MAX_CORES; core++) {
		const u16 *pa = b43_phy_ac_rev18_pa2ga(dev, core);

		if (pa && pa[2])
			b43warn(dev->wl,
				"AC-PHY: core %u has a third pa2ga word, not applied\n",
				core);
	}
	return b43_phy_ac_op_allocate(dev);
}

/*
 * With all chains and no limit on the OFDM rates, the 2.4 GHz power is above
 * that of macOS. The masks are those of 0x05d6 and 0x05d8. The limits give
 * the target in 0x0646 and the OFDM power offsets back. On channel 1 macOS
 * sometimes takes the masks 2 and 2, for a reason not known.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20]
 */
const struct b43_phy_ac_tx_limit b43_phy_ac_rev18_tx_limits[] = {
	{  1,  1, 76, 72, 0x1, 0x1 },
	{  2, 11, 78, 74, 0x5, 0x5 },
	{ 12, 12, 74, 64, 0x7, 0x7 },
	{ 13, 13, 60, 50, 0x7, 0x7 },
	{ }
};

/* The state of phy_ac.c, with the 2.4 GHz tables of this revision. */
void b43_phy_ac_rev18_op_prepare_structs(struct b43_wldev *dev)
{
	b43_phy_ac_op_prepare_structs(dev);
	dev->phy.ac->txgain_2g = b43_actab_txgain_2g_rev18;
	dev->phy.ac->idle_tssi_meas = b43_phy_ac_rev18_idle_tssi_meas;
	dev->phy.ac->tx_limits = b43_phy_ac_rev18_tx_limits;
}

/*
 * PHY half of the AFE stage on rev 18. macOS clears bit 0 of 0x05a0 here.
 * b43_phy_ac_rev18_set_pdet() sets it again.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
 *   318252-318283, 318776-318801, 321502-321527, 323098-323123]
 */
static void b43_phy_ac_rev18_afe_stage(struct b43_wldev *dev, u16 afe_728)
{
	u8 core, num_cores = dev->phy.ac->num_cores;

	for (core = 0; core < num_cores; core++) {
		u16 co = core * 0x200;

		b43_phy_maskset(dev, 0x0728 + co, (u16)~0x3800, afe_728);
		b43_phy_maskset(dev, 0x0721 + co, (u16)~0x4000, 0x4000);
	}
	for (core = 0; core < num_cores; core++) {
		u16 co = core * 0x200;

		b43_phy_maskset(dev, 0x0729 + co, (u16)~0x1000, 0x1000);
		b43_phy_maskset(dev, 0x0721 + co, (u16)~0x1000, 0x1000);
	}
	b43_phy_maskset(dev, 0x05a0, (u16)~0x0001, 0x0000);
}

/*
 * As b43_radio_2069_afe_lpf_stage(), but the PHY half is
 * b43_phy_ac_rev18_afe_stage(), bit 7 of radio 0x0049 is set where rev 1 clears
 * it, and radio 0x002c gets 0xa000.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20; 7044-7059]
 */
static void b43_radio_2069_rev18_afe_lpf_stage(struct b43_wldev *dev, u16 afe_728)
{
	B43_AC_FN();
	static const u16 clr49[] = {
		0xe000, 0x1800, 0x0400, 0x0300, 0x0040,
	};
	u8 core, num_cores = dev->phy.ac->num_cores;
	unsigned int k;

	b43_phy_ac_rev18_afe_stage(dev, afe_728);
	for (core = 0; core < num_cores; core++) {
		u16 co = core * 0x200;

		b43_radio_set(dev, 0x0045 + co, 0x0080);
		for (k = 0; k < ARRAY_SIZE(clr49); k++)
			b43_radio_mask(dev, 0x0049 + co, (u16)~clr49[k]);
		b43_radio_set(dev, 0x0049 + co, 0x0080);
		b43_radio_maskset(dev, 0x002c + co, (u16)~0xf000, 0xa000);
	}
}

/*
 * The FEM control table of the MacBook Pro 2015 (femctrl 2, sub-type 4), the
 * only board with this PHY that has a capture. A core's table is at 0x100 times
 * the core, with 256 cells for core 0 and 64 for the others.
 *
 * After the table macOS writes chipcontrol bits 2 and 3, then bit 8 of 0x040a
 * and 0x0414. It also writes back 0x0417, 0x0418 and the three chipcommon GPIO
 * registers with no change.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
 *   319321-319345]
 */
static void b43_phy_ac_rev18_set_regtbl_on_femctrl(struct b43_wldev *dev)
{
	B43_AC_FN();
	static const struct {
		const u8 *cells;
		u16 n;
	} tbl[3] = {
		{ b43_actab_fem_fc2_sub4_c0, ARRAY_SIZE(b43_actab_fem_fc2_sub4_c0) },
		{ b43_actab_fem_fc2_sub4_c1, ARRAY_SIZE(b43_actab_fem_fc2_sub4_c1) },
		{ b43_actab_fem_fc2_sub4_c2, ARRAY_SIZE(b43_actab_fem_fc2_sub4_c2) },
	};
	struct ssbn_sprom *sprom = dev->dev->bus_sprom;
	unsigned int core;
	u16 saved;

	saved = b43_phy_ac_rev18_gate_lock(dev);

	for (core = 0; core < min_t(unsigned int, dev->phy.ac->num_cores,
				    ARRAY_SIZE(tbl)); core++)
		b43_actab_write_bulk(dev, B43_ACTAB_FEMCTRL,
				     (u16)(0x100 * core), 8, tbl[core].n,
				     tbl[core].cells);

	b43_phy_ac_chipctl_set(dev, 0x0000000c);
	b43_phy_ac_fem_040a_set(dev);
	b43_phy_write(dev, 0x0414, 0x0555);

	if (sprom->boardflags_lo & B43_BFL_BTCOEXIST)
		b43_phy_ac_chipctl_set(dev, 0x01000000);

	b43_phy_ac_rev18_gate_unlock(dev, saved);
}

/*
 * As b43_phy_ac_post_rfseq_misc_setup(), but 0x01ec is written right after
 * 0x02e4 instead, and here the low byte of 0x0363, bit 1 of 0x0176, and
 * 0x16db.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
 *   321027-321031]
 */
static u16 b43_phy_ac_rev18_post_rfseq_misc_setup(struct b43_wldev *dev)
{
	B43_AC_FN();

	b43_phy_read_log(dev, 0x000b);

	/* Only on a board that leaves a chain out. The MacBook uses all. */
	if (hweight8(dev->phy.ac->coremask) != dev->phy.ac->num_cores)
		b43_phy_ac_rxcore_setstate(dev, dev->phy.ac->coremask);

	b43_phy_maskset(dev, 0x0363, (u16)~0x00ff, 0x0078);
	b43_phy_maskset(dev, 0x0176, (u16)~0x0002, 0x0002);
	b43_phy_write(dev, 0x16db, 0xa04e);
	return b43_phy_ac_rev18_gate_lock(dev);
}

/*
 * As b43_phy_ac_coeff_bank_init(), without two of its groups. macOS writes
 * 0x0250 and 0x0261-0x0263 only when the width changes, so never on 2.4 GHz at
 * 20 MHz, and never accesses 0x034d-0x0353, 0x028d, 0x04d7 and 0x04db.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015, all four captures]
 */
static void b43_phy_ac_rev18_coeff_bank_init(struct b43_wldev *dev)
{
	B43_AC_FN();

	b43_phy_ac_coeff_bank_lut(dev);
	b43_phy_ac_coeff_bank_0312(dev);
	b43_phy_ac_coeff_bank_cores(dev);
}

/*
 * Power-detector setup on rev 18. The block is at 0x05a0-0x05c9. macOS never
 * writes the rev 1 block at 0x0550-0x0559, on any channel.
 *
 * The bits of 0x05a0, 0x05a1, 0x05ab, 0x05ae and 0x05c1 are those that change
 * on the first call of a start. macOS also writes back 0x05ac, 0x05ad, 0x05ca
 * and, on the second call, 0x03a9 with no change.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
 *   318332-318377, 318850-318906]
 */
static void b43_phy_ac_rev18_set_pdet(struct b43_wldev *dev, bool full)
{
	b43_phy_set(dev, 0x05a0, 0xfffd);
	b43_phy_maskset(dev, 0x05a1, (u16)~0x000f, 0x0005);
	b43_phy_maskset(dev, 0x05a1, (u16)~0x00f0, 0x0050);
	b43_phy_write(dev, 0x05a2, 0x0000);
	b43_phy_write(dev, 0x05a3, 0x0000);
	b43_phy_write(dev, 0x05a4, 0x0bb8);
	b43_phy_write(dev, 0x05a5, 0x0bb8);
	b43_phy_write(dev, 0x05a6, 0x03e8);
	b43_phy_write(dev, 0x05a7, 0x03e8);
	b43_phy_write(dev, 0x05c6, 0x0bb8);
	b43_phy_write(dev, 0x05c7, 0x0bb8);
	b43_phy_write(dev, 0x05c8, 0x03e8);
	b43_phy_write(dev, 0x05c9, 0x03e8);
	b43_phy_write(dev, 0x05a8, 0xe848);
	b43_phy_write(dev, 0x05a9, 0x0001);
	b43_phy_set(dev, 0x05c1, 0x0004);
	b43_phy_set(dev, 0x05ab, 0x4000);
	b43_phy_set(dev, 0x05ab, 0x0200);
	b43_phy_set(dev, 0x05ab, 0x0004);
	b43_phy_set(dev, 0x05ae, 0x001e);
	if (!full)
		return;
	b43_phy_write(dev, 0x01ce, 0x0203);
	b43_phy_write(dev, 0x01f7, 0x1028);
	b43_phy_write(dev, 0x02f7, 0x204d);
	b43_phy_write(dev, 0x02f3, 0x204d);
	b43_phy_write(dev, 0x02e0, 0x07aa);
	b43_phy_write(dev, 0x019f, 0x0060);
	b43_phy_write(dev, 0x0358, 0xc07f);
	b43_phy_write(dev, 0x0359, 0x0064);
	b43_phy_write(dev, 0x035a, 0x0064);
}

/* As b43_phy_ac_analog_on_reset(), for the rev 18 functions it calls. */
static void b43_phy_ac_rev18_analog_on_reset(struct b43_wldev *dev, u16 *saved_outer_out)
{
	B43_AC_FN();
	struct b43_phy_ac *aphy = dev->phy.ac;
	u8 core, num_cores = dev->phy.ac->num_cores;
	u16 saved;

	b43_phy_ac_rev18_set_pdet(dev, true);

	/*
	 * Outer table-write gate: taken here, released by the caller after
	 * rfseq_tbl_init(), with no intermediate unlock in the stock sequence.
	 * The nested sub-locks emit idempotent masksets, as in the capture.
	 */
	*saved_outer_out = b43_phy_ac_rev18_gate_lock(dev);

	b43_phy_ac_rev18_set_regtbl_on_femctrl(dev);

	b43_phy_ac_set_analog_tx_lpf(dev, 0x1ff, -1, -1, -1,
				     aphy->lpf_cap0, aphy->lpf_cap1, 0xffffffff);


	/*
	 * TX AFE dacbuf cap: dacbuf_cap into the 6-bit cap field (bits 0..5 or
	 * 6..11 by stage) of all 9 stages on every active core, keeping the
	 * base the cell carries (0x0b20 for stages 0-7, 0x0020 for stage 8).
	 * dacbuf_cap is (RCCAL_G & 0x03e0) >> 5.
	 */
	{
		static const u16 base[3]  = { 0x3f0, 0x60, 0xd0 };
		static const u8  add[9]   = { 0xb, 0xb, 0xc, 0xc, 0xe, 0xe, 0xf, 0xf, 0xa };
		static const u8  shift[9] = { 0, 6, 0, 6, 0, 6, 0, 6, 0 };
		unsigned int stage;

		saved = b43_phy_ac_rev18_gate_lock(dev);
		for_each_set_bit(core, &dev->phy.ac->coremask, num_cores) {
			for (stage = 0; stage < 9; stage++) {
				u16 off = base[core] + add[stage];
				u16 cur, out, field;

				b43_actab_read_bulk(dev, B43_ACTAB_RFSEQ, off, 16, 1, &cur);
				field = ((cur >> shift[stage]) & 0x20) | aphy->dacbuf_cap;
				if (shift[stage] == 0)
					out = field | (cur & 0xfc0);
				else
					out = (u16)(field << 6) | (cur & 0x3f);

				b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, off, 16, 1, &out);
			}
		}
		b43_phy_ac_rev18_gate_unlock(dev, saved);
	}

	/*
	 * RX-LPF: the table-7 {lo,hi} cells carry a per-row base (lo bits 0-5 =
	 * 0x00/0x09/0x12, hi 0) that the RMW keeps, rewriting the cap fields f6
	 * (bits 6..13) and f17 (bits 17..): f17 = lpf_cap1, f6 = (lpf_cap0 *
	 * rx_k[row]) >> 8 with the rx_k of rev 1. The rows are the three
	 * operating widths, and macOS writes all three at every width.
	 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
	 *   320160-320339]
	 */
	{
		const u16 (*lo_off)[3] = b43_phy_ac_rxlpf_lo_cell;
		static const u16 hi_off[3][3] = {
			{ 0x360, 0x370, 0x380 },
			{ 0x361, 0x371, 0x381 },
			{ 0x440, 0x442, 0x444 },
		};
		static const u16 rx_k[3] = { 221, 215, 215 };
		unsigned int stage;

		for (stage = 0; stage < 3; stage++) {
			saved = b43_phy_ac_rev18_gate_lock(dev);
			for_each_set_bit(core, &dev->phy.ac->coremask, num_cores) {
				u16 off_lo, off_hi;
				u16 lo, hi;
				u32 v;


				off_lo = lo_off[stage][core];
				off_hi = hi_off[stage][core];

				b43_actab_read_bulk(dev, B43_ACTAB_RFSEQ, off_lo, 16, 1, &lo);
				b43_actab_read_bulk(dev, B43_ACTAB_RFSEQ, off_hi, 16, 1, &hi);
				v = ((u32)hi << 16) | lo;
				v = (v & 0x1ffc03f) |
				    ((u32)(((u32)aphy->lpf_cap0 * rx_k[stage]) >> 8) << 6);
				v = (v & 0x1ffff)   | ((u32)aphy->lpf_cap1 << 17);
				lo = (u16)v;
				hi = (u16)(v >> 16) & 0x1ff;

				b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, off_lo, 16, 1, &lo);
				b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, off_hi, 16, 1, &hi);
			}
			b43_phy_ac_rev18_gate_unlock(dev, saved);
		}
	}
}

/*
 * As b43_phy_ac_rfseq_tbl_init(), with the command tables of rev 18 and the
 * two delay tables it loads at 0x070 and 0x080.
 */
static void b43_phy_ac_rev18_rfseq_tbl_init(struct b43_wldev *dev)
{
	B43_AC_FN();
	static const u16 spexp_pad = 0x0020;
	static const u16 spexp_off[] = { 0x3c6, 0x3c7, 0x3d6, 0x3d7, 0x3e6, 0x3e7 };
	size_t i;

	b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, 0x020, 16, 16,
			     b43_actab_rfseq_reset2rx_cmd_rev18);
	b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, 0x090, 16, 16, b43_actab_rfseq_reset2rx_dly);
	b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, 0x121, 16,  2, b43_actab_rfseq_updl_lpf_hpc);
	b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, 0x131, 16,  2, b43_actab_rfseq_updl_lpf_hpc);
	b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, 0x124, 16,  2, b43_actab_rfseq_updl_tia_hpc);
	b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, 0x137, 16,  2, b43_actab_rfseq_updl_tia_hpc);
	b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, 0x000, 16, 16,
			     b43_actab_rfseq_rx2tx_cmd_rev18);
	b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, 0x070, 16, 16,
			     b43_actab_rfseq_rx2tx_dly_rev18);
	b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, 0x010, 16, 16,
			     b43_actab_rfseq_tx2rx_cmd_rev18);
	b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, 0x080, 16, 16,
			     b43_actab_rfseq_tx2rx_dly_rev18);

	for (i = 0; i < ARRAY_SIZE(spexp_off); i++)
		b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, spexp_off[i], 16, 1, &spexp_pad);

	b43_actab_write_bulk(dev, 0x10, 0x4c4, 32, 243, b43_actab_txv_for_spexp);
}

/*
 * Reset-time PHY register block, see b43_phy_ac_set_reg_on_reset(). The rev 18
 * block is the same on 2.4 GHz and 5 GHz at 20, 40 and 80 MHz. macOS also reads
 * and writes back 0x05ab, 0x0176, 0x02d6, 0x02d7, 0x0836 to 0x0839 and 0x0852
 * with no change. Their fields are unknown, so this driver leaves them alone.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20; 318632-318759]
 */
static void b43_phy_ac_rev18_set_reg_on_reset(struct b43_wldev *dev)
{
	B43_AC_FN();
	u8 c, num_cores = dev->phy.ac->num_cores;

	/*
	 * The RF-seq override gate back to what channel_switch_prep() found
	 * (clear in the captures) before the reset block.
	 */
	b43_phy_maskset(dev, B43_PHY_AC_REG_TBL_WRITE_GATE,
			(u16)~B43_PHY_AC_RF_SEQ_OVERRIDE_GATE,
			dev->phy.ac->gate_prep_saved &
			B43_PHY_AC_RF_SEQ_OVERRIDE_GATE);
	b43_phy_set(dev, B43_PHY_AC_REG_TBL_WRITE_GATE, 0x01c0);
	b43_phy_write(dev, 0x03c4, 0x0668);
	b43_phy_maskset(dev, B43_PHY_AC_REG_TBL_WRITE_GATE,
			(u16)~0x0200, 0x0200);
	b43_phy_maskset(dev, B43_PHY_AC_REG_TBL_WRITE_GATE,
			(u16)~0x003c, 0x0010);
	b43_phy_maskset(dev, B43_PHY_AC_REG_TBL_WRITE_GATE,
			(u16)~0x0001, 0x0001);
	b43_phy_maskset(dev, B43_PHY_AC_REG_TBL_WRITE_GATE,
			(u16)~0x0001, 0x0000);
	b43_phy_write(dev, 0x01f2, 0x00c8);
	b43_phy_write(dev, 0x0026, 0x0092);
	b43_phy_write(dev, 0x0025, 0x0030);

	b43_phy_maskset(dev, 0x040f, (u16)~0x0200, 0);

	/* In the stock driver's order. */
	b43_phy_maskset(dev, 0x02f1, (u16)~0x0020, 0);
	b43_phy_maskset(dev, 0x02ed, (u16)~0x0020, 0);
	b43_phy_maskset(dev, 0x02f9, (u16)~0x0020, 0);
	b43_phy_maskset(dev, 0x02f5, (u16)~0x0020, 0);
	b43_phy_write(dev, 0x02eb, 0x204d);
	b43_phy_write(dev, 0x02ef, 0x204d);
	b43_phy_write(dev, 0x02f7, 0x204d);
	b43_phy_write(dev, 0x02f3, 0x204d);

	b43_phy_write(dev, B43_PHY_AC_RFCTL1, 0x0000);
	/*
	 * Rev 1 clears bit 12 here. macOS writes 0x7000 back at every chip start.
	 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
	 *   318708-318709]
	 */
	b43_phy_maskset(dev, 0x01ca, (u16)~0x1000, 0x1000);

	b43_phy_ac_rev18_reset_cca(dev);

	b43_phy_maskset(dev, 0x0072, (u16)~0x0004, 0x0004);
	b43_phy_maskset(dev, 0x01b0, (u16)~0x0020, 0);
	b43_phy_maskset(dev, 0x01b1, (u16)~0x1000, 0x1000);
	b43_phy_maskset(dev, 0x01b6, (u16)~0x8000, 0);

	for (c = 0; c < num_cores; c++) {
		b43_phy_maskset(dev, 0x0690 + c * 0x0200, (u16)~0x0200, 0x0200);
		b43_phy_maskset(dev, 0x0690 + c * 0x0200, (u16)~0x0400, 0x0400);
	}

	b43_phy_write(dev, 0x01e6, 0x0030);
	b43_phy_write(dev, 0x0020, 0x0012);
	b43_phy_write(dev, 0x0027, 0x02a8);
}

/*
 * The second RF sequencer setup of the channel setup. Rev 1 has it before
 * 0x0197, rev 18 after the AvVmid cells.
 */
static void b43_phy_ac_rev18_rfseq_second_setup(struct b43_wldev *dev)
{
	{
		unsigned int core;
		unsigned int num_cores = dev->phy.ac->num_cores;

		for_each_set_bit(core, &dev->phy.ac->coremask, num_cores) {
			u16 stride = (u16)(core * 0x200);

			b43_phy_maskset(dev, 0x073a + stride,
					(u16)~0x0080, 0x0080);
			b43_phy_maskset(dev, B43_PHY_AC_AFE_C1 + stride,
					(u16)~0x0200, 0x0200);
		}
	}

	{
		unsigned int core;
		unsigned int num_cores = dev->phy.ac->num_cores;
		const u16 (*cmd_tbl)[8] = b43_actab_rfseq_2_cmd[0];
		const u16 (*dly_tbl)[8] = b43_actab_rfseq_2_dly[0];

		for (core = 0; core < num_cores && core < 3; core++) {
			u16 cmd_off = (u16)(0x0030 + core * 0x10);
			u16 dly_off = (u16)(0x00a0 + core * 0x10);

			b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, cmd_off, 16, 8,
					     cmd_tbl[core]);
			b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, dly_off, 16, 8,
					     dly_tbl[core]);
		}
	}
}

/*
 * As b43_phy_ac_farrow_setup() for 2.4 GHz at 20 MHz, but bit 5 of 0x0199 and
 * 0x01a0 is clear, and macOS changes core 1's word one field at a time.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
 *   321766-321780]
 */
static void b43_phy_ac_rev18_farrow_setup(struct b43_wldev *dev,
					  struct ieee80211_channel *channel)
{
	u16 core0;
	B43_AC_FN();
	const struct b43_phy_ac_farrow_mode *m = &b43_phy_ac_farrow_mode_2g_20;
	unsigned int freq = channel->center_freq;
	u32 ratio, dphase;
	u16 mu;

	B43_PHY_AC_REQUIRE_HELD(dev, 0);

	ratio = (u32)DIV_ROUND_CLOSEST(freq * m->mul * (1u << 18), m->div);
	dphase = (u32)DIV_ROUND_CLOSEST_ULL(m->dphase_num, m->mul * freq);
	mu = (u16)(m->mu | ((ratio >> 24) & 0x3) << 7);
	mu &= (u16)~0x0020;

	b43_phy_write(dev, 0x019a, ratio & 0xffff);
	b43_phy_write(dev, 0x019b, (ratio >> 16) & 0xff);
	b43_phy_write(dev, 0x019c, m->cfg);
	b43_phy_write(dev, 0x0199, mu);

	b43_phy_mask(dev, 0x01a0, (u16)~0x0020);
	b43_phy_maskset(dev, 0x01a0, (u16)~0x0007, mu & 0x0007);
	b43_phy_write(dev, 0x01a1, ratio & 0xffff);
	b43_phy_write(dev, 0x01a2, (ratio >> 16) & 0xff);
	b43_phy_write(dev, 0x01a3, m->cfg);
	b43_phy_maskset(dev, 0x01a0, (u16)~0x0180, mu & 0x0180);

	b43_phy_write(dev, 0x1603, dphase & 0xffff);
	b43_phy_write(dev, 0x1602, dphase >> 16);
	b43_phy_write(dev, 0x1607, dphase & 0xffff);
	b43_phy_write(dev, 0x1606, dphase >> 16);

	core0 = b43_phy_read_log(dev, 0x0601);

	b43_phy_write(dev, 0x1601, core0);

}

/*
 * The high byte of the CRS registers: 0x20 at every width, 0x36 on rev 1.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20; 10741-10756]
 */
static void b43_phy_ac_rev18_crs_regs_write_high(struct b43_wldev *dev, u16 val)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(b43_phy_ac_crs_regs); i++)
		b43_phy_maskset(dev, b43_phy_ac_crs_regs[i],
				(u16)~0xff00, val);
}

/*
 * The CRS threshold of ladder entry @idx, always with the 4 that
 * b43_phy_ac_crs_min_pwr() adds when cold or on rev 0 and 1: macOS goes to 0x54
 * at 20 MHz and 0x43 at 40 and 80 MHz. Neither is in its row of the ladder, and
 * both are an entry plus 4.
 */
static u8 b43_phy_ac_rev18_crs_min_pwr(struct b43_wldev *dev, unsigned int idx)
{
	return (u8)(b43_phy_ac_crs_ladder[b43_ppr_bw(dev->phy.ac->cal_width)][idx] + 4);
}

/* As b43_phy_ac_crs_write(), for the rev 18 functions it calls. */
static void b43_phy_ac_rev18_crs_write(struct b43_wldev *dev, unsigned int idx,
				       bool cold, bool bank)
{
	/*
	 * b43_phy_ac_crs_regs in the order of macOS
	 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
	 *   10693-10708]
	 */
	static const u16 regs[8] = {
		0x0324, 0x0321, 0x032a, 0x0327,
		0x0330, 0x032d, 0x0333, 0x0336,
	};
	u8 crs = b43_phy_ac_rev18_crs_min_pwr(dev, idx);
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(regs); i++)
		b43_phy_maskset(dev, regs[i], (u16)~0x00ff, crs);
	dev->phy.ac->crs_low = crs;

	if (bank) {
		b43_phy_ac_prog_bank_0910(dev);
		b43_phy_ac_crs_note_prog(dev, idx);
	} else {
		dev->phy.ac->crs_prog[0] = (u8)idx;
	}

	b43_cal_begin(dev, B43_CAL_CRS);
	b43_cal_report(dev, AC_CAL_CRS_WRITTEN, idx, crs);
}

/* As b43_phy_ac_op_pwork_60sec(), for the rev 18 functions it calls. */
void b43_phy_ac_rev18_op_pwork_60sec(struct b43_wldev *dev)
{
	bool cold = (dev->phy.ac->cal_cycles < 2);
	unsigned int idx;
	u8 crs;

	B43_AC_FN();
	B43_AC_BLOCK(dev, "pwork_60sec");

	idx = b43_phy_ac_crs_index(dev, 0);
	crs = b43_phy_ac_rev18_crs_min_pwr(dev, idx);

	if (dev->phy.ac->cal_cycles < 2)
		dev->phy.ac->cal_cycles++;

	/*
	 * Only when the threshold changes. The core calls this every minute,
	 * and the stock driver does not rewrite on a cadence: over the 43 cold
	 * segments the CRS writes are chanspec_tail() and block E, plus at most
	 * one or two at bss-up, never at a multiple of 60 s (none of the six
	 * segments past 120 turns has one at turn 121).
	 */
	if (crs == dev->phy.ac->crs_low)
		return;

	b43_phy_ac_rev18_crs_write(dev, idx, cold, false);
}

/*
 * As b43_phy_ac_chanspec_tail() for 2.4 GHz at 20 MHz, but a start with no
 * noise sample takes the constant CRS index (macOS writes 0x3a after each of
 * the 31 chip starts in the four sta captures), the ten raw values are those of
 * rev 18, and it ends with radio 0x08ec.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
 *   321923-322014]
 */
static void b43_phy_ac_rev18_chanspec_tail(struct b43_wldev *dev)
{
	B43_AC_FN();
	/*
	 * 0x00ec-0x00f5, the same on every channel and width of the BCM43602
	 * captures.
	 */
	static const u16 raw[10] = {
		0x0edb, 0x01cb, 0x0003, 0x0d1d, 0x0192,
		0x0003, 0x0c33, 0x00f3, 0x0003, 0x0076,
	};
	const u16 gain = 0x00ff;
	unsigned int crs_idx;
	unsigned int i;

	/*
	 * CRS minimum power. The sample is latched by the watchdog, which runs
	 * after this, so the index in force is the one the previous cycle left:
	 * the first block of a cycle repeats the standing value, and only a
	 * sub-band change resets it to the floor.
	 */
	if (dev->phy.ac->status_mask & B43_PHY_AC_STATE_FIRST_BRINGUP ||
	    !dev->phy.ac->crs_ring_len)
		crs_idx = 4;	/* 0x3a, entry 4 of the ladder plus 4 */
	else
		crs_idx = b43_phy_ac_crs_index(dev, 0);

	b43_phy_maskset(dev, 0x0164, (u16)~0x0010, 0x0000);
	b43_phy_maskset(dev, 0x030f, (u16)~0xc000, 0x0000);

	b43_phy_write(dev, 0x031c, gain);
	b43_phy_write(dev, 0x031d, gain);
	b43_phy_write(dev, 0x031e, gain);
	b43_phy_write(dev, 0x031f, gain);

	b43_phy_ac_rev18_crs_write(dev, crs_idx, true, true);
	b43_phy_ac_rev18_crs_regs_write_high(dev, 0x2000);

	/* One access here, two on rev 1. No bit of it changes in the capture. */
	b43_phy_mask(dev, 0x03a9, (u16)~0x0840);

	for (i = 0; i < ARRAY_SIZE(raw); i++)
		b43_phy_write(dev, (u16)(0x00ec + i), raw[i]);

	b43_radio_mask(dev, 0x08ec, (u16)~0x0040);
	b43_radio_mask(dev, 0x08ec, (u16)~0x0001);
}

/*
 * As b43_phy_ac_avvmid_cell() for 2.4 GHz. The MacBook Pro 2015 has pdgain2g
 * 24, one more than the default sets go. macOS writes Av 2 and Vmid 120 for the
 * three chains on every channel of the captures.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015, all four captures]
 */
static u16 b43_phy_ac_rev18_avvmid_cell(struct b43_wldev *dev,
					unsigned int core)
{
	const struct ssbn_sprom *sprom = dev->dev->bus_sprom;

	if (sprom->pdgain2g == 24 && !(sprom->boardflags3 & B43_BFL3_AVVIM))
		return 120 << 3 | 2;
	return b43_phy_ac_avvmid_cell(dev, core, true, 0);
}

/*
 * The channel setup, see b43_phy_ac_channel_setup(). What rev 18 does otherwise
 * is at each place below.
 */
static void b43_phy_ac_rev18_channel_setup(struct b43_wldev *dev,
					   const struct b43_phy_ac_channeltab_e_radio2069 *e,
					   struct ieee80211_channel *new_channel)
{
	B43_AC_FN();
	unsigned int i;
	u16 gate, inner;

	B43_PHY_AC_REQUIRE_HELD(dev, B43_PHY_AC_STATE_AFE_OFF);

	if (!e) {
		b43err(dev->wl, "AC-PHY: no channel table entry, skipping setup\n");
		return;
	}

	b43_phy_ac_rev18_set_reg_on_reset(dev);

	b43_phy_maskset(dev, 0x02d1, (u16)~0x00f0, 0x0040);
	b43_phy_maskset(dev, 0x02d1, (u16)~0x0f00, 0x0400);
	b43_phy_maskset(dev, 0x02d2, (u16)~0x00f0, 0x0040);
	b43_phy_maskset(dev, 0x02d2, (u16)~0x0f00, 0x0400);
	/*
	 * rev 18 sets the other two nibbles too. Both registers end at 0x2444.
	 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
	 *   318768-318775]
	 */
	b43_phy_maskset(dev, 0x02d1, (u16)~0x000f, 0x0004);
	b43_phy_maskset(dev, 0x02d1, (u16)~0xf000, 0x2000);
	b43_phy_maskset(dev, 0x02d2, (u16)~0x000f, 0x0004);
	b43_phy_maskset(dev, 0x02d2, (u16)~0xf000, 0x2000);

	b43_radio_2069_rev18_afe_lpf_stage(dev, 0x0000);

	/*
	 * analog_on_reset() opens the outer gate and it covers rfseq_tbl_init()
	 * too: the stock driver emits no unlock or relock between the two
	 * blocks, the last RX-LPF inner unlock being immediately followed by
	 * the first table write of the second.
	 */
	{
		u16 saved_outer;

		b43_phy_ac_rev18_analog_on_reset(dev, &saved_outer);
		b43_phy_ac_rev18_rfseq_tbl_init(dev);

		b43_phy_ac_rev18_gate_unlock(dev, saved_outer);
	}

	gate = b43_phy_ac_rev18_post_rfseq_misc_setup(dev);

	/*
	 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
	 *   321037-321433]
	 */
	b43_actab_write_bulk(dev, B43_ACTAB_TXGAIN, 0x0000, 48, 128,
			     b43_actab_get_tx_gain_table(dev)[0]);

	{
		unsigned int core;
		unsigned int num_cores = dev->phy.ac->num_cores;

		for_each_set_bit(core, &dev->phy.ac->coremask, num_cores) {
			u16 stride = (u16)(core * 0x200);

			b43_phy_maskset(dev, 0x0072, (u16)~0x0004, 0x0004);
			b43_phy_maskset(dev, 0x0727 + stride,
					(u16)~0x0004, 0x0004);
			b43_phy_maskset(dev, 0x073c + stride,
					(u16)~0x0010, 0x0000);
		}
	}

	b43_phy_ac_radio_percore_setup_1(dev);

	b43_phy_ac_rev18_afe_stage(dev, 0x3800);

	{
		unsigned int core;
		unsigned int num_cores = dev->phy.ac->num_cores;

		for (core = 0; core < num_cores; core++) {
			u16 phy_stride = (u16)(core * 0x200);
			u16 rad_stride = (u16)(core * 0x200);

			b43_phy_maskset(dev, 0x0729 + phy_stride,
					(u16)~0x1000, 0x1000);
			b43_phy_maskset(dev, 0x0721 + phy_stride,
					(u16)~0x1000, 0x1000);
			b43_radio_maskset(dev, 0x0033 + rad_stride,
					  (u16)~0xf000, 0xa000);
		}
	}

	{
		unsigned int core;
		unsigned int num_cores = dev->phy.ac->num_cores;

		for_each_set_bit(core, &dev->phy.ac->coremask, num_cores) {
			u16 tbl_off = (u16)(0x0060 + core * 4);
			u16 rad_stride = (u16)(core * 0x200);
			u16 phy_stride = (u16)(core * 0x200);


			b43_actab_zerofill(dev, B43_ACTAB_IQLOCAL, tbl_off, 16, 2);
			b43_actab_zerofill(dev, B43_ACTAB_IQLOCAL, (u16)(tbl_off + 2), 16, 1);
			b43_radio_write(dev, 0x0002 + rad_stride, 0);
			b43_radio_write(dev, 0x0003 + rad_stride, 0);
			b43_radio_write(dev, 0x0004 + rad_stride, 0);
			b43_radio_write(dev, 0x0005 + rad_stride, 0);
			b43_phy_write(dev, 0x06a0 + phy_stride, 0);
			b43_phy_write(dev, 0x06a1 + phy_stride, 0);
		}
	}

	b43_phy_ac_rev18_gate_unlock(dev, gate);
	/* Rev 1 locks the table gate before the bank, macOS after it. */
	b43_phy_ac_rev18_coeff_bank_init(dev);
	gate = b43_phy_ac_rev18_gate_lock(dev);

	/*
	 * Second pass of set_analog_tx_lpf, on stage 8 only, under a lock
	 * nested in the one above, hence the _locked variant.
	 *
	 * The first pass lays down 0x0db, and this one replaces stage 8 with
	 * 0x16b. Rev 1 keeps 0x0db at 20 MHz.
	 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
	 *   321685-321742]
	 */
	inner = b43_phy_ac_rev18_gate_lock(dev);
	{
		const u16 base = 0x016b;

		b43_phy_ac_set_analog_tx_lpf_locked(dev, 0x100,
						    base & 7,
						    (base >> 6) & 7,
						    (base >> 3) & 7,
						    dev->phy.ac->lpf_cap0,
						    dev->phy.ac->lpf_cap0,
						    0xffffffff);
	}
	b43_phy_ac_rev18_gate_unlock(dev, inner);

	b43_phy_ac_rx_evm_shaping_override(dev);

	/*
	 * Then unlock the outer gate so that the raw PHY writes that follow get
	 * through.
	 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
	 *   321757-321765]
	 */
	b43_phy_write(dev, 0x0197, 0x0014);
	b43_phy_write(dev, 0x0198, 0x0010);
	b43_phy_write(dev, 0x02eb, 0x2055);
	b43_phy_write(dev, 0x02ef, 0x2055);
	b43_phy_write(dev, 0x02f7, 0x204d);
	b43_phy_write(dev, 0x02f3, 0x204d);
	b43_phy_write(dev, 0x0d32, 0x0014);
	b43_phy_ac_rev18_gate_unlock(dev, gate);

	b43_phy_ac_rev18_farrow_setup(dev, new_channel);

	gate = b43_phy_ac_rev18_gate_lock(dev);

	{
		struct b43_phy_ac *ac = dev->phy.ac;
		unsigned int c;

		for_each_set_bit(c, &ac->coremask, ac->num_cores) {
			u16 off = (u16)(0x03cd + 0x10 * c);
			u16 val = b43_phy_ac_rev18_avvmid_cell(dev, c);

			b43_actab_read_log(dev, B43_ACTAB_RFSEQ, off, 1);
			b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ, off, 16, 1, &val);
		}
	}

	b43_phy_ac_rev18_gate_unlock(dev, gate);

	/*
	 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
	 *   321823-321916]
	 */
	gate = b43_phy_ac_rev18_gate_lock(dev);
	b43_phy_maskset(dev, B43_PHY_AC_REG_TBL_WRITE_GATE,
			(u16)~B43_PHY_AC_RF_SEQ_OVERRIDE_GATE,
			B43_PHY_AC_RF_SEQ_OVERRIDE_GATE);
	b43_phy_ac_rev18_rfseq_second_setup(dev);
	b43_phy_ac_rev18_gate_unlock(dev, gate);
	b43_phy_maskset(dev, B43_PHY_AC_REG_TBL_WRITE_GATE,
			(u16)~B43_PHY_AC_RF_SEQ_OVERRIDE_GATE, 0);

	/*
	 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
	 *   321917-321922]
	 */
	for (i = 0; i < 6; i++)
		b43_phy_write(dev, B43_PHY_AC_BW1A + i, e->phy_bw[i]);

	b43_phy_ac_rev18_chanspec_tail(dev);
}

/*
 * As b43_phy_ac_post_switch_calibrations(), but macOS on the BCM43602 does not
 * calibrate in the attach. It calibrates after the scan.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
 *   attach 2-17939, calibration 506389 onward]
 */
static void b43_phy_ac_rev18_post_switch_calibrations(struct b43_wldev *dev)
{
	B43_AC_FN();
	/*
	 * Entered with the MAC enabled and the classifier in WAITED mode
	 * (MAC_EN | RX_OFDM | RX_WAITED); cal_idle_tssi() sets CLIP_ALL_DIS
	 * and suspends the MAC itself. RX_WAITED is the minimum precondition,
	 * and CCA_RESET is incompatible with any radio operation.
	 */
	B43_PHY_AC_REQUIRE(dev,
			   B43_PHY_AC_STATE_RX_WAITED,
			   B43_PHY_AC_STATE_CCA_RESET);

	if (dev->phy.ac->status_mask & B43_PHY_AC_STATE_FIRST_BRINGUP ||
	    !b43_phy_ac_may_calibrate_tx(dev)) {
		b43_phy_ac_post_bringup_tail(dev);
		return;
	}

	if (!b43_phy_ac_calibrate(dev))
		return;
	b43_phy_ac_post_bringup_tail(dev);
}

/* As b43_phy_ac_op_channel_calibrate(), for the rev 18 functions it calls. */
void b43_phy_ac_rev18_op_channel_calibrate(struct b43_wldev *dev,
					   bool cac_done)
{
	if (cac_done) {
		b43_phy_ac_bss_up(dev);
		return;
	}
	B43_AC_FN();
	if (dev->radar_arm)
		ieee80211_queue_delayed_work(dev->wl->hw, &dev->phy.work,
				msecs_to_jiffies(B43_RADAR_POLL_MS));
	if (b43_phy_ac_cal_reads_temp(dev)) {
		B43_AC_BLOCK(dev, "tempsense");
		b43_phy_ac_tempsense(dev);
	}
	b43_mac_enable(dev);
	B43_AC_BLOCK(dev, "post_switch_calibrations");
	b43_phy_ac_rev18_post_switch_calibrations(dev);
}

/*
 * As b43_phy_ac_pre_init_frontend(), without the per-core part:
 * b43_phy_ac_rev18_afe_stage() has done it. The registers written after the
 * power detector are not known, so they have the values of the capture. The
 * later calls of the power detector do not have them.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20]
 */
static void b43_phy_ac_rev18_pre_init_frontend(struct b43_wldev *dev)
{
	B43_AC_FN();
	b43_phy_ac_rev18_set_pdet(dev, false);

	b43_phy_write(dev, 0x0c10, 0x1041);
	b43_phy_write(dev, 0x0141, 0x0a00);
	b43_phy_write(dev, 0x0c11, 0x2fff);
	b43_phy_write(dev, 0x17d3, 0x0009);
	b43_phy_write(dev, 0x16d5, 0x0006);
	b43_phy_write(dev, 0x1c11, 0x2fff);
	b43_phy_write(dev, 0x015e, 0x3840);
	b43_phy_write(dev, 0x17dc, 0x0021);
	b43_phy_write(dev, 0x17d0, 0xffff);
	b43_phy_write(dev, 0x17d2, 0x001f);
	b43_phy_write(dev, 0x17d1, 0xffff);
	b43_phy_write(dev, 0x17d5, 0x0038);
	b43_phy_write(dev, 0x17d4, 0x0024);
	b43_phy_write(dev, 0x17dc, 0x0031);
	b43_phy_write(dev, 0x17d2, 0x0009);

	b43_phy_maskset(dev, 0x01b0, (u16)~0x8000, 0x8000);

	/* The stock driver reads PHY 0x0000 here, before the PMU regctl. */
	b43_phy_read_log(dev, 0x0000);
}

/*
 * The TX power index of each core, 0x14. After each write macOS forces the
 * clock and pulses bit 12 of 0x0070 with bit 15 clear and bit 14 set. Rev 1
 * writes the index alone. What the pulse does is not known.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20]
 */
static void b43_phy_ac_rev18_txpwr_index(struct b43_wldev *dev)
{
	B43_AC_FN();
	struct b43_phy_ac *ac = dev->phy.ac;
	unsigned int c;
	u16 saved;

	for_each_set_bit(c, &ac->coremask, ac->num_cores) {
		saved = b43_phy_read_log(dev, 0x0070);
		b43_phy_maskset(dev, 0x0644 + c * 0x200, (u16)~0x007f, 0x0014);
		b43_phy_force_clock(dev, true);
		b43_phy_maskset(dev, 0x0070, (u16)~0x8000, 0x0000);
		b43_phy_maskset(dev, 0x0070, (u16)~0x4000, 0x4000);
		b43_phy_maskset(dev, 0x0070, (u16)~0x1000, 0x1000);
		b43_phy_maskset(dev, 0x0070, (u16)~0x1000, 0x0000);
		b43_phy_write(dev, 0x0070, saved);
		b43_phy_force_clock(dev, false);
	}
}

/* As b43_phy_ac_rev18_pa2ga(), 0xffff where absent. */
static u16 b43_phy_ac_rev18_pdoffsetcck(struct b43_wldev *dev)
{
#ifdef CONFIG_B43_NEXT_KERNEL_BUS
	return 0xffff;
#else
	return dev->dev->bus_sprom->pdoffsetcck;
#endif
}

/*
 * The est_pwr table of one core on 2.4 GHz. SROM rev 12 has four words where
 * rev 11 has three, and the function differs from b43_ppr_est_pwr(): it rounds
 * down, stops at 0 and bends with the fourth word,
 *
 *	w0 / 64 + w1 * i / 2^14 - w3 * i / (2^13 * (128 - i))
 *
 * Worked out from the capture and the SROM of the same card. It gives all 128
 * entries on the three cores, of which one has w3 = 0. The third word is zero
 * on all three, so its part is not known.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20]
 */
static void b43_phy_ac_rev18_est_pwr_lut(struct b43_wldev *dev,
					 unsigned int core, unsigned int grp,
					 u16 *lut)
{
	const u16 *pa = b43_phy_ac_rev18_pa2ga(dev, core);
	s32 w0, w1, w3;
	s32 i;

	if (!pa || b43_current_band(dev->wl) != NL80211_BAND_2GHZ ||
	    !(pa[0] || pa[1])) {
		b43_phy_ac_est_pwr_lut(dev, core, grp, lut);
		return;
	}
	w0 = (s16)pa[0];
	w1 = (s16)pa[1];
	w3 = (s16)pa[3];

	for (i = 0; i < 128; i++) {
		s32 num = (256 * w0 + w1 * i) * (128 - i) - 2 * w3 * i;

		lut[i] = num > 0 ? min(num / (16384 * (128 - i)), 0x7f) : 0;
	}
}

/*
 * As b43_phy_ac_txpwrctrl_setup(), but 0x0071 gets 0x96 and not 0xc8, bit 10
 * of 0x0070 stays clear, and the index write is that of rev 18. All four sta
 * captures, 2.4 and 5 GHz, have these values. macOS also writes 0x0643 of each
 * core here, 0x39, 0x3f and 0x39. They differ by core and may belong to the
 * board, so the port leaves them out.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20]
 */
static void b43_phy_ac_rev18_txpwrctrl_setup(struct b43_wldev *dev, u16 freq)
{
	B43_AC_FN();
	struct b43_phy_ac *ac = dev->phy.ac;
	unsigned int grp = b43_phy_ac_pa5g_group(dev, freq);
	u32 ppr[24] = { 0 };
	unsigned int core;
	u16 cck = b43_phy_ac_rev18_pdoffsetcck(dev);

	ac->pa5g_grp = (u8)grp;

	B43_PHY_AC_REQUIRE(dev,
			   B43_PHY_AC_STATE_RX_WAITED |
			   B43_PHY_AC_STATE_RX_OFDM,
			   B43_PHY_AC_STATE_RX_CCK |
			   B43_PHY_AC_STATE_CLIP_ALL_DIS |
			   B43_PHY_AC_STATE_CCA_RESET |
			   B43_PHY_AC_STATE_MAC_EN);

	/*
	 * Table 0x21, see b43_phy_ac_txpwrctrl_program(). On 2.4 GHz macOS also
	 * fills entry 17, with 7, 8 and 7 for cores 0, 1 and 2. The pdoffsetcck
	 * word of the card, 0x1d07, has them as five bits per core. That layout
	 * was worked out from this one card, and whether the bits are signed is
	 * not known.
	 */
	if (b43_current_band(dev->wl) == NL80211_BAND_2GHZ && cck != 0xffff)
		for_each_set_bit(core, &ac->coremask, ac->num_cores)
			ppr[17] |= (u32)((cck >> (5 * core)) & 0x1f) <<
				   (8 * core);
	for_each_set_bit(core, &ac->coremask, ac->num_cores) {
		const struct ssbn_sprom *sp = dev->dev->bus_sprom;
		u32 o40, o80;

		if (b43_current_band(dev->wl) == NL80211_BAND_2GHZ) {
			if (sp->pdoffset2g40mvalid)
				break;
			ppr[5] |= (u32)(u8)sign_extend32(sp->pdoffset2g40ma[core],
							 3) << (8 * core);
			continue;
		}
		o40 = (sp->pdoffset40ma[core] >> (4 * grp)) & 0xf;
		o80 = (sp->pdoffset80ma[core] >> (4 * grp)) & 0xf;
		ppr[1] |= o40 << (8 * core);
		ppr[5] |= o40 << (8 * core);
		ppr[6] |= o40 << (8 * core);
		ppr[10] |= o80 << (8 * core);
	}

	b43_phy_maskset(dev, 0x0072, (u16)~0x0001, 0x0001);
	b43_phy_maskset(dev, 0x0070, (u16)~0x8000, 0x0000);
	b43_phy_maskset(dev, 0x0070, (u16)~0x0100, 0x0100);
	b43_phy_maskset(dev, 0x0072, (u16)~0x4000, 0x0000);
	b43_phy_maskset(dev, 0x0072, (u16)~0x4000, 0x4000);
	b43_phy_maskset(dev, 0x0070, (u16)~0x8000, 0x0000);

	b43_phy_ac_rev18_txpwr_index(dev);

	b43_phy_maskset(dev, 0x0071, (u16)~0x00ff, 0x0096);
	b43_phy_maskset(dev, 0x0071, (u16)~0x0700, 0x0400);
	b43_phy_maskset(dev, 0x0070, (u16)~0x0800, 0x0000);
	b43_phy_maskset(dev, 0x0070, (u16)~0x0400, 0x0000);

	b43_phy_ac_txpwr_target_write(dev);

	for_each_set_bit(core, &ac->coremask, ac->num_cores) {
		u16 lut[128];

		b43_phy_ac_rev18_est_pwr_lut(dev, core, grp, lut);
		b43_actab_write_bulk(dev, B43_ACTAB_ESTPWR(core), 0, 16, 128,
				     lut);
	}
	b43_actab_write_bulk(dev, 0x21, 0, 32, 24, ppr);
}

/* As b43_phy_ac_afe_gain_regs(), with the index write of rev 18. */
static void b43_phy_ac_rev18_afe_gain_regs(struct b43_wldev *dev,
					   bool gain_word)
{
	B43_AC_FN();
	struct b43_phy_ac *ac = dev->phy.ac;
	unsigned int c;

	b43_phy_maskset(dev, 0x0070, (u16)~0xe000, 0xe000);
	if (gain_word)
		b43_phy_ac_rev18_txpwr_index(dev);
	for_each_set_bit(c, &ac->coremask, ac->num_cores)
		b43_phy_maskset(dev, 0x0678 + c * 0x200, (u16)~0x0004, 0);
}

/*
 * As b43_phy_ac_op_adjust_txpower(), for the rev 18 functions it calls: the
 * shared one puts the est_pwr tables and 0x0070 back to what rev 1 has. The
 * port has 20 MHz only, so there is no pass for a 20 MHz cap in a wider
 * channel.
 */
void b43_phy_ac_rev18_op_adjust_txpower(struct b43_wldev *dev)
{
	B43_AC_FN();
	struct b43_phy_ac *ac = dev->phy.ac;
	u16 gate;

	b43_mac_suspend(dev);
	b43_cal_begin(dev, B43_CAL_TXPWR);

	b43_phy_ac_bss_cc_update(dev, B43_PHY_AC_CHAIN_TXPWR);
	b43_shm_write16(dev, B43_SHM_SHARED, B43_SHM_SH_BEACPWROFF_AC,
			b43_phy_ac_beacon_phyctl1(dev, B43_PHY_AC_CHAIN_TXPWR));
	b43_shm_write16(dev, B43_SHM_SHARED, 0x00d0, 0x0000);
	b43_phy_ac_chainmask_block(dev, B43_PHY_AC_CHAIN_TXPWR);
	b43_phy_ac_prb_rsp_rate_po(dev, B43_PHY_AC_CHAIN_TXPWR);

	gate = b43_phy_ac_rev18_gate_lock(dev);
	b43_phy_ac_rev18_txpwrctrl_setup(dev, ac->cal_freq);
	b43_phy_ac_rev18_gate_unlock(dev, gate);
	b43_phy_ac_rev18_afe_gain_regs(dev, !(ac->status_mask &
					      B43_PHY_AC_STATE_FIRST_BRINGUP));

	b43_phy_ac_pwr_report(dev);
	b43_mac_enable(dev);
	ac->txpwr_adjust_due = false;
}

/*
 * As b43_phy_ac_init_regs(), but a later bring-up has one pass and does not
 * cycle the table gate. macOS sets bit 9 of 0x040a and writes the TX power
 * index before the ADC values, on the first bring-up too.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20; 7198-7269]
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20 vfio-boot;
 *   18207-18283]
 */
static void b43_phy_ac_rev18_init_regs(struct b43_wldev *dev)
{
	B43_AC_FN();
	bool first = dev->phy.do_full_init;
	unsigned int i;

	b43_phy_write(dev, 0x1645, 0x025c);
	b43_phy_maskset(dev, 0x040a, (u16)~0x0200, 0x0200);
	b43_phy_ac_rev18_txpwr_index(dev);
	for (i = 0; i < ARRAY_SIZE(b43_phy_ac_adc_hi); i++)
		b43_phy_write(dev, b43_phy_ac_adc_hi[i], first ? 0x097a : 0x03bf);
	for (i = 0; i < ARRAY_SIZE(b43_phy_ac_adc_lo); i++)
		b43_phy_write(dev, b43_phy_ac_adc_lo[i], first ? 0x08fa : 0x0340);
}

/*
 * macOS reads the gain limit (0x44, 0x45) and gain (0x5e) tables of each core,
 * six cells at a time, before it writes 0x17dc and 0x17d4. The values it reads
 * are those that noise shaping wrote. How the two registers follow from them is
 * not known, so both have the values of the capture.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20]
 */
static void b43_phy_ac_rev18_rxgain_readback(struct b43_wldev *dev)
{
	static const struct {
		u8 id, off;
	} unlocked[] = {
		{ 0x5e, 0x08 }, { 0x5e, 0x48 }, { 0x44, 0x08 }, { 0x45, 0x08 },
		{ 0x5e, 0x11 }, { 0x5e, 0x51 }, { 0x44, 0x11 }, { 0x45, 0x11 },
		{ 0x5e, 0x08 }, { 0x44, 0x08 }, { 0x45, 0x08 },
		{ 0x5e, 0x11 }, { 0x44, 0x11 }, { 0x45, 0x11 },
	}, locked[] = {
		{ 0x44, 0x08 }, { 0x45, 0x08 }, { 0x5e, 0x11 }, { 0x5e, 0x51 },
		{ 0x44, 0x08 }, { 0x45, 0x08 }, { 0x44, 0x11 }, { 0x45, 0x11 },
		{ 0x5e, 0x08 }, { 0x5e, 0x48 }, { 0x44, 0x08 }, { 0x45, 0x08 },
		{ 0x5e, 0x11 }, { 0x5e, 0x51 }, { 0x44, 0x11 }, { 0x45, 0x11 },
	};
	unsigned int core, i;
	u16 gate;

	B43_AC_FN();
	for (core = 0; core < dev->phy.ac->num_cores; core++) {
		for (i = 0; i < ARRAY_SIZE(unlocked); i++) {
			/* The read takes the gate, and leaves it to its caller. */
			b43_actab_read_log(dev, unlocked[i].id + core * 0x20,
					   unlocked[i].off, 6);
			b43_phy_ac_tbl_write_gate(dev, false);
		}
	}

	gate = b43_phy_ac_rev18_gate_lock(dev);
	for (core = 0; core < dev->phy.ac->num_cores; core++) {
		for (i = 0; i < ARRAY_SIZE(locked); i++)
			b43_actab_read_log(dev, locked[i].id + core * 0x20,
					   locked[i].off, 6);
	}
	b43_phy_write(dev, 0x17dc, 0x0031);
	b43_phy_write(dev, 0x17d4, 0x0024);
	b43_phy_ac_rev18_gate_unlock(dev, gate);
}

/*
 * As b43_phy_ac_adc_reset(), but a gate that is locked already is not written,
 * and macOS locks and unlocks it once more after each core.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20]
 */
static void b43_phy_ac_rev18_adc_reset(struct b43_wldev *dev)
{
	B43_AC_FN();
	struct b43_phy_ac *ac = dev->phy.ac;
	unsigned int c, i;

	B43_PHY_AC_REQUIRE_HELD(dev, B43_PHY_AC_STATE_MAC_EN);

	for_each_set_bit(c, &ac->coremask, ac->num_cores) {
		struct b43_phy_ac_gaincurve gc;
		u16 gate = b43_phy_ac_rev18_gate_lock(dev);

		b43_phy_ac_read_gaincurve(dev, 0x40, &gc);
		for (i = 0; i < ARRAY_SIZE(gc.coeff); i++)
			b43_actab_write_bulk(dev, B43_ACTAB_RFSEQ,
					     0x0100 + c + 3 * i, 16, 1,
					     &gc.coeff[i]);
		b43_phy_ac_rev18_bbmult_write(dev, c, gc.bbmult);
		b43_phy_ac_rev18_gate_unlock(dev, gate);

		gate = b43_phy_ac_rev18_gate_lock(dev);
		b43_phy_ac_rev18_gate_unlock(dev, gate);
	}
}

/*
 * As b43_phy_ac_txpwrctrl_enable(), but the AFE stage, the power detector and
 * the gain read-back come between 0x0339 and the ADC config, and the ADC config
 * has one round. b43_phy_ac_rev18_channel_setup() left bit 0 of 0x05a0 clear,
 * and the power detector sets it.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20; from 323099]
 */
static void b43_phy_ac_rev18_txpwrctrl_enable(struct b43_wldev *dev)
{
	B43_AC_FN();
	u8 c, num_cores = dev->phy.ac->num_cores;
	unsigned int i;
	u16 stat;

	b43_phy_read_log(dev, 0x0070);
	b43_phy_maskset(dev, 0x0070, (u16)~0xe000, 0x0000);
	/* 0x7f80 in all four sta captures, 2.4 and 5 GHz; rev 1 has 0x7f18 */
	b43_phy_write(dev, 0x1641, 0x7f80);
	b43_phy_maskset(dev, 0x0070, (u16)~0xe000, 0xe000);

	/* As on rev 1, not on a first bring-up. */
	if (!(dev->phy.ac->status_mask & B43_PHY_AC_STATE_FIRST_BRINGUP))
		b43_phy_ac_rev18_txpwr_index(dev);
	for_each_set_bit(c, &dev->phy.ac->coremask, num_cores)
		b43_phy_maskset(dev, 0x0678 + c * 0x200, (u16)~0x0004, 0x0000);

	/* The PLL lock check, see b43_phy_ac_txpwrctrl_enable(). */
	if (read_poll_timeout_atomic(b43_radio_read, stat, stat & 0x0100,
				     10, 1000, true, dev, 0x090b))
		b43warn(dev->wl, "radio 2069: PLL lock timeout (0x90b=0x%04x)\n",
			stat);

	b43_phy_ac_rev18_reset_cca(dev);
	/* 0x3000 in all four sta captures; rev 1 does not write it here */
	b43_radio_maskset(dev, 0x065d, (u16)~0x3000, 0x3000);
	b43_phy_ac_rev18_rx_gate(dev, false);
	b43_phy_write(dev, 0x0339, 0x0fff);
	b43_phy_ac_radar_arm(dev, dev->radar_arm);

	b43_radio_2069_rev18_afe_lpf_stage(dev, 0x3800);
	b43_phy_ac_rev18_set_pdet(dev, false);
	b43_phy_ac_rev18_rxgain_readback(dev);

	for (i = 0; i < ARRAY_SIZE(b43_phy_ac_adc_hi); i++)
		b43_phy_write(dev, b43_phy_ac_adc_hi[i], 0x03ac);
	for (i = 0; i < ARRAY_SIZE(b43_phy_ac_adc_lo); i++)
		b43_phy_write(dev, b43_phy_ac_adc_lo[i], 0x032c);

	b43_phy_maskset(dev, 0x016e, (u16)~0x0002, 0x0002);
	b43_phy_maskset(dev, 0x016e, (u16)~0x0001, 0x0001);
	b43_phy_maskset(dev, 0x016e, (u16)~0x0010, 0x0010);
	b43_phy_write(dev, 0x016f, 0x07d0);
	b43_phy_write(dev, 0x0170, 0x07d0);

	/* The bracket of the idle-TSSI measurement, and only with it. */
	if (!b43_phy_ac_may_calibrate_tx(dev))
		return;

	b43_phy_ac_rev18_rx_gate(dev, true);
	b43_phy_write(dev, 0x0339, 0x0000);
	b43_phy_ac_rev18_reset_cca(dev);
}

/*
 * As b43_phy_ac_mode_init(), but 0x0410 is cleared after the 0x17xx page, with
 * 0x1749.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20]
 */
static void b43_phy_ac_rev18_mode_init(struct b43_wldev *dev)
{
	static const u16 clear[] = {
		0x173e, 0x1725, 0x1722, 0x1723, 0x1724, 0x1725, 0x1726, 0x1727,
		0x1750, 0x1749, 0x0410,
	};
	unsigned int i;

	B43_AC_FN();
	for (i = 0; i < ARRAY_SIZE(clear); i++)
		b43_phy_write(dev, clear[i], 0x0000);

	b43_phy_ac_enable_afe(dev, B43_PHY_AC_AFE_ON);

	b43_phy_write(dev, 0x173a, b43_phy_read_log(dev, 0x073a) | 0x0100);
	b43_phy_write(dev, 0x1725,
		      b43_phy_read_log(dev, B43_PHY_AC_AFE_C1) | 0x0400);
}

/* As b43_phy_ac_op_init(), for the rev 18 functions it calls. */
int b43_phy_ac_rev18_op_init(struct b43_wldev *dev)
{
	B43_AC_FN();
	dev->phy.ac->tuned = false;
	if (dev->dev->bus_type != B43_BUS_BCMA) {
		b43err(dev->wl, "AC-PHY is supported only on BCMA bus!\n");
		return -EOPNOTSUPP;
	}

	/* PLLCTL3 is set before this runs. It is only logged. */
	{
		u32 pllctl3 = bcmn_chipco_pll_read(&dev->dev->bdev->bus->drv_cc,
						   BCMN_CC_PMU_PLL_CTL3);
		b43dbg(dev->wl, "AC-PHY: PLLCTL3 = 0x%08x on op_init entry\n",
		       pllctl3);
	}

	B43_AC_BLOCK(dev, "probe_cores");
	b43_phy_ac_probe_cores(dev);

	/*
	 * Analog front end, run by the stock driver between the radio bring-up
	 * and op_init proper, before the PMU regctl strobe.
	 */
	B43_AC_BLOCK(dev, "pre_init_frontend");
	b43_phy_ac_rev18_pre_init_frontend(dev);

	/*
	 * PMU regctl field [24:20] and GPIO.CTL clear. The field is 1 on the
	 * 4352 and 2 on the 4360, and macOS leaves it at 0.
	 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
	 *   7164-7172]
	 */
	B43_AC_BLOCK(dev, "pmu_regctl_gpio");
	bcmn_chipco_regctl_maskset(&dev->dev->bdev->bus->drv_cc, 0,
				   ~0x01f00000, 0);

	bcmn_chipco_gpio_control(&dev->dev->bdev->bus->drv_cc, 0xffff, 0);

	B43_AC_BLOCK(dev, "mode_init");
	b43_phy_ac_rev18_mode_init(dev);

	/*
	 * macOS loads these tables once, at the first chip start of its driver.
	 * The later starts of the captures select table 0x0a first.
	 */
	if (dev->phy.do_full_init) {
		B43_AC_BLOCK(dev, "tables_init");
		b43_phy_ac_tables_init_rev18(dev);
	}

	B43_AC_BLOCK(dev, "init_regs");
	b43_phy_ac_rev18_init_regs(dev);

	if (dev->phy.do_full_init)
		dev->phy.ac->status_mask |= B43_PHY_AC_STATE_FIRST_BRINGUP;
	else
		dev->phy.ac->status_mask &= ~B43_PHY_AC_STATE_FIRST_BRINGUP;

	/*
	 * No trailing mac_suspend: the MAC is already disabled here, so it
	 * would only raise the refcount, and the suspend/enable pairs of
	 * op_switch_channel(), which b43_phy_init() calls next, would all
	 * become no-ops.
	 */
	return 0;
}

/*
 * As b43_phy_ac_switch_analog_once(), with 0x01ec after the radar threshold.
 */
static void b43_phy_ac_rev18_switch_analog_once(struct b43_wldev *dev, bool on,
						bool cold)
{
	B43_AC_FN();
	u16 saved_417, saved_416;

	/*
	 * Only the cold entry, the attach reset, emits anything, see
	 * b43_phy_ac_switch_analog_once().
	 */
	if (!cold)
		return;

	b43_phy_read_log(dev, B43_PHY_AC_AFE_C1_OVER);
	b43_phy_read_log(dev, 0x073a);
	b43_phy_read_log(dev, B43_PHY_AC_AFE_C1);
	b43_phy_read_log(dev, 0x0729);
	b43_phy_read_log(dev, 0x0721);
	b43_phy_read_log(dev, 0x0728);
	b43_phy_read_log(dev, 0x0720);
	b43_phy_read_log(dev, B43_PHY_AC_RFCTL_CMD);
	saved_417 = b43_phy_read_log(dev, 0x0417);
	saved_416 = b43_phy_read_log(dev, 0x0416);

	b43_phy_ac_afe_arm(dev, on ? B43_PHY_AC_AFE_OFF : B43_PHY_AC_AFE_ON,
			   saved_417, saved_416);

	b43_phy_ac_radar_thresh(dev);
	/*
	 * 0x0002 at all 35 sites of the four sta captures, on both bands
	 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20; 207]
	 */
	b43_phy_write(dev, 0x01ec, 0x0002);

	b43_phy_ac_mhf_bringup_clears(dev);

	b43_phy_ac_afe_arm(dev, B43_PHY_AC_AFE_OFF, saved_417, saved_416);
}

/* As b43_phy_ac_op_switch_analog(), for the rev 18 functions it calls. */
void b43_phy_ac_rev18_op_switch_analog(struct b43_wldev *dev, bool on)
{
	bool attach = on && !dev->phy.ac->attach_preamble_done;

	B43_AC_FN();
	b43_phy_ac_rev18_switch_analog_once(dev, on, attach);

	if (attach) {
		b43_phy_ac_attach_mac_preamble(dev);
		dev->phy.ac->attach_preamble_done = true;
	} else if (on && b43_phy_ac_cold_preamble_due(dev)) {
		b43_phy_ac_cold_mac_preamble(dev);
		dev->phy.ac->status_mask |= B43_PHY_AC_STATE_COLD_PREAMBLE;
	}
}

/*
 * As b43_radio_2069_init(), for radio_rev 7. macOS writes the same values as
 * the table of radio_rev 4 and sets two more bits on each core after the body.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20]
 */
static void b43_phy_ac_rev18_radio_init(struct b43_wldev *dev)
{
	B43_AC_FN();
	unsigned int core;
	u16 saved_728;

	saved_728 = b43_phy_read_log(dev, 0x0728);

	b43_phy_write(dev, 0x0415, 0x0000);
	b43_phy_write(dev, 0x040e, 0x0000);
	b43_phy_write(dev, 0x040c, 0x2000);
	b43_phy_maskset(dev, B43_PHY_AC_RFCTL_CMD, (u16)~0x03c7, 0x0000);
	b43_phy_write(dev, 0x0417, 0x0000);
	b43_phy_write(dev, 0x0416, 0x000d);

	b43_phy_write(dev, 0x0728, saved_728 & 0x7e7f);
	b43_phy_write(dev, 0x0720, b43_phy_read_log(dev, 0x0720) | 0x0180);
	b43_phy_maskset(dev, B43_PHY_AC_RFCTL_CMD, (u16)~0x03c7, 0x0000);

	b43_phy_maskset(dev, B43_PHY_AC_RFCTL_CMD, (u16)~0x03c7, 0x0001);
	fsleep(1032);
	b43_phy_maskset(dev, B43_PHY_AC_RFCTL_CMD, (u16)~0x03c7, 0x0000);

	r2069_upload_inittabs(dev);

	b43_radio_set(dev, 0x096b, 0x0800);
	b43_radio_set(dev, 0x096b, 0x4000);
	b43_radio_set(dev, 0x096c, 0x0800);
	b43_radio_set(dev, 0x096b, 0x8000);
	b43_radio_set(dev, 0x096b, 0x1000);
	b43_radio_set(dev, 0x096b, 0x0004);
	b43_radio_set(dev, 0x0407, 0x0002);
	b43_radio_set(dev, 0x055e, 0x0010);

	for (core = 0; core < dev->phy.ac->num_cores; core++) {
		u16 s = (u16)(core * 0x200);

		b43_radio_maskset(dev, 0x0126 + s, (u16)~0x0300, 0x0100);
		b43_radio_maskset(dev, 0x0127 + s, (u16)~0x0003, 0x0002);
		b43_radio_maskset(dev, 0x006f + s, (u16)~0x0004, 0x0000);
		b43_radio_maskset(dev, 0x006f + s, (u16)~0x0001, 0x0000);
		b43_radio_maskset(dev, 0x006f + s, (u16)~0x0002, 0x0000);
		b43_radio_maskset(dev, 0x0065 + s, (u16)~0x0001, 0x0000);
	}
	for (core = 0; core < dev->phy.ac->num_cores; core++) {
		u16 s = (u16)(core * 0x200);

		b43_radio_set(dev, 0x003c + s, 0x0002);
		b43_radio_set(dev, 0x016e + s, 0x0008);
	}

	b43_radio_mask(dev, 0x040c, (u16)~0x0010);
	b43_phy_maskset(dev, B43_PHY_AC_RFCTL_CMD, (u16)~0x03c7, 0x0006);
	fsleep(100);
	b43_radio_set(dev, 0x040c, 0x0010);
	b43_phy_write(dev, 0x0417, 0x000d);
	fsleep(100);
	b43_phy_maskset(dev, B43_PHY_AC_RFCTL_CMD, (u16)~0x03c7, 0x0002);
	b43_phy_write(dev, 0x0728, saved_728 | 0x0180);
	b43_phy_write(dev, 0x0417, 0x0004);
	b43_phy_write(dev, 0x0728, saved_728 & 0xfeff);
}

/*
 * As b43_phy_ac_op_software_rfkill(), with 0x3800 for the first AFE stage.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20; 7012-7013]
 */
void b43_phy_ac_rev18_op_software_rfkill(struct b43_wldev *dev, bool blocked)
{
	B43_AC_FN();
	if (dev->phy.radio_ver != 0x2069) {
		b43err(dev->wl,	"AC-PHY: radio unsupported: 0x%04x \n", dev->phy.radio_ver);
		return;
	}

	/*
	 * RF blocked is the PHY half of `wl down`: b43_phy_exit() calls this
	 * from b43_wireless_core_exit(), and the stock down phase is one
	 * contiguous burst ending with the AFE_OFF bank and the PMU release,
	 * all of b43_phy_ac_down(). switch_analog(false), which b43 calls after
	 * it, has nothing left to emit, matching the capture.
	 */
	if (blocked) {
		b43_phy_ac_down(dev);
		return;
	}

	/*
	 * The stock driver never powers the radio up with the PMU request
	 * raised: every radio power-down raises it and the next power-up
	 * starts by dropping it. A bring-up arrives here with the cold
	 * preamble's drop done; a channel change on a running interface
	 * (b43_phy_recycle()) arrives straight from b43_phy_ac_down().
	 */
	if (dev->phy.ac->status_mask & B43_PHY_AC_STATE_PMU_REQ)
		b43_phy_ac_pmu_req(dev, false);

	/*
	 * The chanspec heads the radio bring-up: right before the radio
	 * prologue on the cold attach, right before the radio init on a
	 * warm cycle.
	 */
	b43_phy_ac_write_chanspec(dev);

	/*
	 * b43_phy_init() calls this with blocked=false before ops->init, so the
	 * core inventory is probed here as well.
	 */
	b43_phy_ac_probe_cores(dev);

	if (dev->phy.ac->num_cores == 0 || dev->phy.ac->coremask == 0) {
		b43err(dev->wl,	"AC-PHY: not initialized correctly\n");
		return;
	}

	b43_phy_ac_rev18_radio_init(dev);
	b43_radio_2069_pwron(dev);
	b43_radio_2069_rccal(dev);

	/*
	 * Per-core AFE / radio-LPF stage, right after RC-cal, after the 0x08ea
	 * RCCAL_EN cleanup and before the op_init analog reset.
	 */
	b43_radio_2069_rev18_afe_lpf_stage(dev, 0x3800);
}

/* As b43_phy_ac_wd_peek(), but macOS never writes 0x0554 and 0x0555. */
static bool b43_phy_ac_rev18_wd_peek(struct b43_wldev *dev)
{
	if (!b43_mac_try_suspend(dev))
		return false;
	b43_phy_ac_probe_peek(dev);
	b43_mac_enable(dev);
	return true;
}

/* As b43_phy_ac_wd_sample_phase_opt(), for b43_phy_ac_rev18_wd_peek(). */
static bool b43_phy_ac_rev18_wd_sample_phase_opt(struct b43_wldev *dev, bool peek)
{
	struct b43_phy_ac *ac = dev->phy.ac;
	B43_AC_FN();

	if (peek && !b43_phy_ac_rev18_wd_peek(dev))
		return false;

	/*
	 * The window clear arms the next sample (in brcmsmac the four
	 * M_PWRIND_MAP are cleared and MCMD_BG_NOISE issued together), so it
	 * is not done over a sample in flight, as brcmsmac's
	 * sampling_in_progress does.
	 */
	if (!ac->noise_pending) {
		b43_phy_ac_wd_stats_clear(dev);
		b43_phy_ac_noise_sample_request(dev);
	}
	return b43_phy_ac_wd_mode_next(dev);
}

/* As b43_phy_ac_watchdog(), for the rev 18 functions it calls. */
void b43_phy_ac_rev18_watchdog(struct b43_wldev *dev)
{
	struct b43_phy_ac *ac = dev->phy.ac;
	unsigned int k = ac->wd_switch_turns;
	bool half_turn = false;

	B43_AC_FN();

	if (k == 0 && ac->wd_entry_turn) {
		/*
		 * The entry turn has the full shape: the four scattered cells,
		 * the peek with the tone, the mode change, then the whole
		 * sweep; the sample armed at the end of the bring-up has not
		 * arrived and the window has counted. See b43_phy_ac_wd_peek().
		 */
		b43_phy_ac_wd_head_words(dev, true);
		if (!b43_phy_ac_rev18_wd_peek(dev))
			return;
		/*
		 * The entry turn did the tone peek that turn 1 does in steady
		 * state: the next turn is 2.
		 */
		ac->wd_switch_turns = 1;
		/*
		 * After the entry turn there are three turns without a peek,
		 * not two: the stock driver resumes peeking one turn later.
		 * Extending the k rule to k == 4 would also hit cycles without
		 * an entry turn.
		 */
		ac->peek_skip_one = true;
		/*
		 * This is half of a stock callback: the mode change and the
		 * body come together with the next event, so the turn counter
		 * does not advance, or it would run one turn ahead of the stock
		 * driver's.
		 */
		half_turn = true;
	} else if (k == 0) {
		b43_phy_ac_wd_stats_poll(dev);
	} else {
		bool peek = k != 2 && k != 3;

		if (peek && ac->peek_skip_one) {
			peek = false;
			ac->peek_skip_one = false;
		}
		if (!b43_phy_ac_rev18_wd_sample_phase_opt(dev, peek))
			return;

		/*
		 * On the 43 cold segments the stock driver emits it at turns
		 * 29, 59, 89 and 119 of the phase, and never on the 22 with
		 * fewer than 30 turns. On the 44 up segments the period is the
		 * same and the phase is not, since the counter survives channel
		 * changes.
		 */
		if (ac->wd_turns % 30 == 29)
			b43_phy_ac_wd_region_dump(dev);

		if (!b43_phy_ac_wd_body(dev,
					ac->wd_turns % b43_phy_ac_temps_period(dev) ==
					b43_phy_ac_temps_period(dev) - 1u,
					false))
			return;
	}

	if (!half_turn)
		ac->wd_turns++;
	if (ac->wd_switch_turns < 0xffff)
		ac->wd_switch_turns++;
}

/* As b43_phy_ac_op_pwork_1sec(), for the rev 18 functions it calls. */
void b43_phy_ac_rev18_op_pwork_1sec(struct b43_wldev *dev)
{
	u16 sm = dev->phy.ac->status_mask;
	static const u16 want = B43_PHY_AC_STATE_RX_WAITED |
				B43_PHY_AC_STATE_RX_OFDM;
	static const u16 forbid = B43_PHY_AC_STATE_RX_CCK |
				  B43_PHY_AC_STATE_CLIP_ALL_DIS |
				  B43_PHY_AC_STATE_CCA_RESET;

	/*
	 * The first round of the periodic work runs with zero delay from
	 * b43_periodic_tasks_setup(), before switch_channel() has released the
	 * PHY. The stock driver runs the tick only in its run window, and
	 * outside that state the skip must be silent: reaching the tempsense's
	 * REQUIRE would set FAULTED, which is sticky and disables every gated
	 * function. MAC_EN is not forbidden: the watchdog suspends the MAC
	 * itself.
	 */
	if (sm & B43_PHY_AC_STATE_FAULTED)
		return;
	if ((sm & want) != want || (sm & forbid))
		return;

	B43_AC_BLOCK(dev, "watchdog");
	b43_phy_ac_rev18_watchdog(dev);
}

/* As b43_phy_ac_crs_block_e(), for the rev 18 functions it calls. */
static void b43_phy_ac_rev18_crs_block_e(struct b43_wldev *dev)
{
	b43_mac_suspend(dev);

	b43_phy_ac_rev18_crs_write(dev, b43_phy_ac_crs_index(dev, 0), true, true);

	/*
	 * The MAC goes back up and stays up: what follows (the tick's
	 * statistics poll, or CAC turns) runs with the MAC active, each user
	 * suspending it itself. cold01 has a single enable here.
	 */
	b43_mac_enable(dev);
}

/* As b43_phy_ac_noise_sample_done(), for the rev 18 functions it calls. */
void b43_phy_ac_rev18_noise_sample_done(struct b43_wldev *dev)
{
	struct b43_phy_ac *ac = dev->phy.ac;

	B43_AC_FN();
	b43_phy_ac_wd_stats_tail(dev);

	if (ac->crs_update_pending || b43_phy_ac_crs_moved(dev)) {
		ac->crs_update_pending = false;
		b43_phy_ac_rev18_crs_block_e(dev);
	}

	ac->noise_pending = false;
}

/*
 * As b43_actab_nshp_2g, whose first entry of each row differs. Rev 18 does not
 * write the noise variance.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20]
 */
static const struct b43_actab_nshp b43_phy_ac_rev18_nshp_2g = {
	.a8		= { 0x00ff, 0x00ff, 0x0006, 0x000c, 0x0012, 0x0019 },
	.b8		= { 0x0001, 0x0001, 0x0002, 0x0003, 0x0004, 0x0005 },
	.a10		= { 0x00f8, 0x00f8, 0x00fc, 0x00ff, 0x0002, 0x0002, 0x0002 },
	.b10		= { 0x0001, 0x0001, 0x0002, 0x0003, 0x0004, 0x0004, 0x0004 },
};

/*
 * As b43_phy_ac_rxgain_init(), without the access to 0x073e, and with 0x173b
 * and 0x1726 between the last two table writes.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20]
 */
static void b43_phy_ac_rev18_rxgain_init(struct b43_wldev *dev,
					 unsigned int core)
{
	static const u16 fill_07[10] = { 7, 7, 7, 7, 7, 7, 7, 7, 7, 7 };
	static const u16 fill_03[10] = { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 };
	static const u16 fill_02[10] = { 2, 2, 2, 2, 2, 2, 2, 2, 2, 2 };
	bool band_2g = b43_current_band(dev->wl) == NL80211_BAND_2GHZ;
	const struct ssbn_sprom_rxgains *rxgains = b43_phy_ac_rxgains(dev, core);
	u16 ps = core * 0x0200;
	u16 ta = 0x0044 + core * 0x0020;
	u16 tb = 0x0045 + core * 0x0020;
	u16 gainctx = ((rxgains->triso[core] + 4) << 1) + 2;
	u16 hdr_val = (rxgains->elnagain[core] + 3) << 1;
	u16 hdr_arr[2] = { hdr_val, hdr_val };

	b43_phy_maskset(dev, 0x06f9 + ps, (u16)~0x7f00,
			(gainctx << 8) & 0x7f00);
	b43_phy_maskset(dev, 0x06f9 + ps, (u16)~0x007f, 0x0002);

	b43_actab_write_bulk(dev, ta, 0x0000, 16, 2, hdr_arr);
	b43_actab_write_bulk(dev, ta, 0x0020, 16, ARRAY_SIZE(fill_07),
			     band_2g ? fill_03 : fill_07);
	b43_phy_write(dev, 0x173b, band_2g ? 0x0018 : 0x002c);
	b43_phy_write(dev, 0x1726, 0x000c);
	b43_actab_write_bulk(dev, tb, 0x0020, 16, ARRAY_SIZE(fill_02), fill_02);
}

/*
 * As b43_phy_ac_post_noise_shaping_rx_regprog(). Radio 0x002c takes the
 * nibble that rev 1 gives radio 0x0033, and on 2.4 GHz at 20 MHz it is 0xa0.
 * The second gain setting has one step of biq0 (3 dB) less than on rev 1.
 * The other widths and 5 GHz have no capture, so they run the rev 1 code.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20]
 */
static void b43_phy_ac_rev18_rx_regprog(struct b43_wldev *dev)
{
	unsigned int core;

	if (b43_current_band(dev->wl) != NL80211_BAND_2GHZ ||
	    dev->phy.ac->cal_width != NL80211_CHAN_WIDTH_20) {
		b43_phy_ac_post_noise_shaping_rx_regprog(dev);
		return;
	}

	for (core = 0; core < dev->phy.ac->num_cores; core++) {
		struct b43_phy_ac_agc_regs r;
		u16 stride = core * 0x200;

		b43_phy_ac_agc_regs_get(dev, core, &r);
		if (r.w[3] & 0x00f0)
			r.w[3] -= 0x0010;
		b43_phy_ac_agc_regs_write(dev, core, &r);
		b43_radio_maskset(dev, 0x0045 + stride, (u16)~0x0340, 0x0040);
		b43_phy_read_log(dev, 0x06dc + stride);
		b43_phy_maskset(dev, 0x06ee + stride, (u16)~0x000c,
				b43_phy_ac_agc_ee(dev, core) & 0x000c);
		b43_radio_maskset(dev, 0x002c + stride, (u16)~0x00f0, 0x00a0);
	}
}

/*
 * The gain tables of each core at @off, then their gain limits, twice. The table
 * numbers and the offsets are those of b43_phy_ac_op_switch_channel().
 */
static void b43_phy_ac_rev18_nshp_write(struct b43_wldev *dev, u16 off,
					size_t len, const u16 *a, const u16 *b,
					const u16 *limit)
{
	unsigned int core, copy;

	for (core = 0; core < dev->phy.ac->num_cores; core++) {
		b43_actab_write_bulk(dev, 0x44 + core * 0x20, off, 16, len, a);
		b43_actab_write_bulk(dev, 0x45 + core * 0x20, off, 16, len, b);
	}
	for (copy = 0; copy < 2; copy++)
		for (core = 0; core < dev->phy.ac->num_cores; core++)
			b43_actab_write_bulk(dev, 0x5e + core * 0x20,
					     off + copy * 0x40, 16, len, limit);
}

/*
 * As b43_phy_ac_op_switch_channel(), for 2.4 GHz at 20 MHz, which the BCM43602
 * has captures of. macOS never selects table 0x11, although the SROM carries
 * rpcal, so b43_phy_ac_chan_tables() is not called.
 * [capture-ref: bcm43602-rev1/macbook-pro-2015, all four captures]
 */
int b43_phy_ac_rev18_op_switch_channel(struct b43_wldev *dev, unsigned int new_channel)
{
	B43_AC_FN();
	struct ieee80211_channel *channel = dev->wl->hw->conf.chandef.chan;
	const struct cfg80211_chan_def *chandef = &dev->wl->hw->conf.chandef;
	enum nl80211_chan_width width = b43_phy_ac_width(chandef);
	const struct b43_phy_ac_channeltab_e_radio2069 *e2069;
	struct b43_phy_ac_channeltab_e_radio2069 row;
	struct b43_phy *phy = &dev->phy;
	u16 off, gate;
	bool stale;

	/*
	 * b43 keeps the MAC active between channel switches, and this runs with
	 * it suspended. Suspend only if not already suspended: on bring-up the
	 * MAC arrives disabled from the core init, and a nested suspend would
	 * raise the refcount without writing, turning the calibration's
	 * enable/suspend pairs into no-ops. The enable is the caller's.
	 *
	 * MAC_EN in status_mask is maintained by b43_mac_suspend() and
	 * b43_mac_enable(); setting it here would desynchronise it from the
	 * refcount.
	 */
	if (!dev->mac_suspended)
		b43_mac_suspend(dev);

	b43info(dev->wl, "phy-ac: set_channel ch%u (%u MHz) start\n",
	       channel->hw_value, channel->center_freq);

	if (phy->radio_ver != 0x2069 || phy->radio_rev != 7)
		return -ESRCH;

	e2069 = b43_phy_ac_get_channeltab_e_r2069(dev, channel->center_freq);
	if (!e2069)
		return -ESRCH;

	/* The BCM43602 captures at 2.4 GHz are 20 MHz only. */
	if (channel->band != NL80211_BAND_2GHZ ||
	    width != NL80211_CHAN_WIDTH_20) {
		b43warn(dev->wl,
			"AC-PHY rev 18: chip 0x%04x not validated at %u MHz, width %u\n",
			dev->dev->chip_id, channel->center_freq,
			(unsigned int)width);
		return -EOPNOTSUPP;
	}

	if (dev->phy.ac->tuned &&
	    dev->phy.ac->cal_channel == channel->hw_value &&
	    dev->phy.ac->cal_width == width &&
	    dev->phy.ac->cac_pending == dev->cac_pending &&
	    dev->phy.ac->radar_armed == dev->radar_arm)
		return 0;

	/*
	 * A previous switch released the forced HT clock at its end; hold it
	 * again while the PHY is reprogrammed. After a core reset it is held
	 * already and tuned is clear.
	 */
	if (dev->phy.ac->tuned)
		bcmn_core_set_clockmode(dev->dev->bdev, BCMN_CLKMODE_FAST);

	/*
	 * The chanspec heads a channel switch, right before its first PHY op.
	 * On the first switch after the RF bring-up it is already there, and
	 * the stock driver writes it once.
	 */
	if (dev->phy.ac->chanspec != b43_phy_ac_chanspec(chandef))
		b43_phy_ac_write_chanspec(dev);

	dev->phy.ac->cac_pending = dev->cac_pending;
	dev->phy.ac->tuned = false;
	dev->phy.ac->cal_channel = channel->hw_value;
	dev->phy.ac->cal_width = width;
	dev->phy.ac->cal_freq = channel->center_freq;
	B43_AC_BLOCK(dev, "channel_state");
	b43_phy_ac_crs_note_channel(dev);
	b43_phy_ac_txpwr_recalc(dev);

	/*
	 * The MAC is suspended here and no precondition is put on the
	 * classifier or clip detect: after attach they are clear, on a channel
	 * change they hold the previous channel's state; both are set further
	 * down.
	 */
	B43_PHY_AC_REQUIRE_RET(dev,
			       0,
			       B43_PHY_AC_STATE_MAC_EN | B43_PHY_AC_STATE_CCA_RESET,
			       -EINVAL);

	/*
	 * Drop the PMU request before reconfiguring the channel, only if
	 * raised: on the attach path the preamble has already dropped it.
	 */
	if (dev->phy.ac->status_mask & B43_PHY_AC_STATE_PMU_REQ)
		b43_phy_ac_pmu_req(dev, false);

	B43_AC_BLOCK(dev, "switch_prep");
	b43_phy_ac_rev18_channel_switch_prep(dev);

	B43_AC_BLOCK(dev, "radio_channel_setup");
	/*
	 * The captures of channels 1 to 13 write radio 0x065e with 0x0ff0 set
	 * on top of the row value. The BCM4360 captures write the row value.
	 */
	row = *e2069;
	row.radio_raw[R2069_CHANTAB_065E] |= 0x0ff0;
	b43_radio_2069_channel_setup(dev, &row);
	B43_AC_BLOCK(dev, "phy_channel_setup");
	b43_phy_ac_rev18_channel_setup(dev, e2069, channel);

	B43_AC_BLOCK(dev, "noise_shaping");
	/*
	 * Rev 1 has one gain limit table, 0x0b, and writes the noise variance,
	 * table 0x15. Neither is in the capture here.
	 */
	{
		const struct b43_actab_nshp *t =
			b43_current_band(dev->wl) == NL80211_BAND_2GHZ ?
			&b43_phy_ac_rev18_nshp_2g : &b43_actab_nshp_5g;
		u16 saved, inner, r016c;
		unsigned int core;

		saved = b43_phy_ac_rev18_gate_lock(dev);

		r016c = b43_phy_read(dev, 0x016c);
		b43_phy_maskset(dev, 0x016c, (u16)~0x0040, 0x0040);

		inner = b43_phy_ac_rev18_gate_lock(dev);
		b43_phy_ac_rev18_nshp_write(dev, 0x0008, ARRAY_SIZE(t->a8),
					    t->a8, t->b8, b43_actab_glim_a);
		b43_phy_ac_rev18_gate_unlock(dev, inner);

		inner = b43_phy_ac_rev18_gate_lock(dev);
		b43_phy_ac_rev18_nshp_write(dev, 0x0010, ARRAY_SIZE(t->a10),
					    t->a10, t->b10, b43_actab_glim_b);
		b43_phy_ac_rev18_gate_unlock(dev, inner);

		for (core = 0; core < dev->phy.ac->num_cores; core++) {
			u16 ta = (u16)(0x44 + core * 0x20);
			u16 tb = (u16)(0x45 + core * 0x20);

			b43_phy_ac_rev18_rxgain_init(dev, core);

			b43_actab_read_log(dev, tb, 0x0000, 1);
			b43_actab_read_log(dev, tb, 0x0020, 10);
			b43_actab_read_log(dev, ta, 0x0060, 8);
			b43_actab_read_log(dev, ta, 0x0070, 8);
			b43_actab_read_log(dev, tb, 0x0060, 8);
			b43_actab_read_log(dev, tb, 0x0070, 8);
		}

		/* wl writes back the value read, pmap #90 */
		b43_phy_write(dev, 0x016c, r016c);
		b43_phy_ac_rev18_gate_unlock(dev, saved);
	}

	B43_AC_BLOCK(dev, "rx_regprog");
	b43_phy_ac_rev18_rx_regprog(dev);

	/*
	 * What the six writes mean is not known.
	 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
	 *   322743-322752]
	 */
	B43_AC_BLOCK(dev, "crs_thresholds");
	b43_phy_read_log(dev, 0x06dc);
	b43_phy_read_log(dev, 0x06dd);
	b43_phy_write(dev, 0x0304, 0x4e51);
	b43_phy_write(dev, 0x0307, 0x4e51);
	b43_phy_write(dev, 0x030a, 0x4e51);
	b43_phy_write(dev, 0x030d, 0x4e51);
	b43_phy_write(dev, 0x0299, 0x4477);
	b43_phy_write(dev, 0x03c1, 0x0010);

	B43_AC_BLOCK(dev, "reset_cca");
	b43_phy_ac_rev18_reset_cca(dev);
	udelay(1);

	B43_AC_BLOCK(dev, "afecal");
	b43_radio_2069_afecal(dev);

	B43_AC_BLOCK(dev, "adc_reset_txpwrctrl");
	b43_phy_ac_rev18_adc_reset(dev);
	b43_phy_ac_rev18_txpwrctrl_enable(dev);

	/*
	 * The preconditions are per call: iterations 2 and 3 run with different
	 * MAC states.
	 */
	B43_AC_BLOCK(dev, "idle_tssi");
	if (b43_phy_ac_may_calibrate_tx(dev)) {
		B43_PHY_AC_REQUIRE_RET(dev, B43_PHY_AC_STATE_HELD,
				       B43_PHY_AC_STATE_HELD_FORBID |
				       B43_PHY_AC_STATE_MAC_EN, -EINVAL);
		b43_phy_ac_rev18_idle_tssi_meas(dev);

		/*
		 * Settle before txpwrctrl reads the idle-TSSI result. The trace
		 * gap is about 35 ms, read as the stock driver's scheduling
		 * since idle_tssi_meas() polls its own busy bit. If the base
		 * index comes out wrong on hardware, mdelay(35) is the first
		 * thing to try.
		 */
		udelay(35);

		/*
		 * The close of the bracket txpwrctrl_enable() opened: 0x0339
		 * back to 0x0fff, with the measurement for the same reason as
		 * the arm (cold05: two accesses, both from the channel setup).
		 */
		b43_phy_write(dev, 0x0339, 0x0fff);

		/*
		 * macOS reads the temperature here, before the TX power control
		 * setup. The rev 1 captures have no reading at this place.
		 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20]
		 */
		B43_AC_BLOCK(dev, "tempsense");
		b43_phy_ac_tempsense(dev);
	}

	B43_AC_BLOCK(dev, "shm_readback");
	b43_phy_ac_shm_readback_block(dev);
	/*
	 * What the radio attenuation cell is for on an AC-PHY is not known.
	 * [capture-ref: bcm43602-rev1/macbook-pro-2015 vfio-sta-2g6-20;
	 *   326533-326535]
	 */
	b43_shm_write16(dev, B43_SHM_SHARED, B43_SHM_SH_SPUWKUP, 512);
	b43_mhf_maskset(dev, 4, (u16)~0x0008, 0x0008);
	b43_shm_write16(dev, B43_SHM_SHARED, B43_SHM_SH_RFATT, 0x0480);
	/* b43_phy_ac_basic_rate_map() takes its pointers from this scan. */
	b43_rate_dirmap_read(dev);
	b43_shm_read16(dev, B43_SHM_SHARED, B43_SHM_SH_KTP);
	/*
	 * 0x0056 is the key table pointer. The stock driver clears the key
	 * table here. In b43 b43_security_init() does it at core init.
	 */
	B43_AC_CORE_SITE(dev, KEYS_CLEAR);
	B43_AC_BLOCK(dev, "shm_mac_config");
	b43_mhf_maskset(dev, 0, (u16)~0x4000, 0);
	b43_phy_ac_shm_mac_config_block(dev);
	b43_phy_ac_wd_stats_poll_opt(dev, false, 1);
	/*
	 * The values of rev 1. macOS writes 0x0188 to 0x018f as one block, and
	 * the capture does not have its values.
	 */
	b43_shm_write16(dev, B43_SHM_SHARED, 0x018a, 0xffce);
	b43_shm_write16(dev, B43_SHM_SHARED, 0x018c, 0xffba);
	B43_AC_CORE_SITE(dev, MACFILTER_FIRST);
	b43_phy_ac_wd_stats_poll_opt(dev, true, 0);
	b43_phy_ac_chainmask_block(dev, B43_PHY_AC_CHAIN_SETUP);
	b43_phy_ac_prb_rsp_rate_po(dev, B43_PHY_AC_CHAIN_SETUP);
	gate = b43_phy_ac_rev18_gate_lock(dev);

	B43_AC_BLOCK(dev, "txpwrctrl_setup");
	b43_phy_ac_rev18_txpwrctrl_setup(dev, channel->center_freq);

	b43_phy_ac_rev18_gate_unlock(dev, gate);
	/*
	 * The gain word is absent on a first bring-up, here and in adc_reset().
	 * cal_restore() has it wherever block D ran.
	 */
	B43_AC_BLOCK(dev, "afe_gain");
	b43_phy_ac_rev18_afe_gain_regs(dev, !(dev->phy.ac->status_mask &
					     B43_PHY_AC_STATE_FIRST_BRINGUP));
	b43_mhf_maskset(dev, 3, (u16)~0x0040, 0x0040);
	b43_ofdm_pctl1_update(dev);
	/*
	 * No timeout for the firmware's probe response, what b43_chip_init()
	 * writes. It overrides the 1 that b43_wireless_core_init() writes
	 * before the PHY comes up; the offload stays off through HOSTF2 bit 0,
	 * below.
	 */
	B43_AC_BLOCK(dev, "shm_tail");
	b43_shm_write16(dev, B43_SHM_SHARED, B43_SHM_SH_PRMAXTIME, 0x0000);
	/*
	 * Only the first of the map's two passes carries these. The values are
	 * those of rev 1.
	 */
	b43_shm_write16(dev, B43_SHM_SHARED, B43_SHM_SH_MBURST_TXOP, 0x2710);
	b43_shm_write16(dev, B43_SHM_SHARED, B43_SHM_SH_MIMO_MAXSYM, 0xffff);
	b43_shm_write16(dev, B43_SHM_SHARED, B43_SHM_SH_WATCHDOG_8TU, 0x000a);
	b43_phy_ac_chainmask_block(dev, B43_PHY_AC_CHAIN_SETUP);
	b43_phy_ac_basic_rate_map(dev);
	B43_AC_BLOCK(dev, "mac_toggles");
	B43_AC_CORE_SITE(dev, OPMODE_FILTERS);
	b43_mac_enable(dev);
	/*
	 * The four PWRIND_BLKS cells preceding the 0x0308 that crs_note_noise()
	 * samples, read right after the MAC is re-enabled; nothing consumes
	 * them.
	 */
	for (off = 0x0300; off <= 0x0306; off += 2)
		b43_shm_read16(dev, B43_SHM_SHARED, off);
	b43_phy_ac_wd_stats_poll_opt(dev, true, 0);
	/*
	 * Bit 15 of HOSTF5 hands the probe requests to the microcode. b43
	 * leaves the probe responses to hostapd and keeps the bit clear, see
	 * b43_phy_ac_op_switch_channel().
	 */
	if (dev->phy.ac->status_mask & B43_PHY_AC_STATE_FIRST_BRINGUP)
		b43_mhf_write(dev, 4);
	/*
	 * Bit 0 of HOSTF2 keeps the microcode from answering a probe request
	 * itself. The ucode load clears the cell, and where the shadow has the
	 * bit already the maskset writes nothing, so a first bring-up writes
	 * the word out.
	 */
	stale = (dev->phy.ac->status_mask & B43_PHY_AC_STATE_FIRST_BRINGUP) &&
		(dev->mhfs[1] & 0x0001);
	b43_mhf_maskset(dev, 1, (u16)~0x0001, 0x0001);
	if (stale)
		b43_mhf_write(dev, 1);
	b43_mac_suspend(dev);
	/* The value of rev 1. */
	b43_shm_write16(dev, B43_SHM_SHARED, B43_SHM_SH_AGING_THRSH, 0x0320);
	b43_mhf_maskset(dev, 3, (u16)~0x0020, 0x0020);
	b43_mac_enable(dev);
	/*
	 * Here the stock driver stops forcing the HT clock, which it holds
	 * since the core reset, and writes the IFSCTL1 copy and IHR 0x06c6 with
	 * the same value.
	 */
	bcmn_core_set_clockmode(dev->dev->bdev, BCMN_CLKMODE_DYNAMIC);
	b43_shm_write16(dev, B43_SHM_SHARED, B43_SHM_SH_IFSCTL1, 0x0f0f);
	b43_write16(dev, 0x06c6, 0x0f0f);
	b43_phy_maskset(dev, 0x0042, (u16)~0x8000, 0x8000);
	b43_mhf_maskset(dev, 1, (u16)~0x0020, 0x0020);
	b43_mac_suspend(dev);
	b43_phy_ac_wd_stats_poll_opt(dev, true, 0);
	B43_AC_CORE_SITE(dev, MACFILTER);
	b43_phy_ac_basic_rate_map(dev);

	/*
	 * The mac_enable and the post-channel calibrations the stock driver
	 * emits next are the caller's: the calibrations need the MAC active,
	 * and leaving the enable out keeps the window in which the core writes
	 * the BSS configuration with the MAC suspended.
	 */
	B43_AC_BLOCK(dev, "done");
	dev->phy.ac->txpwr_adjust_due = true;
	dev->phy.ac->tuned = true;
	return 0;
}
