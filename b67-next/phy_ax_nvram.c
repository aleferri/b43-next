// SPDX-License-Identifier: GPL-2.0
/*
 * The board's data, from the board's NVRAM (bca_nvram_getenv()), the keys of
 * the core's slice under the prefix its bus's device tree node has in
 * brcm,nvram-prefix (the stock firmware's sb/0/ of WLAN0, 2.4 GHz, sb/1/ of
 * WLAN1, 5 GHz). Without the NVRAM, the prefix or the slice's sromrev, or
 * for a key it lacks, the defaults: the values of the board b67 was traced
 * on.
 *
 * The values are wl's (17.10.188, the RAX50v2's) under its locale ALL, as
 * pmap's map of the NVRAM has them in the virtual RAX50v2 (b43-tools vchip),
 * at 5 GHz on the RT-AX56U's WLAN1 capture with that board's sb/1/ there,
 * each key alone and together, at 20, 40 and 80 MHz.
 */

#include <linux/bitfield.h>
#include <linux/device.h>
#include <linux/kernel.h>
#include <linux/limits.h>
#include <linux/minmax.h>
#include <linux/of.h>
#include <linux/stddef.h>
#include <linux/string.h>

#include <bca_nvram.h>

#include "b67.h"
#include "phy_ax_nvram.h"
#include "phy_ax.h"
#include "tables_phy_ax.h"

static_assert(B67_POWER_SHM_2958 ==
	      sizeof_field(struct b67_phy_ax_widedata, shm_2958) / sizeof(u16));
static_assert(B67_POWER_MCS ==
	      2 * sizeof_field(struct b67_phy_ax_chandata, shmx_1878) / sizeof(u16));

/* The core's slice of the NVRAM */
struct b67_nvram {
	struct device *dev;
	char prefix[16];
	bool is_5g;
};

/* The 5 GHz subbands' names in the TX power's keys */
static const char *const b67_subband_names[B67_SUBBANDS] = {
	"l", "m", "h", "x1", "x2",
};

/*
 * The first @n numbers of @key's comma list under the slice's prefix,
 * false if the NVRAM lacks the key or the list is shorter
 */
static bool b67_nvram_list(const struct b67_nvram *nv, const char *key,
			   u32 *vals, unsigned int n)
{
	char name[48], buf[256], *v = buf, *tok;
	unsigned int i;
	int len;

	snprintf(name, sizeof(name), "%s%s", nv->prefix, key);
	len = bca_nvram_getenv(name, buf, sizeof(buf));
	if (len < 0 || len >= sizeof(buf))
		return false;
	for (i = 0; i < n; i++) {
		tok = strsep(&v, ",");
		if (!tok || kstrtou32(tok, 0, &vals[i]))
			return false;
	}
	return true;
}

static __printf(3, 4) bool b67_nvram_u32(const struct b67_nvram *nv,
					 u32 *val, const char *fmt, ...)
{
	char key[40];
	va_list args;

	va_start(args, fmt);
	vsnprintf(key, sizeof(key), fmt, args);
	va_end(args);
	return b67_nvram_list(nv, key, val, 1);
}

static u8 b67_nibble(u32 v, unsigned int i)
{
	return v >> (4 * i) & 0xf;
}

/* The TX power's and the PAs' subband of a channel at 20 MHz */
unsigned int b67_phy_ax_nvram_subband(u16 chanspec)
{
	unsigned int ch = FIELD_GET(B67_CHANSPEC_CHAN, chanspec);

	if (b67_chanspec_2g(chanspec))
		return 0;
	return ch < 52 ? 0 : ch < 100 ? 1 : ch < 120 ? 2 : ch < 149 ? 3 : 4;
}

/* The RX gains' subband of a channel at 20 MHz */
unsigned int b67_phy_ax_nvram_rx_subband(u16 chanspec)
{
	unsigned int ch = FIELD_GET(B67_CHANSPEC_CHAN, chanspec);

	if (b67_chanspec_2g(chanspec))
		return 0;
	return ch < 100 ? 0 : ch < 132 ? 1 : 2;
}

/* AvVmid_cN's pair of a channel at 20 MHz */
unsigned int b67_phy_ax_nvram_avvmid_pair(u16 chanspec)
{
	unsigned int ch = FIELD_GET(B67_CHANSPEC_CHAN, chanspec);

	if (b67_chanspec_2g(chanspec))
		return 0;
	return ch < 52 ? 1 : ch < 100 ? 2 : ch < 149 ? 3 : 4;
}

/*
 * The cells of each state in PHY table 0x0a, of both bands, with
 * swctrlmap4_cfg 3. A core's cell is the state's fem3to0 nibble with its
 * fem7to4 nibble above, the low nibbles core 0's, the high ones core 1's.
 */
static const struct {
	const char *state;
	u8 cells[8];
	u8 n;
} b67_fem_states[] = {
	{ "misc2g", { 0, 1, 4, 5, 8, 10, 12, 14 }, 8 },
	{ "RX2g", { 2, 6 }, 2 },
	{ "RXByp2g", { 3, 7 }, 2 },
	{ "TX2g", { 9, 11, 13, 15 }, 4 },
	{ "misc5g", { 16, 17, 20, 21, 24, 26, 28, 30 }, 8 },
	{ "RX5g", { 18, 22 }, 2 },
	{ "RXByp5g", { 19, 23 }, 2 },
	{ "TX5g", { 25, 27, 29, 31 }, 4 },
};

