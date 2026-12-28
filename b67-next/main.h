/* SPDX-License-Identifier: GPL-2.0-or-later */
/*

  Broadcom 802.11ax wireless driver

  Copyright (c) 2005 Martin Langer <martin-langer@gmx.de>,
                     Stefano Brivio <stefano.brivio@polimi.it>
                     Michael Buesch <m@bues.ch>
                     Danny van Dyk <kugelfang@gentoo.org>
                     Andreas Jaggi <andreas.jaggi@waterwave.ch>

  Some parts of the code in this file are derived from the ipw2200
  driver  Copyright(c) 2003 - 2004 Intel Corporation.

*/
#ifndef B67_MAIN_H_
#define B67_MAIN_H_

#include "b67.h"
#include "phy_ax_watch.h"
#include "radar.h"

void b67_time_lock(struct b67_wl *wl);
void b67_time_unlock(struct b67_wl *wl);

void b67_tsf_read(struct b67_wl *wl, u64 *tsf);
void b67_tsf_write_locked(struct b67_wl *wl, u64 tsf);

u32 b67_shm_read32(struct b67_wl *wl, u16 routing, u16 offset);
u16 b67_shm_read16(struct b67_wl *wl, u16 routing, u16 offset);
void b67_shm_write32(struct b67_wl *wl, u16 routing, u16 offset, u32 value);
void b67_shm_write16(struct b67_wl *wl, u16 routing, u16 offset, u16 value);
void b67_shm_maskset16(struct b67_wl *wl, u16 routing, u16 offset, u16 mask,
		       u16 set);

void b67_amt_write(struct b67_wl *wl, u16 index, const u8 *addr, u16 flags);

void b67_update_basic_rates(struct b67_wl *wl,
			    struct ieee80211_supported_band *sband, u32 brates);

void b67_set_slot_time(struct b67_wl *wl, u16 slot_time);
void b67_switch_words(struct b67_wl *wl);
unsigned int b67_tx_buffered_bc(struct b67_wl *wl, struct ieee80211_vif *vif);

/* The 802.11ax cores */
struct b67_wl;
struct bcmn_device;
struct seq_file;

void b67_rx_deliver(struct b67_wl *wl, struct sk_buff_head *frames,
		    struct napi_struct *napi);
void b67_tx_deliver(struct b67_wl *wl, struct sk_buff_head *done, u64 at);
void b67_tx_pull_now(struct b67_wl *wl);
void b67_tx_resume(struct b67_wl *wl);
void b67_ap_pmq(struct b67_wl *wl);
bool b67_ap_held(struct b67_wl *wl, struct sk_buff_head *done);
void b67_agg_held(struct b67_wl *wl);
void b67_ctl_kick(struct b67_wl *wl, u32 bits);
int b67_sta_link(struct b67_wl *wl, struct ieee80211_sta *sta, bool part);
void b67_tx_sta_wake(struct b67_wl *wl, struct ieee80211_sta *sta);
void b67_ap_suppress(struct b67_wl *wl);
void b67_ap_rates(struct b67_wl *wl);
void b67_ap_kept(struct b67_wl *wl);
int __b67_sta_link(struct b67_wl *wl, struct ieee80211_sta *sta,
		   bool part, bool moved);
int b67_sta_link(struct b67_wl *wl, struct ieee80211_sta *sta, bool part);
int b67_sta_rates(struct b67_wl *wl, struct b67_sta *s);
bool b67_sta_bw_waits(const struct b67_wl *wl, const struct b67_sta *s);
void b67_sta_changed(struct b67_wl *wl, struct b67_sta *s, unsigned int stale,
		     bool bw);
