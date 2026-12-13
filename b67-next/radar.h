/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef B67_RADAR_H_
#define B67_RADAR_H_

#include <linux/types.h>
#include <linux/workqueue.h>
#include <net/cfg80211.h>

struct b67_wl;
struct seq_file;

/*
 * The two FIFOs of the radar detector: count register, data register
 * (phy/dfs.md 5 [M])
 */
#define B67_RADAR_FIFOS			2
/*
 * The most words a FIFO's count says, 84 records: it is full there, and the
 * poll reads no more than these (5 [M])
 */
#define B67_RADAR_FULL_WORDS		504
/* Of a record (dfs.md 5 [M]): its layout is not known (10 item 1) */
#define B67_RADAR_REC_WORDS		6

/* The rings of debugfs radar_fifo: the newest polls and records */
#define B67_RADAR_RECS			16384
#define B67_RADAR_POLLS			1024

/* One record of a FIFO as read, or the words left at a count not of 6 */
struct b67_radar_rec {
	u32 poll;			/* Of struct b67_radar_poll */
	u8 fifo;			/* 0: P 0x253, 1: P 0x254 */
	u8 n;				/* Words in w */
	u16 w[B67_RADAR_REC_WORDS];
};

/* A poll, with what it read besides the records */
struct b67_radar_poll {
	u64 ns;				/* ktime_get_ns() before the suspend */
	u64 tsf;			/* The TSF there */
	u32 poll;			/* Since the radar struct's allocation */
	u16 count[B67_RADAR_FIFOS];	/* P 0x251, P 0x252 as read */
	u16 p250, p160, p260;
	u16 us;				/* The MAC suspended, in us */
};

/*
 * The radar detector of a 5 GHz core, with ax_dfs. Under wl->mutex: all but
 * the work and the counts' reads.
 */
struct b67_radar {
	struct b67_wl *wl;
	struct delayed_work poll_work;
	bool want;			/* mac80211's radar_enabled */
	bool forced;			/* debugfs radar_detector */
	u16 prog;			/* The detector's chanspec, or 0: off */
	bool armed;			/* Its thresholds and SHM bit set */
	bool taken;			/* An event given on prog: no more polls */
	bool hold;			/* No TX: radar without a running AP */
	bool blanked;			/* The own address blanked for the hold */
	unsigned int poll_ms;
	/* The AP's interface combination with the radar widths */
	struct ieee80211_iface_combination comb;
	/* Counts since the allocation */
	u32 polls;
	u32 records[B67_RADAR_FIFOS];
	u32 full[B67_RADAR_FIFOS];	/* Count bit 10 */
	u32 odd[B67_RADAR_FIFOS];	/* Counts that are not of whole records */
	u32 bits[B67_RADAR_FIFOS];	/* Bits 15:11 or 9, 10 not at 504, > 504 */
	u32 recs_lost;			/* Overwritten in the ring before a read */
	u32 polls_lost;
	u32 suspend_errs;
	u32 simulated;
	u32 progs;			/* The detector programmed */
	u32 holds;
	u64 us_sum;			/* Of the suspends */
	u16 us_max;
	struct b67_radar_poll last;
	/* The rings, from their oldest entry on, since the last read */
	struct b67_radar_rec *recs;
	unsigned int recs_first, n_recs;
	struct b67_radar_poll *pl;
	unsigned int pl_first, n_pl;
	u16 buf[B67_RADAR_FIFOS][B67_RADAR_FULL_WORDS];
};

extern bool b67_modparam_ax_dfs;

int b67_radar_alloc(struct b67_wl *wl);
void b67_radar_free(struct b67_wl *wl);
const struct ieee80211_iface_combination *
b67_radar_comb(struct b67_wl *wl, const struct ieee80211_iface_combination *c);
bool b67_radar_listed(const struct b67_wl *wl, u16 chanspec);
void b67_radar_want(struct b67_wl *wl, bool on);
void b67_radar_apply(struct b67_wl *wl);
void b67_radar_update(struct b67_wl *wl);
void b67_radar_switch(struct b67_wl *wl);
void b67_radar_down(struct b67_wl *wl);
bool b67_radar_wanted(const struct b67_wl *wl);
bool b67_radar_hold(const struct b67_wl *wl);
int b67_radar_force(struct b67_wl *wl, bool on);
int b67_radar_simulate(struct b67_wl *wl);
void b67_radar_dump(struct b67_wl *wl, struct seq_file *s);
char *b67_radar_text(struct b67_wl *wl, size_t *len);

#endif /* B67_RADAR_H_ */