static void b67_phy_ax_nvram_fem(struct b67_phy_ax_nvram *b,
				 const struct b67_nvram *nv)
{
	u32 lo, hi;
	unsigned int i, j, c;

	if (!b67_nvram_u32(nv, &lo, "swctrlmap4_cfg"))
		return;
	if (lo != 3) {
		dev_warn(nv->dev, "swctrlmap4_cfg %u, not 3: the defaults' FEM map\n",
			 lo);
		return;
	}
	for (i = 0; i < ARRAY_SIZE(b67_fem_states); i++) {
		if (!b67_nvram_u32(nv, &lo, "swctrlmap4_%s_fem3to0",
				   b67_fem_states[i].state) ||
		    !b67_nvram_u32(nv, &hi, "swctrlmap4_%s_fem7to4",
				   b67_fem_states[i].state))
			continue;
		for (c = 0; c < B67_PHY_AX_CORES; c++)
			for (j = 0; j < b67_fem_states[i].n; j++)
				b->fem[c][b67_fem_states[i].cells[j]] =
					(lo >> (4 * c) & 0xf) |
					(hi >> (4 * c) & 0xf) << 4;
	}
}

/*
 * PHY table 0x07's cell of each core's TSSI detector: an AvVmid_cN pair,
 * the 2.4 GHz one or that of the 5 GHz channel
 * (b67_phy_ax_nvram_avvmid_pair()), as (Vmid << 3) | Av. Only with
 * boardflags3 bit 30, as wl; without it wl's own, Av 4 Vmid 85 at 2.4 GHz,
 * Av 2 Vmid 140 at 5 GHz, of every channel and bandwidth.
 */
static void b67_phy_ax_nvram_avvmid(struct b67_phy_ax_nvram *b,
				    const struct b67_nvram *nv)
{
	u32 v[2 * B67_AVVMID_PAIRS], flags;
	unsigned int c, i, first = nv->is_5g ? 1 : 0;
	unsigned int last = nv->is_5g ? B67_AVVMID_PAIRS : 1;
	char key[16];

	if (!b67_nvram_u32(nv, &flags, "boardflags3"))
		return;
	if (!(flags & BIT(30))) {
		for (c = 0; c < B67_PHY_AX_CORES; c++)
			for (i = 0; i < B67_AVVMID_PAIRS; i++)
				b->avvmid[i][c] = nv->is_5g ? 0x0462 : 0x02ac;
		return;
	}
	for (c = 0; c < B67_PHY_AX_CORES; c++) {
		snprintf(key, sizeof(key), "AvVmid_c%u", c);
		if (!b67_nvram_list(nv, key, v, 2 * last))
			continue;
		for (i = first; i < last; i++)
			b->avvmid[i][c] = v[2 * i + 1] << 3 | (v[2 * i] & 7);
	}
}

/*
 * The estimated power at TSSI index @i of a PA's b0..b3, in 0.25 dBm:
 * (256 b0 + b1 i + b2 i^2 / 64 - 2 b3 i / (128 - i)) / 2^14 in 0..127, as
 * the RAX50v2's and the RT-AX56U's wl compute it (pmap's map of the
 * former's pa2ga0, each of the 4 over 6 values or more; both captures'
 * tables, both bands, from their NVRAM)
 */
static u8 b67_est_power(const s16 *b, int i)
{
	s32 n = 256 * b[0] + b[1] * i + ((b[2] * i * i) >> 6) -
		2 * b[3] * i / (128 - i);

	return clamp(n >> 14, 0, 127);
}

/*
 * PHY table 0x40 (core 0) and 0x60 (core 1) of each subband, at every
 * bandwidth: by cell, the estimated power of 20 MHz OFDM in bits 7:0, of 40
 * MHz OFDM in 15:8, of CCK (2.4 GHz) or 80 MHz OFDM (5 GHz) in 23:16: of
 * pa2gaN, pa2g40aN and pa2g20cckaN, of pa5gaN, pa5g40aN and pa5g80aN's four
 * values of the subband. At 2.4 GHz bits 31:24 have CCK's again, as the
 * RAX50v2's wl, whose ucode b67 runs; the RT-AX56U's has 0 there. All or
 * none.
 */
static void b67_phy_ax_nvram_est(struct b67_phy_ax_nvram *b,
				 const struct b67_nvram *nv)
{
	static const char *const keys[2][3] = {
		{ "pa2ga", "pa2g40a", "pa2g20ccka" },
		{ "pa5ga", "pa5g40a", "pa5g80a" },
	};
	unsigned int n = nv->is_5g ? B67_SUBBANDS : 1;
	u32 v[3][4 * B67_SUBBANDS];
	unsigned int c, k, j, s;
	char key[16];
	s16 pa[3][4];
	u32 cck;
	int i;

	for (c = 0; c < B67_PHY_AX_CORES; c++) {
		for (k = 0; k < 3; k++) {
			snprintf(key, sizeof(key), "%s%u", keys[nv->is_5g][k], c);
			if (!b67_nvram_list(nv, key, v[k], 4 * n))
				return;
		}
		for (s = 0; s < n; s++) {
			for (k = 0; k < 3; k++)
				for (j = 0; j < 4; j++)
					pa[k][j] = (s16)v[k][4 * s + j];
			for (i = 0; i < B67_EST_CELLS; i++) {
				cck = b67_est_power(pa[2], i);
				b->est[s][c][i] = b67_est_power(pa[0], i) |
						  b67_est_power(pa[1], i) << 8 |
						  cck << 16 |
						  (nv->is_5g ? 0 : cck << 24);
			}
		}
	}
	b->est_valid = true;
}