void b67_self_relink(struct b67_wl *wl);
int b67_stas_rates(struct b67_wl *wl);
void b67_stas_color(struct b67_wl *wl, int color);
int b67_stas_rebss(struct b67_wl *wl, const struct b67_bss *bss);
/* mac80211's changes of a BSS that b67_stas_erp() follows */
#define B67_ERP_CHANGED	(BSS_CHANGED_ERP_CTS_PROT | BSS_CHANGED_ERP_PREAMBLE)
void b67_stas_erp(struct b67_wl *wl);
void b67_stas_relink(struct b67_wl *wl, bool all);
void b67_ap_links(struct b67_wl *wl);
void b67_ap_jobs(struct b67_wl *wl);
void b67_stas_dump(struct b67_wl *wl, struct seq_file *m);
void b67_pull_dump(struct b67_wl *wl, struct seq_file *m);
void b67_irq_dump(struct b67_wl *wl, struct seq_file *m);
void b67_watch_dump(struct b67_wl *wl, struct seq_file *m);
int b67_napi_threaded(struct b67_wl *wl, bool on);
void b67_keys_clear(struct b67_wl *wl);
bool b67_key_group_keep(struct b67_wl *wl);
void b67_key_group_sync(struct b67_wl *wl);

/* The I/O control of @core: read, masked, set, written and read back */
void b67_ioctl_maskset(struct bcmn_device *core, u32 mask, u32 set);

extern bool b67_modparam_ax_hwcrypt;
extern bool b67_modparam_ax_ptk0;
extern bool b67_modparam_ax_p2p;
extern bool b67_modparam_ax_dlofdma;
extern bool b67_modparam_ax_ulofdma;
/* The bits of ax_ultrig */
#define B67_ULTRIG_H11			BIT(0)
#define B67_ULTRIG_CAPS			BIT(1)
extern uint b67_modparam_ax_ultrig;
extern bool b67_modparam_ax_bcnprot;
extern bool b67_modparam_ax_staps;

/* A switch of the module's, and what it switches on in the chip */
static inline bool b67_dlofdma(const struct b67_wl *wl)
{
	return b67_modparam_ax_dlofdma && wl->chip->max_dl_users;
}

static inline bool b67_ulofdma(const struct b67_wl *wl)
{
	return b67_modparam_ax_ulofdma && b67_cap(wl, B67_CAP_UL_OFDMA);
}

static inline bool b67_bcnprot_on(const struct b67_wl *wl)
{
	return b67_modparam_ax_bcnprot && b67_cap(wl, B67_CAP_BCNPROT);
}

static inline bool b67_dfs(const struct b67_wl *wl)
{
	return b67_modparam_ax_dfs && b67_cap(wl, B67_CAP_DFS);
}

const struct b67_chip *b67_chip_find(struct bcmn_device *core);
int b67_prepare(struct b67_wl *wl);
void b67_unprepare(struct b67_wl *wl);
int b67_up(struct b67_wl *wl);
void b67_down(struct b67_wl *wl, enum b67_down_how how);
void b67_set_filter(struct b67_wl *wl, u32 filter);
void b67_filter_update(struct b67_wl *wl);
int b67_set_chanspec(struct b67_wl *wl, u16 chanspec, int power);
int b67_visit(struct b67_wl *wl, u16 chanspec, int power);
void b67_survey_begin(struct b67_wl *wl, u16 chanspec);
void b67_survey_end(struct b67_wl *wl, bool again);
int b67_set_power(struct b67_wl *wl, int power);
void b67_tx_open(struct b67_wl *wl);
int b67_mac_suspend(struct b67_wl *wl);
void b67_mac_resume(struct b67_wl *wl);

/*
 * For a write that needs the MAC suspended: whether the core is tuned and the
 * MAC is suspended now, for b67_mac_resume() to end it. A MAC that a failed
 * switch has left suspended stays so.
 */
static inline bool b67_mac_hold(struct b67_wl *wl)
{
	return wl->tuned && !b67_mac_suspend(wl);
}

void b67_tx_mgd(struct b67_wl *wl, struct sk_buff *skb);
void b67_irq_set(struct b67_wl *wl, u32 mask, bool on);
int b67_conf_tx(struct b67_wl *wl, u16 ac,
		const struct ieee80211_tx_queue_params *params);
void b67_shm_write_halves(struct b67_wl *wl, u16 routing, u16 index,
			  u32 val);
void b67_shmx_write16(struct b67_wl *wl, u16 offset, u16 value);
u16 b67_shmx_read16(struct b67_wl *wl, u16 offset);
void b67_debugfs_add(struct b67_wl *wl);
void b67_debugfs_remove(struct b67_wl *wl);
void b67_summary(struct b67_wl *wl);

#endif /* B67_MAIN_H_ */
