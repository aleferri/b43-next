// SPDX-License-Identifier: GPL-2.0-or-later

#include "b43.h"
#include "fw_layout.h"
#include "main.h"

#define B43_SHM_SH_KEYIDXBLOCK		0x05D4	/* Key index/algorithm block (v4 firmware) */
#define B43_SHM_SH_KEYIDXBLOCK_AC	0x05E0	/* the same, AC microcode */
#define B43_SHM_SH_BT_BASE0		0x0068	/* Beacon template base 0 */
#define B43_SHM_SH_BT_BASE1		0x0468	/* Beacon template base 1 */
#define B43_SHM_SH_BT_BASE0_AC784	0x00D8	/* AC ucode 784, beacon 0 */
#define B43_SHM_SH_BT_BASE1_AC784	0x02D8	/* AC ucode 784, beacon 1 */
#define B43_SHM_SH_BT_BASE0_AC832	0x0200	/* AC ucode 832 on, beacon 0 */
#define B43_SHM_SH_BT_BASE1_AC832	0x0480	/* AC ucode 832 on, beacon 1 */
#define B43_SHM_SH_BT_BASE0_AC937	0x14200	/* AC ucode 937, beacon 0 */
#define B43_SHM_SH_BT_BASE1_AC937	0x14480	/* AC ucode 937, beacon 1 */
#define B43_SHM_SH_TXERR_AC784		0x16C8	/* AC ucode 784, latch */
#define B43_SHM_SH_TXERR_AC928		0x17F4	/* AC ucode 832 and 928, latch */
#define B43_SHM_SH_MACCFG_AC784		0x088C	/* AC ucode 784 */
#define B43_SHM_SH_MACCFG_AC802		0x0894	/* AC ucode 802 */
#define B43_SHM_SH_MACCFG_AC832		0x08F4	/* AC ucode 832 */
#define B43_SHM_SH_MACCFG_AC928		0x08EC	/* AC ucode 928 */
#define B43_SHM_SH_MACCFG_LCN832	0x00E4	/* LCN ucode 832 */

static const struct b43_tpl_layout b43_tpl_layout_legacy = {
	.bcn_base	= { B43_SHM_SH_BT_BASE0, B43_SHM_SH_BT_BASE1 },
	.bcn_size	= 0x0200,
	.hdr_len	= 6,
	.plcp_off	= 0,
	.plcp_off_cck	= 0,
};

static const struct b43_tpl_layout b43_tpl_layout_ac_784 = {
	.bcn_base	= { B43_SHM_SH_BT_BASE0_AC784,
			    B43_SHM_SH_BT_BASE1_AC784 },
	.bcn_size	= 0x0200,
	.hdr_len	= 12,
	.plcp_off	= 3,
	.plcp_off_cck	= 6,
};

static const struct b43_tpl_layout b43_tpl_layout_ac_832 = {
	.bcn_base	= { B43_SHM_SH_BT_BASE0_AC832,
			    B43_SHM_SH_BT_BASE1_AC832 },
	.bcn_size	= 0x0280,
	.hdr_len	= 12,
	.plcp_off	= 3,
	.plcp_off_cck	= 6,
};

/*
 * bcn_base: macOS writes the two templates there
 * (bcm43602-rev1/macbook-pro-2015, #11988 and #12007 of
 * vfio-sta-2g6-20/vfio-boot).
 * bcn_size: the distance between the two.
 * hdr_len, plcp_off, plcp_off_cck: as on 832. A receiver decoded the beacons
 * with the PLCP of 1 Mbit/s on channel 6. plcp_off is for the OFDM rates,
 * which were not tested with this code.
 */
static const struct b43_tpl_layout b43_tpl_layout_ac_937 = {
	.bcn_base	= { B43_SHM_SH_BT_BASE0_AC937,
			    B43_SHM_SH_BT_BASE1_AC937 },
	.bcn_size	= 0x0280,
	.hdr_len	= 12,
	.plcp_off	= 3,
	.plcp_off_cck	= 6,
};

/*
 * 784 is the microcode of 6.30 on the DSL-3580L, 832 of the x86 hybrid
 * 6.30.223, 928 of 7.14; each layout is what that driver writes
 * (router-data/dsl3580l, router-data/archer-t5e, router-data/d6220).
 *
 * mac_cfg is where the microcode itself has the block: it tests the first
 * cell against 0xffff, at [0x446] in 784.2, [0x44A] in 802.208 and [0x47A]
 * in 832.127, and 784.2's initvals have 0xffff, 0x80c2, 0x80c3 and the
 * sixteen words at 0x088c, 0x0894, 0x08b0 and 0x08cc, eight bytes before
 * 802.208's.
 */
