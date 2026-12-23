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

/*
 * The board values come from SROM rev 12, and the FEM control table is that of
 * femctrl 2, sub-type 4, the MacBook Pro 2015. No capture shows the table of
 * another front end, so other boards do not start.
 */
int b43_phy_ac_rev18_op_allocate(struct b43_wldev *dev)
{
	const struct ssbn_sprom *sprom = dev->dev->bus_sprom;
	u8 sub = sprom->boardflags3 & B43_BFL3_FEMCTRL_SUB;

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
	return b43_phy_ac_op_allocate(dev);
}

/* The state of phy_ac.c, with the 2.4 GHz TX gain table of this revision. */
void b43_phy_ac_rev18_op_prepare_structs(struct b43_wldev *dev)
{
	b43_phy_ac_op_prepare_structs(dev);
	dev->phy.ac->txgain_2g = b43_actab_txgain_2g_rev18;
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
