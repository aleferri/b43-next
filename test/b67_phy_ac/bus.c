// SPDX-License-Identifier: GPL-2.0
/*
 * The fake bus under b67's AC-PHY: the 802.11 core's register accesses go to
 * the user side (user.c), which logs them as the firmware tracer does and
 * answers the reads. Compiled with the kernel's flags, as the driver is.
 */
#include <bcma-next/bcmn.h>
#include <linux/slab.h>

#include "b67.h"
#include "main.h"
#include "harness.h"

static u8 h_read8(struct bcmn_device *core, u16 offset)
{
	return h_read(offset, 1);
}

static u16 h_read16(struct bcmn_device *core, u16 offset)
{
	return h_read(offset, 2);
}

static u32 h_read32(struct bcmn_device *core, u16 offset)
{
	return h_read(offset, 4);
}

static void h_write8(struct bcmn_device *core, u16 offset, u8 value)
{
	h_write(offset, 1, value);
}

static void h_write16(struct bcmn_device *core, u16 offset, u16 value)
{
	h_write(offset, 2, value);
}

static void h_write32(struct bcmn_device *core, u16 offset, u32 value)
{
	h_write(offset, 4, value);
}

static u32 h_aread32(struct bcmn_device *core, u16 offset)
{
	return 0;
}

static void h_awrite32(struct bcmn_device *core, u16 offset, u32 value)
{
}

static const struct bcmn_host_ops h_ops = {
	.read8 = h_read8,
	.read16 = h_read16,
	.read32 = h_read32,
	.write8 = h_write8,
	.write16 = h_write16,
	.write32 = h_write32,
	.aread32 = h_aread32,
	.awrite32 = h_awrite32,
};

static struct bcmn_bus h_bus;
static struct bcmn_device h_core;
static struct b67_wl *h_wl;

void h_setup(void)
{
	h_bus.ops = &h_ops;
	h_bus.chipinfo.id = 0xaa90;
	h_bus.chipinfo.rev = 4;
	h_core.bus = &h_bus;
	h_core.id.rev = 65;
	h_wl = h_zalloc(sizeof(*h_wl));
	h_wl->core = &h_core;
}

int h_init(u16 chanspec, u16 prev, int radar)
{
	h_wl->chanspec = chanspec;
	h_wl->ac.chanspec = prev;
	h_wl->ac.radar = radar;
	return b67_phy_ac_init_chanspec(h_wl, chanspec);
}

int h_switch(u16 chanspec, u16 prev)
{
	h_wl->chanspec = chanspec;
	h_wl->ac.chanspec = prev;
	return b67_phy_ac_switch_chanspec(h_wl, chanspec);
}

int h_cal(u16 chanspec, u16 prev)
{
	h_wl->chanspec = chanspec;
	h_wl->ac.chanspec = chanspec;
	h_wl->ac.txgain_index = b67_phy_ac_txgain_nominal(prev);
	return b67_phy_ac_calibrate(h_wl);
}

int h_temp(u16 chanspec)
{
	u32 sum[4];

	h_wl->chanspec = chanspec;
	h_wl->ac.chanspec = chanspec;
	b67_phy_ac_tempsense(h_wl, sum);
	return 0;
}

/* main.c's, which the harness does not build */
u32 b67_shm_read32(struct b67_wl *wl, u16 routing, u16 offset)
{
	u32 ret;

	if (routing == B67_SHM_SHARED) {
		if (offset & 0x0003) {
			/* Unaligned access */
			b67_shm_control_word(wl, routing, offset >> 2);
			ret = b67_read16(wl, B67_MMIO_SHM_DATA_UNALIGNED);
			b67_shm_control_word(wl, routing, (offset >> 2) + 1);
			ret |= ((u32)b67_read16(wl, B67_MMIO_SHM_DATA)) << 16;

			goto out;
		}
		offset >>= 2;
	}
	b67_shm_control_word(wl, routing, offset);
	ret = b67_read32(wl, B67_MMIO_SHM_DATA);
out:
	return ret;
}

u16 b67_shm_read16(struct b67_wl *wl, u16 routing, u16 offset)
{
	u16 ret;

	if (routing == B67_SHM_SHARED) {
		if (offset & 0x0003) {
			/* Unaligned access */
			b67_shm_control_word(wl, routing, offset >> 2);
			ret = b67_read16(wl, B67_MMIO_SHM_DATA_UNALIGNED);

			goto out;
		}
		offset >>= 2;
	}
	b67_shm_control_word(wl, routing, offset);
	ret = b67_read16(wl, B67_MMIO_SHM_DATA);
out:
	return ret;
}

void b67_shm_write32(struct b67_wl *wl, u16 routing, u16 offset, u32 value)
{
	if (routing == B67_SHM_SHARED) {
		if (offset & 0x0003) {
			/* Unaligned access */
			b67_shm_control_word(wl, routing, offset >> 2);
			b67_write16(wl, B67_MMIO_SHM_DATA_UNALIGNED,
				    value & 0xFFFF);
			b67_shm_control_word(wl, routing, (offset >> 2) + 1);
			b67_write16(wl, B67_MMIO_SHM_DATA,
				    (value >> 16) & 0xFFFF);
			return;
		}
		offset >>= 2;
	}
	b67_shm_control_word(wl, routing, offset);
	b67_write32(wl, B67_MMIO_SHM_DATA, value);
}

void b67_shm_write16(struct b67_wl *wl, u16 routing, u16 offset, u16 value)
{
	if (routing == B67_SHM_SHARED) {
		if (offset & 0x0003) {
			/* Unaligned access */
			b67_shm_control_word(wl, routing, offset >> 2);
			b67_write16(wl, B67_MMIO_SHM_DATA_UNALIGNED, value);
			return;
		}
		offset >>= 2;
	}
	b67_shm_control_word(wl, routing, offset);
	b67_write16(wl, B67_MMIO_SHM_DATA, value);
}