/*
 * A subband's rates as its NVRAM has them, in 0.5 dB below maxp: the MCS of
 * each bandwidth; at 2.4 GHz the legacy rates of 20 MHz alone and CCK's in a
 * 40 MHz channel. The offsets of the sets over 20 MHz, lr then hr: of 20 MHz
 * in each set, of 40 MHz in 80, of the duplicate OFDM. A bandwidth or set
 * whose keys are missing, or with a signed lr nibble, is not valid.
 */
struct b67_phy_ax_nvram_po {
	int maxp[B67_PHY_AX_CORES];
	unsigned int bws;
	bool mcs_valid[B67_BWS];
	int mcs[B67_BWS][B67_POWER_MCS];
	int legacy[B67_POWER_LEGACY];
	int cck40[4];
	bool sb_valid[B67_POWER_SETS];
	int sb[B67_POWER_SETS][2];
	int sb40[2];
	int dup[2];
};

/* Of the MCS: OFDM 6 to 54 Mbit/s, at 5 GHz and as a duplicate */
static const u8 b67_ofdm_mcs[8] = { 0, 0, 1, 2, 3, 4, 5, 6 };

/*
 * The offsets of MCS 0 to 11 at a bandwidth: an MCS nibbles' key's nibbles
 * 0, 0, 0, then 1 to 7, then those of a 1024-QAM key's nibbles 2 bw and 2 bw
 * + 1, MCS 1 and 2 with @lr more, a signed nibble, MCS 8 to 11 with 16 more
 * by bit @exp of mcsNpoexp. False of a key it lacks.
 */
static bool b67_phy_ax_nvram_mcs_po(const struct b67_nvram *nv, int *mcs, u32 v,
				    u32 qam1024, unsigned int bw, u8 lr,
				    unsigned int exp)
{
	unsigned int i;
	u32 poexp;

	mcs[0] = b67_nibble(v, 0);
	mcs[1] = mcs[0] + sign_extend32(lr, 3);
	mcs[2] = mcs[1];
	for (i = 3; i < 10; i++)
		mcs[i] = b67_nibble(v, i - 2);
	for (i = 10; i < B67_POWER_MCS; i++)
		mcs[i] = b67_nibble(qam1024, 2 * bw + i - 10);
	for (i = 8; i < B67_POWER_MCS; i++) {
		if (!b67_nvram_u32(nv, &poexp, "mcs%upoexp", i))
			return false;
		mcs[i] += 16 * (poexp >> exp & 1);
	}
	return true;
}

/* A pair of lr and hr keys' signed nibbles at @nibble */
static bool b67_phy_ax_nvram_po_pair(const struct b67_nvram *nv, int *d,
				     const char *lr, const char *hr,
				     unsigned int nibble)
{
	u32 v[2];

	if (!b67_nvram_u32(nv, &v[0], "%s", lr) ||
	    !b67_nvram_u32(nv, &v[1], "%s", hr))
		return false;
	d[0] = sign_extend32(b67_nibble(v[0], nibble), 3);
	d[1] = sign_extend32(b67_nibble(v[1], nibble), 3);
	return true;
}

/*
 * At 2.4 GHz: maxp2gaN; the MCS of mcsbw202gpo and mcsbw402gpo with
 * mcs1024qam2gpo, at 20 MHz with ofdmlrbw202gpo's nibble 2, bit 0 of
 * mcsNpoexp and 8 at 40 MHz; CCK of cckbw202gpo's nibbles, of
 * cckbw20ul2gpo's in a 40 MHz channel; OFDM 6 to 18 Mbit/s of
 * ofdmlrbw202gpo's 0, 0, 1, 1, 24 to 54 of dot11agofdmhrbw202gpo's; nibble
 * 0 of sb20in40lrpo, hrpo and of dot11agduplrpo, hrpo.
 */
static bool b67_phy_ax_nvram_po_2g(struct b67_phy_ax_nvram_po *po,
				   const struct b67_nvram *nv)
{
	u32 v, q, lr, hr, cck;
	unsigned int c, i;

	for (c = 0; c < B67_PHY_AX_CORES; c++) {
		if (!b67_nvram_u32(nv, &v, "maxp2ga%u", c))
			return false;
		po->maxp[c] = min_t(u32, v, 0xff);
	}
	if (!b67_nvram_u32(nv, &v, "mcsbw202gpo") ||
	    !b67_nvram_u32(nv, &q, "mcs1024qam2gpo") ||
	    !b67_nvram_u32(nv, &lr, "ofdmlrbw202gpo") ||
	    !b67_nvram_u32(nv, &hr, "dot11agofdmhrbw202gpo") ||
	    !b67_nvram_u32(nv, &cck, "cckbw202gpo") ||
	    !b67_phy_ax_nvram_mcs_po(nv, po->mcs[0], v, q, 0, b67_nibble(lr, 2),
				     0))
		return false;
	po->mcs_valid[0] = true;
	for (i = 0; i < 4; i++) {
		po->legacy[B67_POWER_CCK_1 + i] = b67_nibble(cck, i);
		po->legacy[B67_POWER_OFDM_6 + i] = b67_nibble(lr, i / 2);
		po->legacy[B67_POWER_OFDM_6 + 4 + i] = b67_nibble(hr, i);
	}
	po->bws = 2;
	if (b67_nvram_u32(nv, &v, "mcsbw402gpo") &&
	    b67_nvram_u32(nv, &cck, "cckbw20ul2gpo") &&
	    b67_phy_ax_nvram_mcs_po(nv, po->mcs[1], v, q, 1, 0, 8)) {
		po->mcs_valid[1] = true;
		for (i = 0; i < 4; i++)
			po->cck40[i] = b67_nibble(cck, i);
	}
	po->sb_valid[1] = b67_phy_ax_nvram_po_pair(nv, po->sb[1],
						   "sb20in40lrpo",
						   "sb20in40hrpo", 0) &&
			  b67_phy_ax_nvram_po_pair(nv, po->dup,
						   "dot11agduplrpo",
						   "dot11agduphrpo", 0);
	return true;
}