static const struct b43_shm_layout b43_shm_layout_ac_784 = {
	.mac_cfg	= B43_SHM_SH_MACCFG_AC784,
	.mac_cfg_val	= 0x186a,
	.cts_duration	= 4400,
	.cts_suspended	= true,
	.txerr		= B43_SHM_SH_TXERR_AC784,
};

/*
 * BCM4360, R6200 wl 6.30.163.2002 on the vboard, both D11 40 and 42.
 * SHM 0x894 starts with 0x186a, the sixteen words start at 0x8d4.
 * CTS duration is written before MAC suspend. No TX fault was captured.
 */
static const struct b43_shm_layout b43_shm_layout_ac_802 = {
	.mac_cfg	= B43_SHM_SH_MACCFG_AC802,
	.mac_cfg_val	= 0x186a,
	.cts_duration	= 20000,
};

static const struct b43_shm_layout b43_shm_layout_ac_832 = {
	.mac_cfg	= B43_SHM_SH_MACCFG_AC832,
	.mac_cfg_val	= 0x186a,
	.mac_cfg_16	= true,
	.cts_duration	= 29000,
	.txerr		= B43_SHM_SH_TXERR_AC928,
};

static const struct b43_shm_layout b43_shm_layout_ac_928 = {
	.mac_cfg	= B43_SHM_SH_MACCFG_AC928,
	.mac_cfg_val	= 0x186a,
	.mac_cfg_0020	= true,
	.mac_cfg_16	= true,
	.cts_duration	= 29000,
	.txerr		= B43_SHM_SH_TXERR_AC928,
};

/*
 * 832 on the LCN-PHY, the BCM4313's of the x86 hybrid 6.30 (router-data
 * bcm4313-rev1/compaq-cq57): the AC 832's MAC config block, at its own base;
 * its empty key index slots are zero too (#32471 of the --no-bulk decoding).
 */
static const struct b43_shm_layout b43_shm_layout_lcn_832 = {
	.mac_cfg	= B43_SHM_SH_MACCFG_LCN832,
	.mac_cfg_16	= true,
};

#define B43_FW_PRE_AC					\
	.tpl		= &b43_tpl_layout_legacy,	\
	.keyidxblock	= B43_SHM_SH_KEYIDXBLOCK,	\
	.machw_bit31	= true,				\
	.hw_tkip	= true,				\
	.rcmta_count	= true,				\
	.phytxctl_shm	= true,				\
	.hf_usedefkeys	= true

/*
 * new_kidx_api: FIXME: not sure the change was at 351.
 * g_chanid_number: changed between 478.104 and 508.1084.
 */
static const struct b43_fw_range b43_fw_revs_pre_ac[] = {
	{ 0, 350, { B43_FW_PRE_AC, .hdr = &b43_hdr_351,
		      .deprecated = true } },
	{ 351, 409, { B43_FW_PRE_AC, .hdr = &b43_hdr_351,
		      .new_kidx_api = true, .deprecated = true } },
	{ 410, 507, { B43_FW_PRE_AC, .hdr = &b43_hdr_410,
		      .new_kidx_api = true } },
	{ 508, 597, { B43_FW_PRE_AC, .hdr = &b43_hdr_410,
		      .new_kidx_api = true, .g_chanid_number = true } },
	{ 598, 0xffff, { B43_FW_PRE_AC, .hdr = &b43_hdr_598,
			 .new_kidx_api = true, .g_chanid_number = true } },
};

static const struct b43_fw_range b43_fw_revs_ucode24_lcn[] = {
	{ 0, 350, { B43_FW_PRE_AC, .hdr = &b43_hdr_351,
		      .deprecated = true } },
	{ 351, 409, { B43_FW_PRE_AC, .hdr = &b43_hdr_351,
		      .new_kidx_api = true, .deprecated = true } },
	{ 410, 507, { B43_FW_PRE_AC, .hdr = &b43_hdr_410,
		      .new_kidx_api = true } },
	{ 508, 597, { B43_FW_PRE_AC, .hdr = &b43_hdr_410,
		      .new_kidx_api = true, .g_chanid_number = true } },
	{ 598, 831, { B43_FW_PRE_AC, .hdr = &b43_hdr_598,
		      .new_kidx_api = true, .g_chanid_number = true } },
	{ 832, 0xffff, { B43_FW_PRE_AC, .hdr = &b43_hdr_598,
			 .new_kidx_api = true, .g_chanid_number = true,
			 .kidx_empty_zero = true,
			 .shm = &b43_shm_layout_lcn_832 } },
};

