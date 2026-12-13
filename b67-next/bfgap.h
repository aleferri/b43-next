/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef B67_BFGAP_H_
#define B67_BFGAP_H_

#include <linux/types.h>

struct b67_wl;
struct bcmn_device;
struct seq_file;

/*
 * ax_dbg_gapdump and ax_dbg_gapw (bfgap.c): wl->bfgap is NULL without both,
 * and each caller tests it first, so that nothing changes without them.
 */
void b67_bfgap_alloc(struct b67_wl *wl);
void b67_bfgap_up_start(struct b67_wl *wl);
void b67_bfgap_m2m(struct b67_wl *wl, struct bcmn_device *m2m, bool reset);
void b67_bfgap_probe(struct b67_wl *wl);
void b67_bfgap_bsinit(struct b67_wl *wl);
void b67_bfgap_up(struct b67_wl *wl);
void b67_bfgap_afe_start(struct b67_wl *wl, u16 chanspec, bool sw);
void b67_bfgap_afe(struct b67_wl *wl, unsigned int run, unsigned int attempt,
		   u16 reg, u16 val);
void b67_bfgap_stall(struct b67_wl *wl);
void b67_bfgap_down(struct b67_wl *wl, bool suspended);
void b67_bfgap_dump(struct b67_wl *wl, struct seq_file *s);

#endif /* B67_BFGAP_H_ */
