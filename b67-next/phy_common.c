// SPDX-License-Identifier: GPL-2.0-or-later
/*

  Broadcom 802.11ax wireless driver
  Common PHY routines

  Copyright (c) 2005 Martin Langer <martin-langer@gmx.de>,
  Copyright (c) 2005-2007 Stefano Brivio <stefano.brivio@polimi.it>
  Copyright (c) 2005-2008 Michael Buesch <m@bues.ch>
  Copyright (c) 2005, 2006 Danny van Dyk <kugelfang@gentoo.org>
  Copyright (c) 2005, 2006 Andreas Jaggi <andreas.jaggi@waterwave.ch>

*/

#include "phy_common.h"
#include "phy_ax.h"
#include "b67.h"
#include "main.h"

/*
 * A write is one 32-bit access carrying the value and the register; a read
 * selects the register, then reads the data port.
 *
 * Nothing reads an address back after writing it. b43 did on hosts whose
 * posted writes need it (the BCM4716 SoC with a PCIe radio), and the stock
 * driver of the BCM63xx routers was said to read back the PHY and radio
 * address after every write of it. This SoC's stock driver does not: its
 * 133 MMIO captures have no read of either address register (PHY_CONTROL,
 * RADIO24_CONTROL), against about 3.8 million writes of the PHY's and
 * 395,000 of the radio's.
 */
u16 b67_phy_read(struct b67_wl *wl, u16 reg)
{
	b67_write16(wl, B67_MMIO_PHY_CONTROL, reg);
	return b67_read16(wl, B67_MMIO_PHY_DATA);
}

void b67_phy_write(struct b67_wl *wl, u16 reg, u16 value)
{
	b67_write32(wl, B67_MMIO_PHY_CONTROL, (u32)value << 16 | reg);
}

/* Selected once: the write goes to the data port of the register read. */
void b67_phy_rmw(struct b67_wl *wl, u16 reg, u16 clear, u16 set)
{
	u16 value;

	b67_write16(wl, B67_MMIO_PHY_CONTROL, reg);
	value = b67_read16(wl, B67_MMIO_PHY_DATA);
	b67_write16(wl, B67_MMIO_PHY_DATA, (value & ~clear) | set);
}

void b67_phy_clear(struct b67_wl *wl, u16 reg, u16 clear)
{
	b67_phy_rmw(wl, reg, clear, 0);
}

void b67_phy_set(struct b67_wl *wl, u16 reg, u16 set)
{
	b67_phy_rmw(wl, reg, 0, set);
}

u16 b67_radio_read(struct b67_wl *wl, u16 reg)
{
	b67_write16(wl, B67_MMIO_RADIO24_CONTROL, reg);
	return b67_read16(wl, B67_MMIO_RADIO24_DATA);
}

void b67_radio_write(struct b67_wl *wl, u16 reg, u16 value)
{
	b67_write16(wl, B67_MMIO_RADIO24_CONTROL, reg);
	b67_write16(wl, B67_MMIO_RADIO24_DATA, value);
}

void b67_radio_rmw(struct b67_wl *wl, u16 reg, u16 clear, u16 set)
{
	b67_radio_write(wl, reg, (b67_radio_read(wl, reg) & ~clear) | set);
}

void b67_radio_clear(struct b67_wl *wl, u16 reg, u16 clear)
{
	b67_radio_write(wl, reg, b67_radio_read(wl, reg) & ~clear);
}

void b67_radio_set(struct b67_wl *wl, u16 reg, u16 set)
{
	b67_radio_write(wl, reg, b67_radio_read(wl, reg) | set);
}

/* A read of a register, and a write of what it read */
void b67_phy_rewrite(struct b67_wl *wl, u16 reg)
{
	b67_phy_rmw(wl, reg, 0, 0);
}

void b67_radio_rewrite(struct b67_wl *wl, u16 reg)
{
	b67_radio_rmw(wl, reg, 0, 0);
}

/* The writes of @list in turn, each {register, value}, at offset @co */
void b67_phy_write_list(struct b67_wl *wl, u16 co, const u16 (*list)[2],
			unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		b67_phy_write(wl, list[i][0] + co, list[i][1]);
}

void b67_radio_write_list(struct b67_wl *wl, u16 co, const u16 (*list)[2],
			  unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		b67_radio_write(wl, list[i][0] + co, list[i][1]);
}

/* The rewrites of @regs in turn, at offset @co */
void b67_phy_rewrite_list(struct b67_wl *wl, u16 co, const u16 *regs,
			  unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		b67_phy_rewrite(wl, regs[i] + co);
}

void b67_radio_rewrite_list(struct b67_wl *wl, u16 co, const u16 *regs,
			    unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		b67_radio_rewrite(wl, regs[i] + co);
}

/* The writes of @vals to the @n registers from @reg on */
void b67_radio_write_run(struct b67_wl *wl, u16 reg, const u16 *vals,
			 unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		b67_radio_write(wl, reg + i, vals[i]);
}