/*
 * dfq_valid: wl writes it once the microcode is up, 5.60.120.19 with 598.317
 * and 6.30.223.271 with 832.110 (mmio-attach, the HP 550); without it 832.110
 * and 832.127 leave the TX FIFOs alone on b43-tools' virtual chip (ucode15
 * at 0x01A4 tests it).
 */
static const struct b43_fw_range b43_fw_revs_ucode15[] = {
	{ 0, 350, { B43_FW_PRE_AC, .hdr = &b43_hdr_351,
		      .deprecated = true } },
	{ 351, 409, { B43_FW_PRE_AC, .hdr = &b43_hdr_351,
		      .new_kidx_api = true, .deprecated = true } },
	{ 410, 507, { B43_FW_PRE_AC, .hdr = &b43_hdr_410,
		      .new_kidx_api = true } },
	{ 508, 597, { B43_FW_PRE_AC, .hdr = &b43_hdr_410,
		      .new_kidx_api = true, .g_chanid_number = true } },
	{ 598, 0xffff, { B43_FW_PRE_AC, .hdr = &b43_hdr_598,
			 .new_kidx_api = true, .g_chanid_number = true,
			 .dfq_valid = true } },
};

/* edcrs: firmware 784.2 uploads slower with it. */
static const struct b43_fw_range b43_fw_revs_ucode30_mimo[] = {
	{ 0, 350, { B43_FW_PRE_AC, .hdr = &b43_hdr_351,
		      .deprecated = true } },
	{ 351, 409, { B43_FW_PRE_AC, .hdr = &b43_hdr_351,
		      .new_kidx_api = true, .deprecated = true } },
	{ 410, 507, { B43_FW_PRE_AC, .hdr = &b43_hdr_410,
		      .new_kidx_api = true } },
	{ 508, 597, { B43_FW_PRE_AC, .hdr = &b43_hdr_410,
		      .new_kidx_api = true, .g_chanid_number = true } },
	{ 598, 831, { B43_FW_PRE_AC, .hdr = &b43_hdr_598,
		      .new_kidx_api = true, .g_chanid_number = true } },
	{ 832, 0xffff, { B43_FW_PRE_AC, .hdr = &b43_hdr_598,
			 .new_kidx_api = true, .g_chanid_number = true,
			 .edcrs = true } },
};

/*
 * dfq_valid: wl 6.30 writes it on the BCM43142 after the initvals
 * (mmio-attach); without it 832.127 leaves the TX FIFOs alone on b43-tools'
 * virtual chip.
 */
static const struct b43_fw_range b43_fw_revs_ucode33_lcn40[] = {
	{ 0, 350, { B43_FW_PRE_AC, .hdr = &b43_hdr_351,
		      .deprecated = true } },
	{ 351, 409, { B43_FW_PRE_AC, .hdr = &b43_hdr_351,
		      .new_kidx_api = true, .deprecated = true } },
	{ 410, 507, { B43_FW_PRE_AC, .hdr = &b43_hdr_410,
		      .new_kidx_api = true } },
	{ 508, 597, { B43_FW_PRE_AC, .hdr = &b43_hdr_410,
		      .new_kidx_api = true, .g_chanid_number = true } },
	{ 598, 831, { B43_FW_PRE_AC, .hdr = &b43_hdr_598,
		      .new_kidx_api = true, .g_chanid_number = true } },
	{ 832, 0xffff, { B43_FW_PRE_AC, .hdr = &b43_hdr_598,
			 .new_kidx_api = true, .g_chanid_number = true,
			 .dfq_valid = true } },
};

#define B43_FW_AC					\
	.hdr		= &b43_ac_hdr_784,		\
	.keyidxblock	= B43_SHM_SH_KEYIDXBLOCK_AC,	\
	.new_kidx_api	= true,				\
	.g_chanid_number = true,			\
	.kidx_empty_zero = true,			\
	.sec_algo_d11	= true,				\
	.dfq_valid	= true,				\
	.ampdu		= true,				\
	.txbf		= true