/*
 * The offset of 20 MHz in 80 of sb20in80and160{lr,hr}5gXpo: nibble 0, with
 * the control channel at an edge bits 5:2 more, signed each
 */
static int b67_phy_ax_nvram_sb20in80(u32 v, bool edge)
{
	return sign_extend32(v & 0xf, 3) +
	       (edge ? sign_extend32(v >> 2 & 0xf, 3) : 0);
}

/*
 * At 5 GHz, of subband s, X its name: maxp5gbsaN; the MCS of
 * mcsbw{20,40,80}5gXpo with mcs1024qam5gXpo, mcslr5gXpo's nibble of the
 * bandwidth, mcsNpoexp's bit 8 bw + 1 + s; OFDM 6 to 54 Mbit/s of MCS 0, 0,
 * 1, 2, 3, 4, 5, 6. Of 20 MHz in 40, nibble min(1 + s, 3) of sb20in40lrpo,
 * hrpo, as of dot11agduplrpo, hrpo; of 20 MHz in 80 sb20in80and160*5gXpo,
 * of 40 MHz in 80 sb40and80*5gXpo.
 */
static bool b67_phy_ax_nvram_po_5g(struct b67_phy_ax_nvram_po *po,
				   const struct b67_nvram *nv,
				   unsigned int s)
{
	static const unsigned int bws[B67_BWS] = { 20, 40, 80 };
	const char *x = b67_subband_names[s];
	unsigned int c, bw, nib = min(1 + s, 3u);
	u32 v, q, lr, sb[2];

	for (c = 0; c < B67_PHY_AX_CORES; c++) {
		if (!b67_nvram_u32(nv, &v, "maxp5gb%ua%u", s, c))
			return false;
		po->maxp[c] = min_t(u32, v, 0xff);
	}
	if (!b67_nvram_u32(nv, &q, "mcs1024qam5g%spo", x) ||
	    !b67_nvram_u32(nv, &lr, "mcslr5g%spo", x))
		return false;
	po->bws = B67_BWS;
	for (bw = 0; bw < B67_BWS; bw++)
		po->mcs_valid[bw] =
			b67_nvram_u32(nv, &v, "mcsbw%u5g%spo", bws[bw], x) &&
			b67_phy_ax_nvram_mcs_po(nv, po->mcs[bw], v, q, bw,
						b67_nibble(lr,
							   bw), 8 * bw + 1 + s);
	if (!po->mcs_valid[0])
		return false;
	po->sb_valid[1] = b67_phy_ax_nvram_po_pair(nv, po->sb[1],
						   "sb20in40lrpo",
						   "sb20in40hrpo", nib) &&
			  b67_phy_ax_nvram_po_pair(nv, po->dup,
						   "dot11agduplrpo",
						   "dot11agduphrpo", nib);
	if (po->sb_valid[1] &&
	    b67_nvram_u32(nv, &sb[0], "sb20in80and160lr5g%spo", x) &&
	    b67_nvram_u32(nv, &sb[1], "sb20in80and160hr5g%spo", x) &&
	    b67_nvram_u32(nv, &v, "sb40and80lr5g%spo", x) &&
	    b67_nvram_u32(nv, &q, "sb40and80hr5g%spo", x)) {
		for (c = 0; c < 2; c++) {
			po->sb[2][c] = b67_phy_ax_nvram_sb20in80(sb[c], true);
			po->sb[3][c] = b67_phy_ax_nvram_sb20in80(sb[c], false);
		}
		po->sb40[0] = sign_extend32(v & 0xf, 3);
		po->sb40[1] = sign_extend32(q & 0xf, 3);
		po->sb_valid[2] = true;
		po->sb_valid[3] = true;
	}
	return true;
}

/*
 * Less @d, lr of the first @nlr of @n, hr of the rest, at least 0: @least
 * has the least before that floor
 */
static void b67_phy_ax_nvram_side(int *v, unsigned int n, unsigned int nlr,
				  const int *d, int *least)
{
	unsigned int i;

	for (i = 0; i < n; i++) {
		v[i] -= d[i >= nlr];
		*least = min(*least, v[i]);
		v[i] = max(v[i], 0);
	}
}

