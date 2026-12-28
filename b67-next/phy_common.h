/* SPDX-License-Identifier: GPL-2.0 */
#ifndef B67_PHY_COMMON_H_
#define B67_PHY_COMMON_H_

#include <linux/types.h>
#include <linux/nl80211.h>

struct b67_wl;

/*
 * The 16-bit registers of the PHY and of the radio: a read, a write, and a
 * read-modify-write that clears the bits of @clear and then sets those of
 * @set (_clear() sets none, _set() clears none). A read-modify-write reads
 * the register even when it clears every bit.
 */
u16 b67_phy_read(struct b67_wl *wl, u16 reg);
void b67_phy_write(struct b67_wl *wl, u16 reg, u16 value);
void b67_phy_rmw(struct b67_wl *wl, u16 reg, u16 clear, u16 set);
void b67_phy_clear(struct b67_wl *wl, u16 reg, u16 clear);
void b67_phy_set(struct b67_wl *wl, u16 reg, u16 set);
u16 b67_radio_read(struct b67_wl *wl, u16 reg);
void b67_radio_write(struct b67_wl *wl, u16 reg, u16 value);
void b67_radio_rmw(struct b67_wl *wl, u16 reg, u16 clear, u16 set);
void b67_radio_clear(struct b67_wl *wl, u16 reg, u16 clear);
void b67_radio_set(struct b67_wl *wl, u16 reg, u16 set);

/*
 * A rewrite reads a register and writes back what it read. A list is of
 * {register, value} pairs or of registers, each at offset @co; a run writes
 * @n registers from @reg on.
 */
void b67_phy_rewrite(struct b67_wl *wl, u16 reg);
void b67_radio_rewrite(struct b67_wl *wl, u16 reg);
void b67_phy_write_list(struct b67_wl *wl, u16 co, const u16 (*list)[2],
			unsigned int n);
void b67_radio_write_list(struct b67_wl *wl, u16 co, const u16 (*list)[2],
			  unsigned int n);
void b67_phy_rewrite_list(struct b67_wl *wl, u16 co, const u16 *regs,
			  unsigned int n);
void b67_radio_rewrite_list(struct b67_wl *wl, u16 co, const u16 *regs,
			    unsigned int n);
void b67_radio_write_run(struct b67_wl *wl, u16 reg, const u16 *vals,
			 unsigned int n);

#endif /* B67_PHY_COMMON_H_ */