/*
 * keyidxblock: 0x05D4 holds the TX chain mask here.
 * machw_bit31: in the captures only 6.30.223 (832) leaves it set.
 * hw_tkip: the RX TKIP table and the TX header's TKIP fields are not known.
 * phytxctl_shm: the beacon's is elsewhere, b43_write_beacon_phytxctl_ac().
 * hf_usedefkeys: 7.14.43 leaves the host flags alone on a WEP key
 * (vd625-agcombo/ch149-wep.bin); mac80211 encrypts management frames.
 * dfq_valid: set by 6.30 and 7.14 from init on; what it gates is not known.
 * unknown: the header of a revision not listed is assumed.
 */
static const struct b43_fw_range b43_fw_revs_ucode42[] = {
	{ 784, 784, { B43_FW_AC, .tpl = &b43_tpl_layout_ac_784,
		      .shm = &b43_shm_layout_ac_784 } },
	{ 802, 802, { B43_FW_AC, .tpl = &b43_tpl_layout_ac_784,
		      .shm = &b43_shm_layout_ac_802 } },
	{ 832, 832, { B43_FW_AC, .tpl = &b43_tpl_layout_ac_832,
		      .shm = &b43_shm_layout_ac_832, .machw_bit31 = true } },
	{ 928, 928, { B43_FW_AC, .tpl = &b43_tpl_layout_ac_832,
		      .shm = &b43_shm_layout_ac_928 } },
	{ 0, 0xffff, { B43_FW_AC, .unknown = true } },
};

/*
 * 784: the DSL-3580L's ucode40 and ucode42, both 784.2, use the same shared
 * memory cells; only four words from 0x16be on differ, none of them here.
 * 802: R6200 wl 6.30.163.2002 on the vboard.
 * 928: Northstar 7.14.164.18 writes 0x186a to SHM 0x8ec, the arrays at
 * +0x40 and +0x16, and 29000 at 0xb8.
 * [capture-ref: Northstar ch36-80 rev0-d1140/access.log, 25992-54661, 60988]
 * [capture-ref: Northstar ch36-80 rev3-d1142/access.log, 26460-55200, 61519]
 * tso_epoch: read by ucode40 784.2 (0x04B8), 802.208 (0x04D4) and 832.127
 * (0x053F), not by their ucode42. The R6200's wl on the vboard writes it on
 * D11 40 and leaves it 0 on 42.
 */
#define B43_FW_AC40	B43_FW_AC, .tso_epoch = true

static const struct b43_fw_range b43_fw_revs_ucode40[] = {
	{ 784, 784, { B43_FW_AC40, .tpl = &b43_tpl_layout_ac_784,
		      .shm = &b43_shm_layout_ac_784 } },
	{ 802, 802, { B43_FW_AC40, .tpl = &b43_tpl_layout_ac_784,
		      .shm = &b43_shm_layout_ac_802 } },
	{ 928, 928, { B43_FW_AC40, .tpl = &b43_tpl_layout_ac_832,
		      .shm = &b43_shm_layout_ac_928 } },
	{ 0, 0xffff, { B43_FW_AC40, .unknown = true } },
};

#define B43_FW_FAMILY(name, revs)					\
	static const struct b43_fw_family b43_fw_##name = {		\
		.ucode = #name,						\
		.ranges = revs,						\
		.nr_ranges = ARRAY_SIZE(revs),				\
	}

B43_FW_FAMILY(ucode5, b43_fw_revs_pre_ac);
B43_FW_FAMILY(ucode11, b43_fw_revs_pre_ac);
B43_FW_FAMILY(ucode13, b43_fw_revs_pre_ac);
B43_FW_FAMILY(ucode14, b43_fw_revs_pre_ac);
B43_FW_FAMILY(ucode15, b43_fw_revs_ucode15);
B43_FW_FAMILY(ucode16_lp, b43_fw_revs_pre_ac);
B43_FW_FAMILY(ucode16_mimo, b43_fw_revs_pre_ac);
B43_FW_FAMILY(ucode22_mimo, b43_fw_revs_pre_ac);
B43_FW_FAMILY(ucode24_lcn, b43_fw_revs_ucode24_lcn);
B43_FW_FAMILY(ucode25_lcn, b43_fw_revs_pre_ac);
B43_FW_FAMILY(ucode25_mimo, b43_fw_revs_pre_ac);
B43_FW_FAMILY(ucode26_mimo, b43_fw_revs_pre_ac);
B43_FW_FAMILY(ucode29_mimo, b43_fw_revs_pre_ac);
B43_FW_FAMILY(ucode30_mimo, b43_fw_revs_ucode30_mimo);
B43_FW_FAMILY(ucode33_lcn40, b43_fw_revs_ucode33_lcn40);
B43_FW_FAMILY(ucode40, b43_fw_revs_ucode40);
B43_FW_FAMILY(ucode42, b43_fw_revs_ucode42);