/*
 * A channel set of a subband, of 20 or 40 MHz or of 80 with the control
 * channel at an edge or inside (@set): its MCS and legacy rates of each
 * bandwidth up to its own, those in it less the set's offsets of their
 * bandwidth in it, MCS 0 to 4 and OFDM to 36 Mbit/s by lr, the others by
 * hr, never below maxp. The bytes are 2 po in 0.25 dB below the target,
 * less what of maxp is over 120 at both cores; CCK's at 5 GHz 0x7e. The
 * target of a core is its maxp up to 120, and to its greater core's maxp
 * less the least offset if over the other's; P 0x0646 has it less 6. A
 * negative least offset, of a signed lr nibble, raises them: no target is
 * under the lesser maxp less it, up to 120, and each byte has what that is
 * over the lesser maxp more. SHM 0x2958's three words of each of MCS 2 to 11
 * have what core 1's target is over core 0's, with that raise, less 6, but
 * in byte 3 + bw that more the MCS's byte at the set's bandwidth and, if
 * negative, its 2 po. The beacon's word has the 20 MHz's lowest rate's byte
 * twice (inferred: the guest writes none; the tables' have it so).
 *
 * Not valid with a maxp of 128 or more, or a rate over 127 before the
 * floor or the cap of 120: wl's are 8-bit signed there, and its tables not
 * modelled.
 */
static void b67_phy_ax_nvram_power_of(struct b67_phy_ax_nvram_power *p,
				      const struct b67_phy_ax_nvram_po *po,
				      unsigned int set, bool is_5g)
{
	unsigned int bw = min(set, B67_BWS - 1), b, i, k;
	int m[B67_BWS][B67_POWER_MCS], leg[B67_BWS][B67_POWER_LEGACY];
	int lo, hi, over, top, raise, d, dd, raw = 0, least = INT_MAX;
	int t[B67_PHY_AX_CORES];
	u8 by[2 * B67_POWER_SHM_2958] = { };

	p->valid = false;
	if (bw >= po->bws || (bw && !po->sb_valid[set]))
		return;
	for (b = 0; b <= bw; b++) {
		if (!po->mcs_valid[b])
			return;
		memcpy(m[b], po->mcs[b], sizeof(m[b]));
		for (i = 0; i < 4; i++)
			leg[b][B67_POWER_CCK_1 + i] = is_5g ? 0 :
				bw ? po->cck40[i] : po->legacy[i];
		for (i = 0; i < ARRAY_SIZE(b67_ofdm_mcs); i++)
			leg[b][B67_POWER_OFDM_6 + i] = is_5g || b ?
				m[b][b67_ofdm_mcs[i]] :
				po->legacy[B67_POWER_OFDM_6 + i];
	}
	if (bw) {
		b67_phy_ax_nvram_side(m[0], B67_POWER_MCS, 5, po->sb[set],
				      &raw);
		if (is_5g)
			for (i = 0; i < ARRAY_SIZE(b67_ofdm_mcs); i++)
				leg[0][B67_POWER_OFDM_6 + i] =
					m[0][b67_ofdm_mcs[i]];
		else
			b67_phy_ax_nvram_side(&leg[0][B67_POWER_OFDM_6], 8, 6,
					      po->sb[set], &raw);
		if (bw == 2)
			b67_phy_ax_nvram_side(m[1], B67_POWER_MCS, 5, po->sb40,
					      &raw);
		for (b = 1; b <= bw; b++)
			b67_phy_ax_nvram_side(&leg[b][B67_POWER_OFDM_6], 8, 6,
					      po->dup,
					      &raw);
	}

	lo = min(po->maxp[0], po->maxp[1]);
	hi = max(po->maxp[0], po->maxp[1]);
	for (b = 0; b <= bw; b++) {
		for (i = 0; i < B67_POWER_MCS; i++)
			least = min(least, m[b][i]);
		for (i = is_5g ? B67_POWER_OFDM_6 : 0; i < B67_POWER_LEGACY; i++)
			least = min(least, leg[b][i]);
	}
	if (hi >= 128 || hi - 2 * min(raw, least) > 127)
		return;
	over = max(lo - 120, 0);
	top = max(lo, hi - 2 * least);
	raise = max(min(lo - 2 * least, 120) - min(lo, 120), 0);
	for (i = 0; i < B67_PHY_AX_CORES; i++) {
		t[i] = max(min3(po->maxp[i], 120, top), min(lo, 120) + raise);
		p->target[i] = max(t[i] - 6, 0);
	}
	memset(p->mcs, 0, sizeof(p->mcs));
	memset(p->legacy, 0, sizeof(p->legacy));
	for (b = 0; b <= bw; b++) {
		for (i = 0; i < B67_POWER_MCS; i++)
			p->mcs[b][i] = max(2 * m[b][i] - over, 0) + raise;
		for (i = 0; i < B67_POWER_LEGACY; i++)
			p->legacy[b][i] = is_5g && i < B67_POWER_OFDM_6 ? 0x7e :
				max(2 * leg[b][i] - 2 * (over / 2), 0) + raise;
	}
	p->shm_0190 = p->legacy[0][is_5g ? B67_POWER_OFDM_6 : B67_POWER_CCK_1] *
		      0x0101;
	d = max(t[1] - t[0], 0);
	dd = max(d + raise - 6, 0);
	for (k = 0; k < 10; k++) {
		for (i = 0; i < 3 + bw; i++)
			by[6 * k + i] = dd;
		by[6 * k + 3 + bw] = clamp(p->mcs[bw][k + 2] +
					   min(2 * m[bw][k + 2], 0) + d - 6,
					   0, 0xff);
	}
	for (i = 0; i < B67_POWER_SHM_2958; i++)
		p->shm_2958[i] = by[2 * i] | by[2 * i + 1] << 8;
	p->valid = true;
}

