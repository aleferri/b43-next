/* SPDX-License-Identifier: GPL-2.0 */
#ifndef B67_TABLES_PHY_AX_H_
#define B67_TABLES_PHY_AX_H_

#include <linux/types.h>

struct b67_wl;

/* What a group of channels has of its own; what it is for is unknown. */
struct b67_phy_ax_chandata {
	u16 phy_0644;
	u16 phy_0844;
	u16 phy_0646;		/* and 0x0846 */
	u16 shm_0190;
	u16 shm_0512;		/* also of the rates after it, to 36 Mbps */
	u16 shm_05d2;		/* of 48 and 54 Mbps */
	u16 shm_2958[46];
	u16 shmx_1878[6];	/* of the second PSM's shared memory */
	u32 tab_30[8];
	u32 tab_30_3f8[8];
	const u32 *tab_40;	/* 128 cells */
	const u32 *tab_60;	/* 128 cells */
	const u32 *tab_71;	/* 64 cells */
};

/* What a chanspec over 20 MHz has instead and beside */
struct b67_phy_ax_widedata {
	u16 shm_0512[2];	/* as of 20 MHz, of 40 and 80 MHz */
	u16 shm_05d2[2];
	u16 shm_2958[54];	/* 50 at 40 MHz */
	u16 shmx_1878[6];
	u32 tab_30[2][8];	/* of 40 and 80 MHz */
};

/*
 * What a chanspec has instead at one TX core, at the power of the channel set
 * (phy/chains.md 1, 6.1 and 8.3.12, mac/tx.md 11.1.5)
 */
struct b67_phy_ax_onedata {
	u16 shm_0190;		/* on 2.4 GHz CCK's byte, twice */
	u16 shm_0512[3];	/* of 20, 40 and 80 MHz, to the chanspec's */
	u16 shm_0592[3];	/* of 24 and 36 Mbps */
	u16 shm_05d2[3];
	u16 rec[6];		/* The records' bytes, at each bandwidth */
	u16 rec_mcs;		/* Of which MCS: of the others, those of both */
	u8 rec_ht;		/* The least of HT MCS 1 to 6 */
	u8 rec_least[3];	/* The least of each bandwidth */
};

struct b67_phy_ax_chanspec {
	u16 chanspec;
	/* Over 20 MHz: of the primary channel */
	const struct b67_phy_ax_chandata *data;
	const struct b67_phy_ax_widedata *wide;
	/* Where it is captured */
	const struct b67_phy_ax_onedata *one;
	/*
	 * Its channel values are known, its TX power words not: not found by
	 * b67_phy_ax_find(), so never tuned or listed. No entry has it now:
	 * those of DFS have the words of US/0 (tables_phy_ax.c).
	 */
	bool power_unknown;
};

/* Of 20 MHz */
extern const struct b67_phy_ax_chanspec b67_phy_ax_chanspecs[];
extern const unsigned int b67_phy_ax_n_chanspecs;
/* Of 40 and 80 MHz */
extern const struct b67_phy_ax_chanspec b67_phy_ax_wide_chanspecs[];
extern const unsigned int b67_phy_ax_n_wide_chanspecs;

/* The tables that the PHY code writes itself */
extern const u16 b67_axtab_0x07_0x000[16];
extern const u16 b67_axtab_0x07_0x010[16];
extern const u16 b67_axtab_0x07_0x020[16];
extern const u16 b67_axtab_0x07_0x070[16];
extern const u16 b67_axtab_0x07_0x080[16];
extern const u16 b67_axtab_0x07_0x090[16];
extern const u16 b67_axtab_0x08_2g[88];
extern const u16 b67_axtab_0x08_5g[88];
extern const u16 b67_axtab_0x0a_2g[32];
extern const u16 b67_axtab_0x0a_5g[32];
extern const u32 b67_axtab_0x10_0x1040[64];
extern const u32 b67_axtab_0x2e[18];
extern const u32 b67_axtab_0x2e_0x8a0[72];
extern const u32 b67_axtab_0x2e_0x980[18];
extern const u32 b67_axtab_0x3f_0x0a0[64];
extern const u16 b67_axtab_0x44_0x020[16];
extern const u16 b67_axtab_0x45_0x020[16];
extern const u16 b67_axtab_0x5e_0x020[16];
extern const u16 b67_axtab_0x70_2g[384];
extern const u16 b67_axtab_0x70_5g[384];
extern const u16 b67_axtab_0x144[105];
extern const u16 b67_axtab_0x145_2g[119];
extern const u16 b67_axtab_0x145_5g[119];
extern const u16 b67_axtab_0x146[119];
extern const u32 b67_axtab_0x147_2g[22];
extern const u32 b67_axtab_0x147_5g[22];
extern const u32 b67_axtab_0x167_2g[22];
extern const u32 b67_axtab_0x167_5g[22];
extern const u32 b67_axtab_zero[64];

/* A pause of us microseconds before the step of this number of a list */
struct b67_phy_ax_gap {
	u16 step;
	u16 us;
};

const struct b67_phy_ax_gap *
b67_phy_ax_gap_at(const struct b67_phy_ax_gap *gaps, unsigned int step);

void b67_phy_ax_tbl_lock(struct b67_wl *wl);
void b67_phy_ax_tbl_unlock(struct b67_wl *wl);

/*
 * The access of a table; _locked: the caller holds the gate. The steps of a
 * list of pauses are the cells. A peek drops what it reads.
 */
void b67_axtab_write(struct b67_wl *wl, u16 id, u16 offset, u8 width,
		     u32 value);
void b67_axtab_write_locked(struct b67_wl *wl, u16 id, u16 offset,
			    u8 width, u32 value);
void b67_axtab_write_bulk(struct b67_wl *wl, u16 id, u16 offset,
			  u8 width, size_t len, const void *data);
void b67_axtab_write_bulk_locked(struct b67_wl *wl, u16 id, u16 offset,
				 u8 width, size_t len, const void *data);
void b67_axtab_write_cells(struct b67_wl *wl, u16 id, u16 offset, u8 width,
			   size_t len, const void *data);
void b67_axtab_write_cells_locked(struct b67_wl *wl, u16 id, u16 offset,
				  u8 width, size_t len, const void *data,
				  const struct b67_phy_ax_gap *gaps);
void b67_axtab_zerofill(struct b67_wl *wl, u16 id, u16 offset, u8 width,
			size_t len, const struct b67_phy_ax_gap *gaps);
void b67_axtab_zerofill_locked(struct b67_wl *wl, u16 id, u16 offset,
			       u8 width, size_t len,
			       const struct b67_phy_ax_gap *gaps);
void b67_axtab_peek(struct b67_wl *wl, u16 id, u16 offset, u8 width,
		    size_t len);
void b67_axtab_peek_locked(struct b67_wl *wl, u16 id, u16 offset, u8 width,
			   size_t len);
void b67_axtab_read_bulk_locked(struct b67_wl *wl, u16 id, u16 offset,
				u8 width, size_t len, void *data);

void b67_phy_ax_tables_init(struct b67_wl *wl, bool is_5g);

#endif /* B67_TABLES_PHY_AX_H_ */