/*
 * amt_bssid_ta: macOS, which runs 937, sets this flag on every BSSID row
 * (bcm43602-rev1/macbook-pro-2015, #59645 of vfio-sta-2g6-20/vfio-boot). No
 * test shows that the chip needs it.
 * txbf: off, not tested with this code.
 * unknown: the rest is assumed to be as on ucode42. The shared memory offsets
 * are not known.
 */
static const struct b43_fw_range b43_fw_revs_ucode49[] = {
	{ 937, 937, { .hdr = &b43_ac_hdr_937,
		      .tpl = &b43_tpl_layout_ac_937,
		      .keyidxblock = B43_SHM_SH_KEYIDXBLOCK_AC,
		      .new_kidx_api = true, .g_chanid_number = true,
		      .kidx_empty_zero = true, .sec_algo_d11 = true,
		      .dfq_valid = true, .amt_bssid_ta = true,
		      .ampdu = true, .unknown = true } },
	{ 0, 0xffff, { B43_FW_AC, .unknown = true } },
};

B43_FW_FAMILY(ucode49, b43_fw_revs_ucode49);

/* The microcode of a core with its PHY; NULL if there is none. */
const struct b43_fw_family *b43_fw_family_find(u8 core_rev, u8 phy_type)
{
	switch (core_rev) {
	case 49:
		if (phy_type == B43_PHYTYPE_AC)
			return &b43_fw_ucode49;
		break;
	case 42:
		if (phy_type == B43_PHYTYPE_AC)
			return &b43_fw_ucode42;
		break;
	case 40:
		if (phy_type == B43_PHYTYPE_AC)
			return &b43_fw_ucode40;
		break;
	case 33:
		if (phy_type == B43_PHYTYPE_LCN40)
			return &b43_fw_ucode33_lcn40;
		break;
	case 30:
		if (phy_type == B43_PHYTYPE_N)
			return &b43_fw_ucode30_mimo;
		break;
	case 29:
		if (phy_type == B43_PHYTYPE_HT)
			return &b43_fw_ucode29_mimo;
		break;
	case 26:
		if (phy_type == B43_PHYTYPE_HT)
			return &b43_fw_ucode26_mimo;
		break;
	case 28:
	case 25:
		if (phy_type == B43_PHYTYPE_N)
			return &b43_fw_ucode25_mimo;
		if (phy_type == B43_PHYTYPE_LCN)
			return &b43_fw_ucode25_lcn;
		break;
	case 24:
		if (phy_type == B43_PHYTYPE_LCN)
			return &b43_fw_ucode24_lcn;
		break;
	case 23:
		if (phy_type == B43_PHYTYPE_N)
			return &b43_fw_ucode16_mimo;
		break;
	case 22:
		if (phy_type == B43_PHYTYPE_N)
			return &b43_fw_ucode22_mimo;
		break;
	case 16 ... 19:
		if (phy_type == B43_PHYTYPE_N)
			return &b43_fw_ucode16_mimo;
		if (phy_type == B43_PHYTYPE_LP)
			return &b43_fw_ucode16_lp;
		break;
	case 15:
		return &b43_fw_ucode15;
	case 14:
		return &b43_fw_ucode14;
	case 13:
		return &b43_fw_ucode13;
	case 11 ... 12:
		return &b43_fw_ucode11;
	case 5 ... 10:
		return &b43_fw_ucode5;
	}
	return NULL;
}

const struct b43_fw_layout *b43_fw_layout_get(const struct b43_fw_family *family,
					      u16 fw_rev)
{
	const struct b43_fw_range *r = family->ranges;
	const struct b43_fw_range *last = r + family->nr_ranges - 1;

	for (; r < last; r++)
		if (fw_rev >= r->first && fw_rev <= r->last)
			break;
	return &r->layout;
}