/* The channel sets of each subband, of those of its keys it has */
static void b67_phy_ax_nvram_power(struct b67_phy_ax_nvram *b,
				   const struct b67_nvram *nv)
{
	unsigned int s, set, n = nv->is_5g ? B67_SUBBANDS : 1;
	struct b67_phy_ax_nvram_po po;

	for (s = 0; s < n; s++) {
		memset(&po, 0, sizeof(po));
		if (nv->is_5g ? !b67_phy_ax_nvram_po_5g(&po, nv, s) :
		    !b67_phy_ax_nvram_po_2g(&po, nv))
			continue;
		for (set = 0; set < B67_POWER_SETS; set++)
			b67_phy_ax_nvram_power_of(&b->power[s][set], &po, set,
						  nv->is_5g);
	}
}

/*
 * The channel set of @chanspec, or NULL if the board has none: at 80 MHz
 * that of its control channel's place, an edge or inside
 */
const struct b67_phy_ax_nvram_power *
b67_phy_ax_nvram_power_set(const struct b67_phy_ax_nvram *b, u16 chanspec)
{
	unsigned int bw = b67_chanspec_bw(chanspec);
	unsigned int sb = FIELD_GET(B67_CHANSPEC_SB, chanspec);
	const struct b67_phy_ax_nvram_power *p;

	if (bw >= B67_BWS)
		return NULL;
	p = &b->power[b67_phy_ax_nvram_subband(chanspec)]
		     [bw < 2 ? bw : sb == 0 || sb == 3 ? 2 : 3];
	return p->valid ? p : NULL;
}

/*
 * A gain code of PHY table 0x46 for @g dB, greedy: bits 4:2 by 6 dB to 4,
 * 11:8 by 3 dB from 2 (6 dB) to 6, 15:12 by 3 dB to 3, 19:18 by 2 dB to 3
 */
static u32 b67_rxgain_code(int g)
{
	int z = clamp((g - 6) / 6, 0, 4), m, l, x;

	g -= 6 * z;
	m = clamp(g / 3, 2, 6);
	g -= 3 * m;
	l = clamp(g / 3, 0, 3);
	g -= 3 * l;
	x = clamp(g / 2, 0, 3);
	return BIT(22) | x << 18 | l << 12 | m << 8 | (0x18 + z) << 2;
}

/*
 * A clip gain of @g dB as P 0x06de's A code and its B code over @b: LNA1
 * (bits 3:1) of -10 dB by 6 dB to 4, LNA2 3 (6:4), the mixer (10:7) of 21
 * dB from 2 by 3 dB to 6, then B bits 7:4 by 3 dB. Of the steps of 3 dB from
 * 11 dB, a dB over one is B bit 12, two over the next step.
 */
static void b67_rxgain_clip(int g, u16 b, u16 *code)
{
	int i, j, r;

	g = max(g, 11);
	r = (g - 11) % 3;
	g += r == 2 ? 1 : -r;
	i = min((g - 11) / 6, 4);
	j = (g - (6 * i - 10) - 15) / 3;
	code[0] = i << 1 | 3 << 4 | min(j, 6) << 7;
	code[1] = b | (r == 1) << 12 | max(j - 6, 0) << 4;
}

/*
 * Of each band: the initial and the clip gains in dB over the eLNA's; P
 * 0x06ee bits 3:2's first value; the highest trelnabypa mapped; the
 * bandwidths with a ladder of the board's. Of each bandwidth: of each cell
 * of PHY table 0x46 after the first, its gain through the eLNA, and the
 * greatest 2 trisoa + (1 - trelnabypa) eLNA gain at which it takes the
 * bypass path (bit 0), of trisoa 2 dB more and 8 dB above; the two such
 * values from which P 0x06ee bits 3:2 are one more each.
 */
static const struct {
	u8 init;
	u8 clip[B67_RXGAIN_CLIPS];
	u8 p06ee;
	u8 bypass_max;
	u8 ladders;
	struct {
		s8 ladder[B67_RXGAIN_LADDER][2];
		u8 p06ee_steps[2];
	} bw[B67_BWS];
} b67_rxgain_bands[2] = {
	{
		46, { 44, 29, 31, 26 }, 0, 2, 1,
		{ {
			{ { 0, 0 }, { 40, -128 }, { 33, -8 }, { 26, 0 },
			  { 22, 8 }, { 18, 20 }, { 12, 26 }, { 9, 34 },
			  { 5, 48 }, { -2, 127 }, { -8, 127 } },
			{ 32, 48 },
		}, {
			{ },
			{ 30, 44 },
		} },
	}, {
		42, { 40, 25, 27, 22 }, 1, 1, 3,
		{ {
			{ { 0, 0 }, { 41, -128 }, { 36, -128 }, { 29, -128 },
			  { 24, -128 }, { 22, -4 }, { 18, 10 }, { 11, 24 },
			  { 4, 36 }, { -2, 127 }, { -6, 127 } },
			{ 32, 255 },
		}, {
			{ { 0, 0 }, { 42, -128 }, { 38, -128 }, { 30, -128 },
			  { 26, -128 }, { 24, -128 }, { 20, 8 }, { 13, 22 },
			  { 6, 34 }, { 0, 127 }, { -4, 127 } },
			{ 30, 255 },
		}, {
			{ { 0, 0 }, { 44, -128 }, { 39, -128 }, { 33, -128 },
			  { 27, -128 }, { 26, -128 }, { 22, 4 }, { 14, 18 },
			  { 7, 30 }, { 2, 127 }, { -2, 127 } },
			{ 26, 255 },
		} },
	},
};