/*
 * The invariant part of the MAC config block, right after the two zeroings
 * on the AC, after the key table's clear on the LCN-PHY (compaq-cq57,
 * #32778-#32832, at 0x00e4 with 0 in the first cell, one chain).
 *
 * Every value is the same on every segment of the d6220 cold sweep, and the
 * tg789vac writes the same ones except for the chain-count cells; the
 * BCM4313's 832 writes them too. They are transcribed; their purpose is not
 * known.
 *
 * The cells are at fixed distances from the block's first one, which each
 * microcode keeps at its own offset (struct b43_shm_layout): 0x08ec on 928,
 * 0x08f4 on 832, 0x0894 on 802, 0x088c on 784. Their drivers write them
 * in the same order and with the same values, but 0x0020 only on 928 and
 * the block at +0x16 not on 784 (router-data/dsl3580l/cold01-ch36-bw20.txt,
 * 9248-9292; router-data/archer-t5e/mmiotrace.zip, #13998-14054). With no
 * layout nothing is written: at another microcode's offsets the block can
 * land on live cells, as 928's does on 784's CTS-to-self.
 *
 * Not here yet: the fifteen cells at stride 0x14 that follow the width, the
 * twelve at stride 0x1c that follow the centre frequency, the read of 0x00b0
 * (the core's EXTNPHYCTL in b43.h) and 0x05dc (coremask, in KEYIDXBLOCK).
 * Who should emit the last two is not settled.
 * [capture-ref: router-data/d6220/cold-sweep.zip!cold01-ch36-bw20.txt;
 *   12860-12892]
 * [capture-ref: router-data/d6220/hot-sweep.zip!segmenti/01-up-ch36-bw20.txt;
 *   8547-8579]
 */
void b43_shm_mac_config_block(struct b43_wldev *dev, unsigned int cores,
			      unsigned long coremask)
{
	/* Sixteen consecutive words from +0x40. */
	static const u16 words_40[] = {
		0x3475, 0x3475, 0x3475, 0x217c, 0x237b, 0x217c, 0x217c, 0x217c,
		0x3276, 0x3276, 0x3475, 0x187e, 0x217c, 0x167e, 0x1d7d, 0x1f7c,
	};
	/* Seven consecutive words from +0x16. */
	static const u16 words_16[] = {
		0x41c2, 0x0000, 0x0017, 0x024b, 0x0097, 0x0500, 0x0000,
	};
	const struct b43_shm_layout *shm = dev->fw.layout.shm;
	u16 base;
	unsigned int i;

	if (!shm || !shm->mac_cfg)
		return;
	base = shm->mac_cfg;

	if (shm->mac_cfg_0020)
		b43_shm_write16(dev, B43_SHM_SHARED, B43_SHM_SH_MAXRXFRMLEN, 0x0800);
	b43_shm_write16(dev, B43_SHM_SHARED, base, shm->mac_cfg_val);
	/*
	 * The d6220, with one of its three cores unwired, writes +0x24 and +0x08
	 * and then +0x04 = 1; the agcombo and the tg789vac, all three wired,
	 * skip the pair and write +0x04 = 2. Two boards cannot tell "a core is
	 * unwired" from "two chains".
	 */
	if (hweight8((u8)coremask) != cores) {
		b43_shm_write16(dev, B43_SHM_SHARED, base + 0x24, 0x80c3);
		b43_shm_write16(dev, B43_SHM_SHARED, base + 0x08, 0x80c2);
	}
	b43_shm_write16(dev, B43_SHM_SHARED, base + 0x04,
			(u16)(hweight8((u8)coremask) - 1));

	/*
	 * Read and written back: the value is zero in the capture, and the
	 * read-rewrite form avoids inventing it.
	 */
	b43_shm_write16(dev, B43_SHM_SHARED, base + 0x600,
			b43_shm_read16(dev, B43_SHM_SHARED, base + 0x600));

	for (i = 0; i < ARRAY_SIZE(words_40); i++)
		b43_shm_write16(dev, B43_SHM_SHARED,
				(u16)(base + 0x40 + i * 2), words_40[i]);
	if (!shm->mac_cfg_16)
		return;
	for (i = 0; i < ARRAY_SIZE(words_16); i++)
		b43_shm_write16(dev, B43_SHM_SHARED,
				(u16)(base + 0x16 + i * 2), words_16[i]);
}