/*
 * The RX gains of each core of a subband from its eLNA gain, TR isolation
 * and bypass: rxgains2g{elnagaina,trisoa,trelnabypa}N, at 5 GHz
 * rxgains5g{,m,h}... of 36 to 64, 100 to 128 and 132 to 165. Exact in the
 * 125 states of eLNA 2 to 4 and bypass up to 2 at 2.4 GHz, the RT-AX56U's
 * NVRAM among them, in the 128 of eLNA 2 to 4 and bypass up to 1 at 5 GHz,
 * of all three subbands, at 20 MHz; at 40 and 80 MHz in 170 of them, of
 * each bandwidth. Outside, the defaults': wl's P 0x06ee is not monotonic
 * in them. The eLNA's gain G is 2 elna + 6 dB. The initial gain of
 * b67_rxgain_bands' less G is bits 4:2, 15:12 and 19:18 of a table 0x46
 * code (b67_rxgain_code(), 0xf in 11:8, at most 2 in 19:18); P 0x06dd has
 * the last two in 6:4 and 13:12, LNA1 2 in 3:1, but for 2 and 0 the first
 * pass 1 and 1. The clip gains are its clip's, of the third 2 trisoa more,
 * less G. P 0x06f9's TR loss is trisoa + 4. At 2.4 GHz 40 MHz the ladder
 * is the tables'. SHM 0x02f2 and 0x02f4 have bit 0 at 2.4 GHz alone.
 */
static void b67_phy_ax_nvram_rxgain(struct b67_phy_ax_nvram *b,
				    const struct b67_nvram *nv)
{
	static const u16 clip_b[B67_RXGAIN_CLIPS] = { 0x4, 0x4, 0x8, 0x4 };
	static const char *const keys[] = { "elnagaina", "trisoa", "trelnabypa" };
	static const char *const subs[B67_RX_SUBBANDS] = { "", "m", "h" };
	const typeof(b67_rxgain_bands[0]) *band = &b67_rxgain_bands[nv->is_5g];
	unsigned int n = nv->is_5g ? B67_RX_SUBBANDS : 1;
	unsigned int bws = nv->is_5g ? B67_BWS : 2;
	u32 v[B67_RX_SUBBANDS][B67_PHY_AX_CORES][ARRAY_SIZE(keys)];
	int g, tr, init, z, l, x, path, k;
	struct b67_phy_ax_nvram_rxgain *rg;
	unsigned int s, c, i, bw;
	bool ok;

	for (s = 0; s < n; s++) {
		for (c = 0; c < B67_PHY_AX_CORES; c++) {
			for (i = 0; i < ARRAY_SIZE(keys); i++) {
				if (nv->is_5g)
					ok = b67_nvram_u32(nv, &v[s][c][i],
							   "rxgains5g%s%s%u",
							   subs[s], keys[i], c);
				else
					ok = b67_nvram_u32(nv, &v[s][c][i],
							   "rxgains2g%s%u",
							   keys[i], c);
				if (!ok)
					return;
			}
			if (v[s][c][0] < 2 || v[s][c][0] > 4 ||
			    v[s][c][1] > 15 || v[s][c][2] > band->bypass_max) {
				dev_warn(nv->dev, "RX gains of core %u %u/%u/%u, unmapped: the defaults'\n",
					 c, v[s][c][0], v[s][c][1], v[s][c][2]);
				return;
			}
		}
	}

	for (s = 0; s < n; s++) {
		for (c = 0; c < B67_PHY_AX_CORES; c++) {
			rg = &b->rxgain[s][c];
			g = 2 * v[s][c][0] + 6;
			tr = v[s][c][1];
			rg->elna = g;
			init = band->init - g;
			z = min(init / 6, 4);
			l = min((init - 6 * z) / 3, 3);
			x = min((init - 6 * z - 3 * l) / 2, 2);
			for (i = 0; i < 2; i++) {
				if (!i && !x && l == 2) {
					rg->init[i] = 1 << 12 | 1 << 4 | 0x0004;
					rg->t07_f6[i] = 1;
					rg->t07_f9[i] = 1 << 10 | (0x3d8 + z);
					continue;
				}
				rg->init[i] = x << 12 | l << 4 | 0x0004;
				rg->t07_f6[i] = x;
				rg->t07_f9[i] = l << 10 | (0x3d8 + z);
			}
			for (i = 0; i < B67_RXGAIN_CLIPS; i++)
				b67_rxgain_clip(band->clip[i] +
						(i == 2 ? 2 * tr : 0) - g,
						clip_b[i], rg->clip[i]);
			rg->trloss = tr + 4;
			path = 2 * tr + (1 - (int)v[s][c][2]) * g;
			for (bw = 0; bw < bws; bw++) {
				rg->p06ee[bw] = (band->p06ee +
					(path >= band->bw[bw].p06ee_steps[0]) +
					(path >= band->bw[bw].p06ee_steps[1])) << 2;
				if (bw >= band->ladders)
					continue;
				rg->ladder[bw][0] = BIT(22) | x << 18 | l << 12 |
						    0xf << 8 | (0x18 + z) << 2;
				for (i = 1; i < B67_RXGAIN_LADDER; i++) {
					k = band->bw[bw].ladder[i][0];
					if (path <= band->bw[bw].ladder[i][1])
						rg->ladder[bw][i] =
							b67_rxgain_code(k + 8 + 2 * tr) | 1;
					else
						rg->ladder[bw][i] =
							b67_rxgain_code(k);
				}
			}
			if (!c) {
				b->rxgain_shm[s][0] = 0x03de | !nv->is_5g |
						      x << 10;
				b->rxgain_shm[s][1] = 0x009e | !nv->is_5g |
						      (x >> 1) << 6;
				b->rxgain_shm[s][2] = l;
			}
		}
	}
	b->rxgain_valid = true;
}

/* A PD offset key's cells in PHY table 0x71 */
struct b67_phy_ax_nvram_pd {
	const char *key;
	u8 cells[4];
	u8 n;
};

static void b67_phy_ax_nvram_pd(u32 *cells, const struct b67_nvram *nv,
				const struct b67_phy_ax_nvram_pd *pd,
				unsigned int n, unsigned int s)
{
	unsigned int i, j;
	u32 v, cell;

	for (i = 0; i < n; i++) {
		if (!b67_nvram_u32(nv, &v, pd[i].key, s))
			continue;
		cell = (u8)sign_extend32(v, 4) |
		       (u8)sign_extend32(v >> 5, 4) << 8;
		for (j = 0; j < pd[i].n; j++)
			cells[pd[i].cells[j]] = cell;
	}
}

/*
 * PHY table 0x71's cells of the PD offsets, at every bandwidth. Of each 5
 * GHz subband s: of pdoffset20in80m5gbs cells 0, 7, 8 and 9, of
 * pdoffset40in80m5gbs 1 and 6, of pdoffset20in40m5gbs 2 and 4. At 2.4 GHz
 * of pdoffset20in40m2g cells 2 and 4. At both, of pdoffsetcck20m 0x10 and
 * 0x12, of pdoffsetcck 0x11. Bits 4:0 of a value, signed, are core 0's
 * byte, bits 9:5 core 1's. A missing key is 0, as to wl.
 */
static void b67_phy_ax_nvram_pdoffset(struct b67_phy_ax_nvram *b,
				      const struct b67_nvram *nv)
{
	static const struct b67_phy_ax_nvram_pd pd_2g[] = {
		{ "pdoffset20in40m2g", { 2, 4 }, 2 },
	}, pd_5g[] = {
		{ "pdoffset20in80m5gb%u", { 0, 7, 8, 9 }, 4 },
		{ "pdoffset40in80m5gb%u", { 1, 6 }, 2 },
		{ "pdoffset20in40m5gb%u", { 2, 4 }, 2 },
	}, pd_cck[] = {
		{ "pdoffsetcck20m", { 0x10, 0x12 }, 2 },
		{ "pdoffsetcck", { 0x11 }, 1 },
	};
	unsigned int s, n = nv->is_5g ? B67_SUBBANDS : 1;

	memset(b->pdoffset, 0, sizeof(b->pdoffset));
	for (s = 0; s < n; s++) {
		if (nv->is_5g)
			b67_phy_ax_nvram_pd(b->pdoffset[s], nv, pd_5g,
					    ARRAY_SIZE(pd_5g), s);
		else
			b67_phy_ax_nvram_pd(b->pdoffset[s], nv, pd_2g,
					    ARRAY_SIZE(pd_2g), s);
		b67_phy_ax_nvram_pd(b->pdoffset[s], nv, pd_cck,
				    ARRAY_SIZE(pd_cck), s);
	}
	b->pdoffset_valid = true;
}

int b67_phy_ax_nvram_load(struct b67_wl *wl)
{
	struct device_node *np = wl->core->bus->dev->of_node;
	struct b67_phy_ax_nvram *b = &wl->nvram;
	struct b67_nvram nv = {
		.dev = &wl->core->dev,
		.is_5g = !b67_band_2g(wl),
	};
	const char *prefix;
	unsigned int c, i;
	u32 rev;

	for (c = 0; c < B67_PHY_AX_CORES; c++) {
		memcpy(b->fem[c], nv.is_5g ? b67_axtab_0x0a_5g :
					     b67_axtab_0x0a_2g,
		       sizeof(b->fem[c]));
		for (i = 0; i < B67_AVVMID_PAIRS; i++)
			b->avvmid[i][c] = B67_AVVMID_DEFAULT;
	}
	b->est_valid = false;
	memset(b->power, 0, sizeof(b->power));
	b->rxgain_valid = false;
	b->pdoffset_valid = false;

	if (of_property_read_string(np, "brcm,nvram-prefix", &prefix)) {
		dev_info_once(nv.dev, "no brcm,nvram-prefix: the defaults' board data\n");
		return 0;
	}
	if (strscpy(nv.prefix, prefix, sizeof(nv.prefix)) < 0 ||
	    !b67_nvram_u32(&nv, &rev, "sromrev")) {
		dev_info_once(nv.dev, "no %ssromrev in the NVRAM: the defaults' board data\n",
			      prefix);
		return 0;
	}
	b67_phy_ax_nvram_fem(b, &nv);
	b67_phy_ax_nvram_avvmid(b, &nv);
	b67_phy_ax_nvram_est(b, &nv);
	b67_phy_ax_nvram_power(b, &nv);
	b67_phy_ax_nvram_rxgain(b, &nv);
	b67_phy_ax_nvram_pdoffset(b, &nv);
	return 0;
}
