// SPDX-License-Identifier: GPL-2.0-or-later
/*

  Broadcom 802.11ax wireless driver

  Copyright (C) 2005 Martin Langer <martin-langer@gmx.de>
  Copyright (C) 2005 Stefano Brivio <stefano.brivio@polimi.it>
  Copyright (C) 2005, 2006 Michael Buesch <m@bues.ch>
  Copyright (C) 2005 Danny van Dyk <kugelfang@gentoo.org>
  Copyright (C) 2005 Andreas Jaggi <andreas.jaggi@waterwave.ch>
  Copyright (C) 2026 Alessio Ferri <alessio.ferri.3012@gmail.com>
  Copyright (C) 2026 Andreas Wendleder <andreas.wendleder@proton.me>
  Copyright (C) 2026 Ville Takio <ville+git@takio.fi>

*/

#include <linux/ktime.h>
#include <linux/unaligned.h>
#include <linux/atomic.h>
#include <linux/bitfield.h>
#include <linux/bitmap.h>
#include <linux/dma-mapping.h>
#include <linux/ieee80211.h>
#include <linux/module.h>
#include <linux/seq_file.h>
#include <linux/skbuff.h>
#include <linux/slab.h>
#include <linux/sizes.h>
#include <linux/spinlock.h>
#include <linux/wait.h>
#include <net/mac80211.h>

#include "xmit.h"
#include "ofdma.h"
#include "plcp.h"
#include "phy_common.h"
#include "dma.h"
#include "b67.h"
#include "rc.h"
#include "rx.h"
#include "twt.h"

/*
 * HT packet-format and timing algorithms are adapted from brcmsmac's
 * main.c, rate.c and d11.h, distributed under the following ISC notice:
 *
 * Copyright (c) 2010 Broadcom Corporation
 * Copyright (c) 2013 Hauke Mehrtens <hauke@hauke-m.de>
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY
 * SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION
 * OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN
 * CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/*
 * The PLCP header of a legacy frame of @octets at the rate of @hw_value, as
 * the word that its four bytes are in little-endian: of OFDM, the RATE code
 * and the length from bit 5; of CCK, SIGNAL, SERVICE (with the length
 * extension bit at 11 Mb/s) and the LENGTH in microseconds, from the SIGNAL,
 * which is the rate in 100 kbit/s.
 */
u32 b67_plcp_legacy(u16 octets, u16 hw_value)
{
	u32 code = FIELD_GET(B67_RATE_CODE, hw_value);
	u32 service = 0x04;
	u32 plen;

	if (FIELD_GET(B67_RATE_FORMAT, hw_value) != B67_FORMAT_CCK)
		return code | octets << 5;
	plen = octets * 80 / code;
	if (octets * 80 % code) {
		plen++;
		/*
		 * 802.11b's length extension. b67's beacons, the only frames
		 * that this header is of, need it at 11 Mb/s, if that is
		 * hostapd's beacon_rate; at stock's 1 Mb/s none does.
		 * The stock driver's init writes such a header, with service
		 * 0x84, to template 0x700.
		 */
		if (hw_value == B67_CCK_RATE_11MB && octets * 8 % 11 < 4)
			service = 0x84;
	}
	return code | service << 8 | plen << 16;
}

/*
 * Whether the bitmap of an A-MPDU status has an MPDU. It counts from the first
 * one's sequence number.
 */
bool b67_txstatus_ba_has(const struct b67_txstatus *status,
			 const struct ieee80211_hdr *hdr)
{
	u16 sn = IEEE80211_SEQ_TO_SN(le16_to_cpu(hdr->seq_ctrl));
	unsigned int off = ieee80211_sn_sub(sn, status->ba_ssn);

	return off < 64 && (status->ba_bitmap & BIT_ULL(off));
}

/*
 * The 802.11ax cores of the BCA SoCs: TX header, transmit DMA and TX status
 *
 * Each of the 38 TX queues has two engines, which the queue select register
 * maps into one window: XMT, which fetches the frames' buffers, and AQM,
 * which takes one descriptor for each MPDU. Frames go to the four queues of
 * the access categories. Their rate and key are in a record that the core
 * keeps for the station ("slot"), not in the TX header.
 */

static bool modparam_ax_tx = true;
module_param_named(ax_tx, modparam_ax_tx, bool, 0444);
MODULE_PARM_DESC(ax_tx, "Transmit: needs ax_cal=4 (default: on)");

static bool modparam_ax_tx_epoch = true;
module_param_named(ax_tx_epoch, modparam_ax_tx_epoch, bool, 0644);
MODULE_PARM_DESC(ax_tx_epoch,
		 "Change the epoch at every frame, else never (test)");

static bool modparam_ax_tx_eapol = true;
module_param_named(ax_tx_eapol, modparam_ax_tx_eapol, bool, 0644);
MODULE_PARM_DESC(ax_tx_eapol,
		 "802.11ax: EAPOL frames at the fixed rate, not as data (test)");

static bool modparam_ax_tx_aqm = true;
module_param_named(ax_tx_aqm, modparam_ax_tx_aqm, bool, 0644);
MODULE_PARM_DESC(ax_tx_aqm,
		 "802.11ax: mark management frames and BARs in AQM descriptors (test)");

static uint modparam_ax_tx_log = 4;
module_param_named(ax_tx_log, modparam_ax_tx_log, uint, 0644);
MODULE_PARM_DESC(ax_tx_log,
		 "TX frames and TX status to log in an up (test)");

/* dma64 TX channels of the queue selected */
#define B67_MMIO_XMT			0x080
#define B67_MMIO_AQM			0x0A0
#define B67_MMIO_UNK_940		0x940
/* 0x20-0x25, then 0x00-0x1f */
#define B67_TX_QUEUES			38
#define B67_TX_QUEUES_FIFO		6
/* One 64 KiB block a queue: the XMT ring, then the AQM ring */
#define B67_TX_ALLOC			SZ_64K
#define B67_TX_AQM_RING			SZ_32K
#define  B67_TX_CTL_CS			0x00000200	/* Set at power-on */
#define  B67_TX_BURST_1024		0x00180000
#define B67_TX_CTL_SETUP		(B67_DMA64_TXMR_2 | \
					 B67_TX_BURST_1024 | \
					 B67_DMA64_PREFETCH_16 | \
					 B67_DMA64_PREFETCH_THRESH_8)
#define B67_TX_CTL			(B67_TX_CTL_SETUP | \
					 B67_DMA64_TXENABLE | \
					 B67_TX_CTL_CS | \
					 B67_DMA64_TXPARITYDISABLE)

/* The four queues of the access categories, 0x20 to 0x23: BK, BE, VI, VO */
#define B67_TXQS			4
#define B67_TXQ_BE			1
/* After them 0x24, of the group frames after a DTIM */
#define B67_TXQ_GROUP			4
/*
 * Then those of the users of DL OFDMA (b67_dl_users), with rings as those of
 * 0x20-0x23 (ofdma-dl.md 2.3, 16.12): each of a station's frames while it is a
 * user, but those that b67_tx_frame() keeps on theirs
 */
#define B67_TXQ_USER			5
/*
 * Then those of the members of TWT agreements, of each from its activation to
 * its teardown (b67_tx_twt()): one for each access category, 0x00 and its ACI,
 * as stock's: BE on 0x00, BK on 0x01, VI on 0x02 (mac/sr-twt.md 3.11.6 [M]),
 * so VO on 0x03 [I]. Two members have 0x00 in turn, each in its own service
 * periods, on our hardware; stock was seen with one alone.
 */
#define B67_TXQ_TWT			(B67_TXQ_USER + B67_DL_USERS_MAX)
#define B67_TXQ_SEL_TWT			0x00
#define B67_TXQS_ALL			(B67_TXQ_TWT + IEEE80211_NUM_ACS)
/* A station's frames of its sessions as it switches: on no queue */
#define B67_TX_ROUTE_SHUT		B67_TXQS_ALL
#define B67_XMT_SLOTS			2048
#define B67_AQM_SLOTS			1024
/*
 * Frames in flight on a queue, b67's own cap, at the limits of its rings and
 * of the frame ID:
 * - a frame takes up to B67_TX_PIECES of the queue's 2048 XMT descriptors
 *   (dma.md 5), and the ring is never full (b67_tx_post()): 511 frames of
 *   four;
 * - the AQM ring's 1024 slots, one a frame, are more;
 * - the frame ID's counter has 9 bits for all the queues but 0x24, which has
 *   its own (ofdma-dl.md 2.4): a queue's frames must not go around it
 *   (b67_txq_ids_spent()), so the frames posted on any of them since the
 *   oldest in flight on one are 512 at most, for all together.
 * The stock driver had up to 342 in flight on one station's queue, and 491 on
 * the two of two stations (tx.md 15.11). Whether the hardware has a limit of
 * its own above that is not known.
 */
#define B67_TXQ_MAX			511
#define B67_TXQ_METAS			512	/* b67_txq_meta() */
/* Suppressed ones of a station, beside those of sessions */
#define B67_TX_HELD_MAX			64
/*
 * If so many of all stations wait for a wake (b67_tx_doze()), those of the next
 * one that falls asleep are mac80211's: chosen, more than four full queues. What
 * is in flight to the others comes on top. mac80211 has 512 of its own
 * (TOTAL_MAX_TX_BUFFER)
 */
#define B67_TX_DOZED_MAX		2048
/* mac80211's that wait, at most (b67_tx_frame()) */
#define B67_TX_WAITING			64
/*
 * Group frames that the host holds for a BSS, at most (b67_tx_group_hold()):
 * mac80211's limit of its own such buffer (AP_MAX_BC_BUFFER), whose oldest
 * frame it drops, as here
 */
#define B67_TX_GROUP_HELD_MAX		128
/*
 * Frames in flight on a queue as far as they are taken from mac80211's TX
 * queues. How many of them are a station's, and their time on the air, is
 * mac80211's to say, with its airtime limits (AQL), as for mt76, but for a
 * station whose rate it does not know (B67_TX_UNRATED). Fewer without sessions,
 * as each goes alone. The rest of B67_TXQ_MAX is of frames that do not come
 * from those queues (b67_op_tx(): management frames, those that mac80211
 * buffered for a station that dozed or for a DTIM) and of those posted again.
 */
#define B67_TXQ_PULL			32
#define B67_TXQ_PULL_AMPDU		448	/* Those of sessions */
/*
 * Those of a station whose rate mac80211 does not know yet, as mt76's
 * MT_MAX_NON_AQL_PKT: until a TX status has one it takes each frame for 4 us
 * (ieee80211_calc_expected_tx_airtime()), and its limits of 5 and 12 ms let
 * more than a thousand go
 */
#define B67_TX_UNRATED			16
#define B67_TX_LEN_MAX			2400
#define B67_TX_LEN_MIN			16
/*
 * An A-MSDU: the longest MPDU of VHT and HE, with CCMP's MIC and the FCS; with
 * a longer MIC they are shorter (b67_sta_amsdu())
 */
#define B67_TX_LEN_AMSDU		(IEEE80211_MAX_MPDU_LEN_VHT_11454 - \
					 IEEE80211_CCMP_MIC_LEN - FCS_LEN)
#define B67_CCMP_EXT_IV			0x20
/* The highest rate of HT at 20 MHz, in 100 kBit/s */
#define B67_AMPDU_RATE			1445

/*
 * AQM descriptors (dma.md 6.1): the access class of the frame, numbered as the
 * AC queues, and the count of its XMT descriptors. The stock driver marks its
 * management frames (rates-ax-qa.md: every one of 0x23, ADDBA requests on the
 * queues of TIDs too) and its BARs. Open question: what the bit that is set on
 * every one means.
 */
#define B67_AQM_C0_CLASS		GENMASK(25, 24)
#define  B67_AQM_CLASS_BK		0
#define  B67_AQM_CLASS_BE		1
#define  B67_AQM_CLASS_VI		2
#define  B67_AQM_CLASS_VO		3
#define B67_AQM_C0_NXMT			GENMASK(23, 20)	/* XMT descriptors */
#define B67_AQM_C1_BAR			BIT(23)
#define B67_AQM_C1_MGMT			BIT(22)
#define B67_AQM_C1_EPOCH		BIT(20)
#define B67_AQM_C1_UNK19		BIT(19)

/*
 * UL OFDMA (ofdma-ul.md 9.2.1 [M]): the frames of an event on queue 0x25,
 * which the microcode takes in and does not send. Each is a 4-byte prefix of
 * 0, a 32-byte header that is not the TX header of a data frame, and a 48-byte
 * body: a user's record, or one of zeros. The XMT descriptor has the whole of
 * it; the AQM descriptor the body's length and the address after the prefix,
 * with class 1, one XMT descriptor and epoch 0. Their meaning of the header's
 * +2 and +28 is U-15 and U-13.
 */
#define B67_UL_QUEUE			0x25
#define B67_UL_HDR_UNK_1C		0x0005
/* Frames in flight on 0x25 at most: two events' */
#define B67_UL_BUFS			8

struct b67_ul_frame {
	__le32 prefix;
	__le16 id;
	__le16 unk_02;			/* B67_UL_UNK_17AA */
	__le16 chanspec;
	__le16 event;			/* B67_UL_EVENT_*; 0 in one of zeros */
	__le32 tsf;			/* TSF low, read before the post */
	u8 unk_0c[16];
	__le16 unk_1c;			/* B67_UL_HDR_UNK_1C */
	__le16 unk_1e;
	__le16 rec[24];			/* The body, h0 to h23 */
} __packed;
static_assert(sizeof(struct b67_ul_frame) == 84);
static_assert(offsetof(struct b67_ul_frame, rec) == 36);

/*
 * The halfwords of a user's record (9.2.1 [M]): its index (h0), its UL target
 * RSSI and 0x17 (h13), its UL streams - 1 and MCS (h14); and h11, 6 at stock's
 * first admission and 64 at the later ones, taken here to be 6 until the
 * station had a trigger (b67_ul_user.triggered [I]). The others hold stock's
 * constants, whose meaning is U-13; the rest is 0. h21 is 0 while the station
 * takes one stream (15.2 [M]). In the update of a user's streams h11 was 5 in
 * both that were captured and h10 another in each (15.6 [M]): what they are
 * is not known, and here they are those of the one to as many streams.
 */
#define B67_UL_REC_INDEX		0
#define B67_UL_REC_H10			10
#define  B67_UL_H10			0x05B4
#define  B67_UL_H10_UPDATE_1SS		0x32CD
#define  B67_UL_H10_UPDATE		0x31D4
#define B67_UL_REC_H11			11
#define  B67_UL_H11_FIRST		6
#define  B67_UL_H11_LATER		64
#define  B67_UL_H11_UPDATE		5
#define B67_UL_REC_H13			13
#define B67_UL_REC_H14			14
#define  B67_UL_H14_MCS			GENMASK(3, 0)
#define  B67_UL_H14_NSS			GENMASK(7, 4)	/* Streams - 1 (14.7) */
#define B67_UL_REC_H21			21
#define  B67_UL_H21			0x0FFF

static const struct {
	u8 h;
	u16 val;
} b67_ul_rec_unk[] = {
	{ 1, 0xffff }, { 3, 0xffff }, { 4, 0x0180 }, { 20, 0x0fff },
};

/*
 * The per-user TX status of a trigger (ofdma-ul.md 9.3, 9.2.1 [M]): frame ID
 * low byte 0xff, queue bits 0x3f with bit 6 set, as no host frame has it, and
 * a count of the triggers in bits 15:8. Package 1 word 0 bits 15:12 are the
 * trigger's users, 11:8 the status's place among them [I]. Words 1 to 3 have
 * the trigger's Common Info bits 15:0 and 39:16 and its User Info bits 31:12,
 * then bits 11:0 where its AID12 would be [std]; package 2 word 2 the UL
 * target RSSI. Package 2 has what came back (14.12): word 0 bits 31:16 the
 * MPDUs received, QoS nulls too [M], 12:4 those with the ones of errors [I];
 * word 1 bits 31:24 the QoS nulls [I], 23:0 the bytes [M]. Package 1 word 2
 * bits 31:24 are U-14.
 *
 * Bits 11:0 of word 3 are 0x600 and the user's index in every one of stock's
 * (9.2.1 [M]), and 0x000 and the index in b67's: the index (0 or 1, as the
 * record's h0) is in bits 7:0 of both [I]. Nothing in the spec says what sets
 * bits 11:8, nor what makes stock's microcode write 6 there (U-14): they are
 * counted, not checked.
 */
#define B67_UL_TRIG_COOKIE		0x00ff
#define B67_UL_TRIG_COOKIE_COUNT	GENMASK(15, 8)
#define B67_UL_TRIG_W0_USERS		GENMASK(15, 12)
#define B67_UL_TRIG_W1_CI_LO		GENMASK(31, 16)
#define B67_UL_TRIG_W2_CI_HI		GENMASK(23, 0)
#define B67_UL_TRIG_W3_UI		GENMASK(31, 12)
#define B67_UL_TRIG_W3_UNK		GENMASK(11, 8)
#define  B67_UL_TRIG_UNK_STOCK		0x6
#define B67_UL_TRIG_W3_INDEX		GENMASK(7, 0)
#define B67_UL_TRIG_W4_MPDUS		GENMASK(31, 16)
#define B67_UL_TRIG_W5_NULLS		GENMASK(31, 24)
#define B67_UL_TRIG_W6_RSSI		GENMASK(23, 16)

/* Bits of word 0 of either package of a TX status */
#define B67_TXS_VALID			BIT(0)
#define B67_TXS_FIRST			BIT(1)	/* Package 1 of the two */
/*
 * Of package 1. Bits 2 and 3, which tx.md 5.2 does not list. Bit 2, b43's
 * INTERMEDIATE, is of a user of an HE MU PPDU: set exactly when its status
 * completes no MPDU (ofdma-dl.md 14), never in an SU status of the stock
 * driver's captures; nothing reads it yet. Bit 3, PM indicated, is set
 * exactly while maccontrol's HPS is, in the statuses of the stock driver as a
 * station in power save, never as an AP (sta-mode.md 6.2 "Stock session 6d"
 * [M]): counted with ax_staps.
 */
#define B67_TXS_W0_MU_NO_MPDU		BIT(2)
#define B67_TXS_W0_PM_INDICATED		BIT(3)
#define B67_TXS_W0_SUPP			GENMASK(7, 4)	/* B67_TXST_SUPP_* */
#define B67_TXS_W0_MPDUS		GENMASK(14, 8)
#define B67_TXS_W0_ACKED		BIT(15)
#define B67_TXS_W0_COOKIE		GENMASK(31, 16)
/* Of package 1: the time of the exchange, all its tries, in 2 us */
#define B67_TXS_W1_TIME			GENMASK(31, 16)
/*
 * Of package 1 of the status of a user of an HE MU PPDU (ofdma-dl.md 6.2,
 * 16.4, 16.6), which has no rate blocks: its MPDUs sent and newly acked in the
 * PPDU, its rate, which is entry 0's MCS and streams, and the index of its RU.
 * Bits 27:22 count the PPDUs that its head MPDU was the head of, and 29:28 are
 * the entry that it goes on at alone after them. The GI and LTF, a code of
 * records (B67_RATE_HE_GI_*), and the time are those of the PPDU, which its
 * users share: the GI that of entry 0 of the first user, on the lower RU
 * (16.14 Q16).
 */
#define B67_TXS_W2_MU_SENT		GENMASK(7, 0)
#define B67_TXS_W2_MU_ACKED		GENMASK(15, 8)
#define B67_TXS_W3_MU_NSS		GENMASK(6, 4)	/* Streams - 1 */
#define B67_TXS_W3_MU_MCS		GENMASK(3, 0)
#define B67_TXS_W3_MU_RU		GENMASK(15, 8)
#define B67_TXS_W3_MU_GI		GENMASK(31, 30)
/* Of package 2 */
#define B67_TXS_W4_CLASS		GENMASK(7, 0)
#define B67_TXS_W4_MU			BIT(7)	/* Of an HE MU PPDU */
/*
 * The class of both statuses of a pair of users of which either was done
 * (ofdma-dl.md 16.18.8, U10): a response came [I]
 */
#define B67_TXS_CLASS_MU_DONE		0x91
#define B67_TXS_W4_RTS			GENMASK(23, 16)	/* Sent */
#define B67_TXS_W4_CTS			GENMASK(31, 24)	/* Received */
#define B67_TXS_W7_COUNT		GENMASK(27, 24)	/* Of the rate record */
/* More than the hardware holds */
#define B67_TXS_MAX			256
#define B67_TXS_LOG			16
/*
 * Times that a frame is posted again (tx.md, "Reposts and giving up"): one in a
 * session after a status that failed, the hardware's own retries spent, so the
 * 6th such status is final; and any one after a status that it was not tried,
 * which does not count as one that failed
 */
#define B67_TX_AGAIN_FAILED		5
#define B67_TX_AGAIN_NOT_TRIED		8
/*
 * The tries, none acked, after which a frame that the ends of TWT service
 * periods returned is given up: chosen, what the stock driver does is not
 * known. mt76 and iwlwifi give an MPDU 15, in which their hardware goes down
 * the rates. Here each service period begins at the record's first rate, and
 * goes down a step with the record, so twice that, as ath9k's posts of one.
 */
#define B67_TX_TWT_TRIES		30
/* Times of a suppressed one that are told apart, see B67_AGAIN_MAX */
#define B67_TX_SUPPRESSED_MAX		8
/* How long these wait for what is in flight */
#define B67_TX_AGAIN_MS			500

/*
 * How often a frame was posted again is kept in the counts of its rates,
 * which mac80211 does not use before its status; the first rate's of the
 * statuses that it was not tried, the third one's of those that failed. The
 * second one's is the mark of one that was flushed (b67_tx_flushed()). The
 * fourth one's has the tries before the ends of TWT service periods, below 32
 * (b67_tx_twt_retry()); it is 0 at first, as mac80211 clears it and its own
 * use of the place, control.jiffies, does not reach it. How often it was
 * suppressed for a station that dozes is in the fourth one's flags
 * (b67_skb_suppressed()).
 */
enum b67_repost {
	B67_REPOST_NOT_TRIED,
	B67_REPOST_FLUSHED,
	B67_REPOST_FAILED,
	B67_REPOST_TWT,
};

static unsigned int b67_skb_reposts(struct sk_buff *skb,
				    enum b67_repost kind)
{
	return IEEE80211_SKB_CB(skb)->control.rates[kind].count;
}

static void b67_skb_set_reposts(struct sk_buff *skb, enum b67_repost kind,
				unsigned int n)
{
	IEEE80211_SKB_CB(skb)->control.rates[kind].count = n;
}

/* The fourth rate's flags, of 11 bits: the doze's number and the times in it */
#define B67_SUPPRESSED_DOZE		0x7f0
#define B67_SUPPRESSED_TIMES		0x00f

/*
 * How often it was suppressed in the station's doze @doze, with @more once
 * more; it begins anew with each doze
 */
static unsigned int b67_skb_suppressed(struct sk_buff *skb, u8 doze, bool more)
{
	struct ieee80211_tx_rate *r =
		&IEEE80211_SKB_CB(skb)->control.rates[B67_REPOST_TWT];
	u16 old = r->flags, now = FIELD_PREP(B67_SUPPRESSED_DOZE, doze & 0x7f);
	unsigned int times = 0;

	if ((old & B67_SUPPRESSED_DOZE) == now)
		times = FIELD_GET(B67_SUPPRESSED_TIMES, old);
	if (more && times < B67_TX_SUPPRESSED_MAX)
		times++;
	r->flags = now | FIELD_PREP(B67_SUPPRESSED_TIMES, times);
	return times;
}

struct b67_tx_meta {
	struct sk_buff *skb;
	dma_addr_t dma[B67_TX_PIECES];
	u32 gen;			/* Of the slot */
	u32 post;			/* tx->id_posts as it was posted */
	u16 id;
	u8 pieces;			/* Buffers, each with an XMT descriptor */
	u8 slot;
	u8 bss;				/* Of a frame on 0x24 */
	u8 mic;				/* With the slot's key: its MIC, or 0 */
	bool rates;			/* Of the slot's rate record */
	bool ampdu;			/* In a block ack session */
	bool routable;			/* Of a session of BE: see route[] */
	bool received;			/* Says a block ack */
	bool raw;
	bool ps;			/* Answers a PS-Poll or a trigger */
};

/*
 * Frames in a session that follow each other, as A-MPDUs need it; or a BAR,
 * for the first of them after it
 */
struct b67_run {
	bool on;
	bool bar;
	u8 slot;
	u8 tid;
	u16 next;			/* Sequence number */
};

struct b67_txq {
	struct b67_dmadesc64 *xmt;
	struct b67_dmadesc64 *aqm;
	u32 xmt_dma;
	u32 aqm_dma;
	struct b67_tx_meta *meta;	/* b67_txq_meta() */
	const struct b67_dl_user *dl;		/* Of a queue of a user in use */
	const struct b67_dl_layout *layout;	/* That dl is of */
	/* From 0 at each up */
	struct_group(state,
		u16 xmt_wr;		/* Next descriptor to use */
		u16 aqm_wr;
		u16 aqm_rd;		/* Oldest frame in flight */
		bool epoch;
		struct b67_run run;	/* That of the last frame posted */
		bool rung;		/* Of a user's, since its last status */
		unsigned int posted;
		unsigned int done;
		unsigned int acked;
		unsigned int suppressed;
		unsigned int lost;	/* Of a status that came for a later one */
		unsigned int depth_max;
		u64 depth;		/* Frames in flight as each was posted */
		unsigned int full;	/* Frames of b67_op_tx() that found it */
		unsigned int refills;	/* Statuses that ended a wait */
		/* Of b67_tx_progress(): its done, and the samples since it moved */
		unsigned int seen;
		unsigned int still;
	);
};

/*
 * The data of the frame in an AQM slot. Two in flight never have the same, as
 * they are fewer than these and one after the other in the ring.
 */
static struct b67_tx_meta *b67_txq_meta(const struct b67_txq *q,
					unsigned int slot)
{
	BUILD_BUG_ON(B67_TXQ_MAX >= B67_TXQ_METAS);
	BUILD_BUG_ON(B67_AQM_SLOTS % B67_TXQ_METAS);
	return &q->meta[slot % B67_TXQ_METAS];
}

struct b67_txs_log {
	u32 w[8];
};

/*
 * The statuses of triggers kept for each user, the latest: those of the
 * triggers whose TB PPDUs the RX path may not have taken yet. The status of a
 * trigger comes after its TB PPDU (ofdma-ul.md 9.2.1 [M]), and the triggers
 * follow each other 445-641 us apart in the UDP phases (6.1 [M]); how far the
 * RX path is behind is not bounded.
 */
#define B67_UL_TRIGS			8

/*
 * A frame posted on 0x25 (b67_tx_ul_frame()): its frame ID, its event's
 * header +6 and user's index (of a frame of zeros, those of the record before
 * it), and how many statuses of triggers had come by its post
 */
struct b67_ul_post {
	u16 id;
	u16 event;
	u8 index;
	bool zeros;
	unsigned int trigs;
};

/*
 * UL OFDMA's, with ax_ulofdma: its frames on 0x25 and the statuses of the
 * microcode's triggers. With the lock held, but trig[] and trig_n[], which are
 * read without it, through seq (b67_tx_ul_trig()).
 */
struct b67_tx_ul {
	struct b67_ul_frame *buf;	/* B67_UL_BUFS, coherent */
	dma_addr_t buf_dma;
	/* From 0 at each up */
	struct_group(state,
		u16 xmt_wr;
		u16 aqm_wr;
		unsigned int wr;	/* Free running: posted */
		unsigned int rd;	/* Back or lost */
		struct b67_ul_post post[B67_UL_BUFS];
		unsigned int posted;
		unsigned int back;	/* Of statuses of one or more */
		unsigned int lost;	/* Before one that came back */
		unsigned int no_frame;	/* Statuses of 0x25 of none */
		unsigned int busy;	/* Posts refused: no room */
		unsigned int not_one;	/* Statuses of other than one frame */
		u32 last[8];		/* The last status of one */
		/*
		 * The last frame lost: what it was, the trigger statuses from
		 * its post to the status that showed it lost, and word 0 of the
		 * statuses of 0x25 before and after it
		 */
		struct b67_ul_post lost_post;
		unsigned int lost_trigs;
		u32 lost_w0[2];
		unsigned int trig_statuses;
		unsigned int trig_events;	/* Triggers: by the count of the ID */
		/*
		 * Of the count's steps: their sum, which counts the triggers
		 * whose statuses were not read too, and those back, of a late
		 * status; the count after the last step forward
		 */
		unsigned int trig_count;
		unsigned int trig_back;
		u8 trig_at;
		unsigned int trig_by[B67_UL_USERS_MAX + 1];	/* Of their users */
		unsigned int trig_other;	/* Of an index that is no user's */
		unsigned int trig_unk_stock;	/* With w3 bits 11:8 stock's 6 */
		u16 trig_unk_seen;	/* The values of those bits, by bit */
		u16 trig_cookie;
		u32 trig_last[8];
	);
	/* The slots of the users, whose triggers' statuses are kept */
	DECLARE_BITMAP(users, B67_STAS);
	seqcount_spinlock_t seq;
	/* Of each slot since its station joined: the latest at trig_n - 1 */
	struct b67_ul_trig trig[B67_STAS][B67_UL_TRIGS];
	unsigned int trig_n[B67_STAS];
	/* And what they brought: MPDUs, and those of them that are QoS nulls */
	u32 trig_mpdus[B67_STAS];
	u32 trig_nulls[B67_STAS];
};

struct b67_tx {
	struct b67_wl *wl;
	struct ieee80211_hw *hw;
	struct device *cdev;
	struct device *dma_dev;
	void *ring[B67_TX_QUEUES];
	dma_addr_t ring_dma[B67_TX_QUEUES];

	/*
	 * The TX NAPI's own: the statuses read from the FIFO and not handled
	 * yet, txs_rd to txs_wr (free running), in txs[] at the end. From 0 at
	 * each up.
	 */
	struct_group(fifo,
		unsigned int txs_rd;
		unsigned int txs_wr;
		unsigned int txs_read_max;	/* The most read in one poll */
		unsigned int txs_reads[4];	/* Polls that read under 4, 12, 32, more */
		unsigned int txs_full;	/* Reads that stopped at a full ring */
		/* Packages without their other one, and counts past an A-MPDU */
		unsigned int status_odd;
		bool txs_half;		/* The first package of one is in txs_pkg */
	);
	u32 txs_pkg[4];

	spinlock_t lock;		/* Everything below but txs[] and these */
	/* Since the up: the caller's frames, and those not posted */
	atomic_t frames;
	atomic_t dropped;
	bool on;
	bool waits;			/* Some do: new ones go after them */
	u16 visit;			/* Of B67_TX_F_VISIT, or 0: none */
	struct sk_buff_head waiting;	/* mac80211's, in turn */
	u32 qsel;			/* What the queue select register holds */
	/* From 0 at each up */
	struct_group(state,
		u16 allowed;		/* Chanspec to transmit on, or 0: none */
		bool refusal_logged;	/* Since the last change of it */
		bool paused;		/* As b67_tx_pause() */
		unsigned long unrung;	/* Queues of frames of B67_TX_F_MORE */
		u16 id_counter;
		u16 group_counter;
		u32 id_posts;		/* Frames that got a count of it */
		u16 group_id[B67_BSSES];	/* Of a BSS's last on 0x24 */
		/*
		 * The BSSes whose group frames for after a DTIM the host holds,
		 * a bit by BSS index (b67_tx_group_hold())
		 */
		u16 group_hold;
		/* The rate that a status's MPDUs report, of the first of them */
		struct {
			unsigned int status;	/* Its number, tx->status's */
			const struct b67_rc *rc;	/* Its station's, or NULL */
			struct b67_tx_cb_rate rate;
		} report;
		struct ieee80211_key_conf *key[B67_SLOTS];
		struct b67_sta *sta[B67_STAS];	/* Those with records */
		/* DL OFDMA: stations of which none are taken, as theirs drain */
		DECLARE_BITMAP(switching, B67_STAS);
		unsigned long users;	/* The queues of users in use, a bit each */
		/* Members of TWT agreements: on those queues (b67_tx_twt()) */
		DECLARE_BITMAP(twt, B67_STAS);
		u16 twt_sp[B67_STAS];	/* The service period: b67_tx_twt_sp() */
		u8 twt_of[B67_STAS];	/* Its agreement, for twt_back */
	);
	/* Of the frames in flight: 0 at each up, and as the down frees them */
	struct_group(pending,
		unsigned int group_pending[B67_BSSES];	/* On 0x24 */
		unsigned int slot_pending[B67_SLOTS];
		/* Stations whose link record waits for those: b67_tx_link_wait() */
		DECLARE_BITMAP(link_wait, B67_STAS);
		/* Of which they answer a PS-Poll or a trigger (meta->ps) */
		unsigned int ps_pending[B67_STAS];
		unsigned int key_pending[B67_SLOTS];	/* Of which with the key */
		unsigned int routed[B67_STAS];	/* Of sessions of BE: route[] */
	);
	wait_queue_head_t drained;	/* Of b67_tx_wait(), at each status */
	struct b67_txq q[B67_TXQS_ALL];
	/* The group frames that the host holds, by BSS index, in order */
	struct sk_buff_head group_held[B67_BSSES];
	/*
	 * mac80211's group data for at once that waits behind those of its BSS
	 * on 0x24, by BSS index, and those of no more such, for the poll to
	 * post (b67_tx_frame())
	 */
	struct sk_buff_head group_after[B67_BSSES];
	struct sk_buff_head group_out;
	bool key_wait;			/* b67_tx_key_wait() */
	u8 key_bss;		/* Index of the BSS whose the group key is */
	u32 gen[B67_STAS];		/* How many have left the slot */
	/* DL OFDMA: the queue of a station's frames of its sessions of BE */
	u8 route[B67_STAS];
	struct sk_buff_head held[B67_STAS];	/* To post again, by slot */
	DECLARE_BITMAP(held_pmq, B67_STAS);	/* There are suppressed ones */
	DECLARE_BITMAP(held_first, B67_STAS);		/* Newer ones wait for some */
	unsigned long held_since[B67_STAS];	/* The first of those, in jiffies */
	u16 held_doze[B67_STAS];	/* How many wait for a wake: the first ones */
	unsigned int held_frames;
	unsigned int held_dozes;	/* Of these, those that wait for a wake */
	struct sk_buff *given_up_last;	/* Of those in the list being made */
	/* The first rate of a turn's frames (B67_TX_F_TURN), of the station of rc */
	struct {
		const struct b67_rc *rc;
		u16 first;
		/* Of the last b67_tx_admit(), for that of B67_TX_F_LOOK */
		unsigned int ac;
		bool looked, admit;	/* It is made already, and what it was */
		enum b67_turn end;
	} turn;
	struct sk_buff_head gone;	/* To free, once the list is made */
	/* Counts since the up */
	struct_group(stats,
		unsigned int status;	/* Pairs of TX status packages read */
		unsigned int status_logged;
		unsigned int status_no_frame;
		unsigned int status_pm;	/* With PM indicated (ax_staps) */
		unsigned int posts_logged;
		/* Packet numbers at the post (b67_tx_pn()): mac80211's kept, new */
		unsigned int pn_kept;
		unsigned int pn_new;
		unsigned int refused;
		unsigned int waited;
		unsigned int group_released;
		unsigned int group_dropped;	/* The oldest, over the limit */
		unsigned int group_behind;	/* Waited in group_after[] */
		unsigned int regrouped;	/* Suppressed, then for after a DTIM again */
		unsigned int again;	/* Held, then posted again, without: */
		/* Of those, by how often each was suppressed in a wake */
		unsigned int again_by[B67_TX_SUPPRESSED_MAX];
		unsigned int flushed;	/* Not tried, in no session, the same */
		unsigned int flushed_given_up;
		unsigned int failed;	/* In a session, and posted again */
		unsigned int not_tried;	/* The same, after one that failed */
		unsigned int given_up;	/* In a session */
		/* MPDUs of the suppressed statuses, by their reason; those logged */
		unsigned int supp_by[16];
		u16 supp_logged;
		unsigned int gone_frames;	/* Of stations or keys that left */
		unsigned int gone_first;	/* Of stations, not posted */
		unsigned int dozed;	/* Held for the wake of one that dozes */
		unsigned int filtered;	/* Given back for a station that dozes */
		unsigned int filtered_retried;	/* And not for the first time */
		unsigned int filtered_no_buf;	/* And not to be buffered */
		/*
		 * Of mac80211's IEEE80211_TX_CTRL_PS_RESPONSE: posted, back, of
		 * EOSP
		 */
		unsigned int ps_posted;
		unsigned int ps_done;
		unsigned int ps_eosp;
		unsigned int twt_held;	/* Back with reason 13 (twt.c) */
		unsigned int twt_back[B67_TWT_MAX];	/* By agreement */
		unsigned int twt_waited;	/* Not data, for a period */
	);
	unsigned int amsdus[B67_AMSDU_KINDS];		/* Posted: of 2 to 4 MSDUs */
	struct b67_air air;		/* Of all statuses */
	/*
	 * The MPDUs of a station's sessions by access category, posted and with
	 * a status, both to wrap; 0 as the down frees those in flight. Read
	 * without the lock: b67_tx_flight().
	 */
	struct {
		u32 posted;
		u32 done;
	} flight[B67_STAS][IEEE80211_NUM_ACS];
	u32 breaks;			/* See b67_tx_breaks() */
	u32 last_hdr[sizeof(struct b67_txhdr) / 4];
	__le32 last_desc[2][4];		/* As they were written */

	/*
	 * Last, the rings of statuses: 16.5 KiB, which ahead of the fields
	 * above would put them out of reach of the 12-bit offsets of ARM's loads
	 */
	struct b67_txstatus txs[B67_TXS_MAX];
	struct b67_txs_log log[B67_TXS_LOG];
	struct b67_tx_ul ul;
};

static u32 b67_tx_queue(unsigned int i)
{
	if (i < B67_TX_QUEUES_FIFO)
		return B67_INDQSEL_FIFO0 + i;
	return i - B67_TX_QUEUES_FIFO;
}

/*
 * The users of DL OFDMA, in their order: the stock driver's two (ofdma-dl.md
 * 16.2, 16.3.2, 16.7, 16.12), which are the only ones known. The bits of the
 * link record went with the queue; what they mean, and whether they are the
 * user's or the station's, is not known (16.14 Q4). On 2.4 GHz the second user
 * got none (16.24 [M]). The queues are those of every layout (b67_txq_sel()):
 * the stock driver's were others there, by the first free one, which is no
 * matter (16.24 [M]).
 */
#define B67_DL_USER(q, l)						\
	{ .txq = (q), .link = (l), .mac_ctl_hi = B67_TXH_MAC_USER,	\
	  .unk_06 = B67_TXH_UNK06_USER }
static const struct b67_dl_user b67_dl_users[B67_DL_USERS_MAX] = {
	B67_DL_USER(0x04, BIT(10)), B67_DL_USER(0x05, BIT(8)),
};

static const struct b67_dl_user b67_dl_users_2g[B67_DL_USERS_MAX] = {
	B67_DL_USER(0x04, BIT(10)), B67_DL_USER(0x05, 0),
};

/* The layouts of DL OFDMA: those of the stock driver at 40 and 80 MHz */
static const struct b67_dl_layout b67_dl_layouts[] = {
	{ .band = B67_CHANSPEC_BAND_5G, .bw = B67_CHANSPEC_BW_40, .users = 2,
	  .user = b67_dl_users },
	{ .band = B67_CHANSPEC_BAND_5G, .bw = B67_CHANSPEC_BW_80, .users = 2,
	  .user = b67_dl_users },
	{ .band = B67_CHANSPEC_BAND_2G, .bw = B67_CHANSPEC_BW_40, .users = 2,
	  .user = b67_dl_users_2g },
};

/* The queue select of a queue of frames, which their frame IDs have too */
static u32 b67_txq_sel(unsigned int qi)
{
	if (qi < B67_TXQ_USER)
		return B67_INDQSEL_FIFO0 + qi;
	if (qi >= B67_TXQ_TWT)
		return B67_TXQ_SEL_TWT + qi - B67_TXQ_TWT;
	return b67_dl_users[qi - B67_TXQ_USER].txq;
}

/* Its ring, as b67_tx_queue() numbers them */
static unsigned int b67_tx_ring(u32 sel)
{
	if (sel >= B67_INDQSEL_FIFO0)
		return sel - B67_INDQSEL_FIFO0;
	return sel + B67_TX_QUEUES_FIFO;
}

/* The queue of frames of a queue select, or B67_TXQS_ALL */
static unsigned int b67_txq_of(u32 sel)
{
	unsigned int qi;

	for (qi = 0; qi < B67_TXQS_ALL; qi++)
		if (b67_txq_sel(qi) == sel)
			return qi;
	return B67_TXQS_ALL;
}

/* mac80211's access category of a frame: VO 0, VI 1, BE 2, BK 3 */
static unsigned int b67_tx_ac(const struct sk_buff *skb)
{
	unsigned int ac = skb_get_queue_mapping(skb);

	return WARN_ON_ONCE(ac >= B67_TXQS) ? IEEE80211_AC_BE : ac;
}

/*
 * The queue of the frames of mac80211's access category @ac, of VO 0, VI 1,
 * BE 2 and BK 3: theirs are in the other order
 */
static unsigned int b67_ac_txq(unsigned int ac)
{
	return B67_TXQS - 1 - ac;
}

/* That of a TWT member's frames of it, in the order of the ACIs */
static unsigned int b67_twt_txq(unsigned int ac)
{
	static const u8 aci[IEEE80211_NUM_ACS] = {
		[IEEE80211_AC_BE] = 0, [IEEE80211_AC_BK] = 1,
		[IEEE80211_AC_VI] = 2, [IEEE80211_AC_VO] = 3,
	};

	return B67_TXQ_TWT + aci[ac];
}

static void b67_txq_free(struct b67_tx *tx)
{
	unsigned int i;

	for (i = 0; i < B67_TXQS_ALL; i++)
		kvfree(tx->q[i].meta);
}

struct b67_tx *b67_tx_alloc(struct b67_wl *wl,
			    struct ieee80211_hw *hw)
{
	struct device *cdev = &wl->core->dev;
	struct b67_tx *tx;
	unsigned int i, n;
	int err;

	/* 0x24 has the count to itself */
	BUILD_BUG_ON(B67_TXQ_MAX - 1 > FIELD_MAX(B67_TXH_COOKIE_COUNT));
	BUILD_BUG_ON(B67_TX_ROUTE_SHUT > U8_MAX);
	BUILD_BUG_ON(B67_DL_USERS_MAX > BITS_PER_LONG);
	tx = kzalloc(sizeof(*tx), GFP_KERNEL);
	if (!tx)
		return ERR_PTR(-ENOMEM);
	tx->wl = wl;
	tx->hw = hw;
	tx->cdev = cdev;
	tx->dma_dev = wl->core->dma_dev;
	spin_lock_init(&tx->lock);
	init_waitqueue_head(&tx->drained);
	err = dma_set_mask_and_coherent(tx->dma_dev, DMA_BIT_MASK(32));
	if (err) {
		dev_err(cdev, "no 32-bit DMA\n");
		goto err_free;
	}

	for (i = 0; i < B67_TX_QUEUES; i++) {
		tx->ring[i] = dma_alloc_coherent(tx->dma_dev, B67_TX_ALLOC,
						 &tx->ring_dma[i], GFP_KERNEL);
		if (!tx->ring[i]) {
			err = -ENOMEM;
			goto err_free;
		}
		if (!IS_ALIGNED(tx->ring_dma[i], B67_TX_ALLOC)) {
			dev_err(cdev, "TX rings at %pad: not aligned\n",
				&tx->ring_dma[i]);
			err = -EINVAL;
			goto err_free;
		}
	}
	for (i = 0; i < B67_TXQS_ALL; i++) {
		struct b67_txq *q = &tx->q[i];

		/*
		 * Those of users get frames only with DL OFDMA; those of TWT
		 * theirs at the first agreement (b67_tx_twt_alloc())
		 */
		if (i < B67_TXQ_USER ||
		    (i < B67_TXQ_TWT && b67_modparam_ax_dlofdma)) {
			q->meta = kvcalloc(B67_TXQ_METAS, sizeof(*q->meta),
					   GFP_KERNEL);
			if (!q->meta) {
				err = -ENOMEM;
				goto err_free;
			}
		}
		n = b67_tx_ring(b67_txq_sel(i));
		q->xmt = tx->ring[n];
		q->aqm = tx->ring[n] + B67_TX_AQM_RING;
		q->xmt_dma = lower_32_bits(tx->ring_dma[n]);
		q->aqm_dma = q->xmt_dma + B67_TX_AQM_RING;
	}
	for (i = 0; i < B67_STAS; i++)
		__skb_queue_head_init(&tx->held[i]);
	for (i = 0; i < B67_BSSES; i++) {
		__skb_queue_head_init(&tx->group_held[i]);
		__skb_queue_head_init(&tx->group_after[i]);
	}
	__skb_queue_head_init(&tx->group_out);
	__skb_queue_head_init(&tx->waiting);
	seqcount_spinlock_init(&tx->ul.seq, &tx->lock);
	if (b67_modparam_ax_ulofdma) {
		tx->ul.buf = dma_alloc_coherent(tx->dma_dev,
						B67_UL_BUFS *
						sizeof(*tx->ul.buf),
						&tx->ul.buf_dma, GFP_KERNEL);
		if (!tx->ul.buf) {
			err = -ENOMEM;
			goto err_free;
		}
	}
	return tx;

err_free:
	b67_tx_free(tx);
	return ERR_PTR(err);
}

/*
 * The data of the frames of the TWT member's queues, at the first Accept
 * (twt.c), with the mutex held; set with the lock held, with which the
 * statuses look at them (b67_txq_complete()), and kept to b67_tx_free().
 * Their frames come from the activation on (b67_tx_twt()), after this.
 */
int b67_tx_twt_alloc(struct b67_tx *tx)
{
	struct b67_tx_meta *meta[B67_TXQS_ALL - B67_TXQ_TWT];
	unsigned int i;

	if (tx->q[B67_TXQ_TWT].meta)
		return 0;
	for (i = 0; i < ARRAY_SIZE(meta); i++) {
		meta[i] = kvcalloc(B67_TXQ_METAS, sizeof(*meta[i]), GFP_KERNEL);
		if (!meta[i]) {
			while (i--)
				kvfree(meta[i]);
			return -ENOMEM;
		}
	}
	spin_lock_bh(&tx->lock);
	for (i = 0; i < ARRAY_SIZE(meta); i++)
		tx->q[B67_TXQ_TWT + i].meta = meta[i];
	spin_unlock_bh(&tx->lock);
	return 0;
}

/* Only once the core is in reset */
void b67_tx_free(struct b67_tx *tx)
{
	unsigned int i;

	if (!tx)
		return;
	if (tx->on)
		dev_err(tx->cdev, "TX DMA was not stopped\n");
	for (i = 0; i < B67_TX_QUEUES; i++)
		if (tx->ring[i])
			dma_free_coherent(tx->dma_dev, B67_TX_ALLOC,
					  tx->ring[i], tx->ring_dma[i]);
	if (tx->ul.buf)
		dma_free_coherent(tx->dma_dev,
				  B67_UL_BUFS * sizeof(*tx->ul.buf),
				  tx->ul.buf, tx->ul.buf_dma);
	b67_txq_free(tx);
	kfree(tx);
}

/*
 * The TX header's values on the 802.11ax cores, by the class of the frame: what
 * the stock driver writes. Open questions: what unk_24 has beside the slot of
 * the rate record (B67_TXH_RATE_SLOT); and the values of unicast data from the
 * slot with the fixed rate, which the stock driver has none of: it gets those of
 * group data here. A probe request or response has bit 0x1000 of the MAC TX
 * control and more than the header length in hdr_len, which is not known either.
 */
struct b67_txhdr_class {
	u16 mac_ctl_lo;
	u16 mac_ctl_hi;
	u16 unk_24;
	u8 toe;				/* The TX offload header's second byte */
	bool unk_24_slot;		/* unk_24 is the slot instead */
	bool eapol;			/* The slot word's bit of EAPOL, no TID */
};

static const struct b67_txhdr_class b67_txhdr_data = {
	.mac_ctl_lo	= B67_TXH_MAC_STMSDU | B67_TXH_MAC_ASEQ,
	.mac_ctl_hi	= B67_TXH_MAC_FIX_RATE,
	.unk_24		= 0x103F,
};

/* To a station that has a rate record; its slot is in unk_24 too */
static const struct b67_txhdr_class b67_txhdr_sta_data = {
	.mac_ctl_lo	= B67_TXH_MAC_STMSDU | B67_TXH_MAC_ASEQ,
	.mac_ctl_hi	= B67_TXH_MAC_RATES,
	.unk_24_slot	= true,
};

/* The same in a block ack session, be it alone or in an A-MPDU */
static const struct b67_txhdr_class b67_txhdr_sta_ampdu = {
	.mac_ctl_lo	= B67_TXH_MAC_STMSDU | B67_TXH_MAC_AGG |
			  B67_TXH_MAC_LFRM | B67_TXH_MAC_AMPDU,
	.mac_ctl_hi	= B67_TXH_MAC_RATES,
	.unk_24_slot	= true,
};

static const struct b67_txhdr_class b67_txhdr_eapol = {
	.mac_ctl_lo	= B67_TXH_MAC_STMSDU | B67_TXH_MAC_ASEQ,
	.mac_ctl_hi	= B67_TXH_MAC_RATES | B67_TXH_MAC_FIX_RATE,
	.unk_24		= 0x203F,
	.eapol		= true,
};

static const struct b67_txhdr_class b67_txhdr_mgmt = {
	.mac_ctl_lo	= B67_TXH_MAC_STMSDU | B67_TXH_MAC_ASEQ,
	.mac_ctl_hi	= B67_TXH_MAC_FIX_RATE,
	.unk_24		= 0x203F,
	.toe		= B67_TXH_TOE_MGMT,
};

/* As BARs, the only control frames seen */
static const struct b67_txhdr_class b67_txhdr_ctl = {
	.mac_ctl_lo	= B67_TXH_MAC_STMSDU,
	.mac_ctl_hi	= B67_TXH_MAC_FIX_RATE,
	.unk_24		= 0x203F,
	.toe		= B67_TXH_TOE_CTL,
};

/*
 * A PS-Poll, with ax_staps, as the stock driver's (sta-mode.md 6.2 "Stock
 * session 6d" [M]): MAC TX control 0x4280/0x0002, with bit 0x0200 too, whose
 * meaning is not known, and its AP's slot. Its offload byte is not known:
 * that of the BARs [I].
 */
static const struct b67_txhdr_class b67_txhdr_pspoll = {
	.mac_ctl_lo	= B67_TXH_MAC_STMSDU | B67_TXH_MAC_GROUP,
	.mac_ctl_hi	= B67_TXH_MAC_FIX_RATE,
	.unk_24		= 0x203F,
	.toe		= B67_TXH_TOE_CTL,
};

/* For tests, values other than those of the frame's class; -1 is the class's */
static int modparam_ax_txh_mac_lo = -1;
module_param_named(ax_txh_mac_lo, modparam_ax_txh_mac_lo, int, 0644);
MODULE_PARM_DESC(ax_txh_mac_lo,
		 "802.11ax TX header: MAC TX control, low (test)");

static int modparam_ax_txh_mac_hi = -1;
module_param_named(ax_txh_mac_hi, modparam_ax_txh_mac_hi, int, 0644);
MODULE_PARM_DESC(ax_txh_mac_hi,
		 "802.11ax TX header: MAC TX control, high (test)");

static ushort modparam_ax_txh_len_add = FCS_LEN;
module_param_named(ax_txh_len_add, modparam_ax_txh_len_add, ushort, 0644);
MODULE_PARM_DESC(ax_txh_len_add,
		 "802.11ax TX header: frame length less that of the MPDU (test)");

static int modparam_ax_txh_slot = -1;
module_param_named(ax_txh_slot, modparam_ax_txh_slot, int, 0644);
MODULE_PARM_DESC(ax_txh_slot, "802.11ax TX header: record slot (test)");

static int modparam_ax_txh_unk24 = -1;
module_param_named(ax_txh_unk24, modparam_ax_txh_unk24, int, 0644);
MODULE_PARM_DESC(ax_txh_unk24,
		 "802.11ax TX header: halfword 24, of unknown meaning (test)");

static int modparam_ax_txh_toe = -1;
module_param_named(ax_txh_toe, modparam_ax_txh_toe, int, 0644);
MODULE_PARM_DESC(ax_txh_toe,
		 "802.11ax TX header: second byte of the prefix (test)");

static int modparam_ax_txh_aqm_type = -1;
module_param_named(ax_txh_aqm_type, modparam_ax_txh_aqm_type, int, 0644);
MODULE_PARM_DESC(ax_txh_aqm_type,
		 "802.11ax AQM descriptor: the access class, -1 the frame's (test)");

/*
 * The access class of the frame, as the stock driver's (dma.md 6.1, records.md
 * 6, ofdma-dl.md 16.17.6): QoS data has its TID's, on any queue, before and in
 * a session; an ADDBA request and a BAR have their TID's, at which mac80211
 * sends them; other management frames VO and data without QoS BE, as on the
 * stock driver's 0x23 and 0x21. That is mac80211's AC of the frame.
 */
static unsigned int b67_tx_class(unsigned int ac)
{
	static const u8 classes[IEEE80211_NUM_ACS] = {
		[IEEE80211_AC_VO] = B67_AQM_CLASS_VO,
		[IEEE80211_AC_VI] = B67_AQM_CLASS_VI,
		[IEEE80211_AC_BE] = B67_AQM_CLASS_BE,
		[IEEE80211_AC_BK] = B67_AQM_CLASS_BK,
	};
	int class = READ_ONCE(modparam_ax_txh_aqm_type);

	return class >= 0 ? class : classes[ac];
}

/*
 * The skb starts with the 802.11 header. One for the hardware to encrypt has
 * the CCMP or GCMP header and no MIC, which the length counts, of @mic bytes:
 * of CCMP 8 (records.md 6 [M]) and of the others 16, which the MAC appends
 * whatever the length counts (FULL.md 7.108 [M]); counted as it is [I]. The key
 * is the slot's. @user is that of DL OFDMA whose queue it is on, or NULL.
 */
static void b67_txhdr_fill(struct b67_txhdr *txhdr, const struct sk_buff *skb,
			   u16 chanspec, u16 cookie, u8 slot, unsigned int flags,
			   unsigned int mic, const struct b67_dl_user *user)
{
	const struct ieee80211_hdr *wlhdr =
	    (const struct ieee80211_hdr *)skb->data;
	const struct b67_txhdr_class *cl = &b67_txhdr_data;
	unsigned int len = skb->len + modparam_ax_txh_len_add;
	u16 mac_lo, mac_hi, unk_24, slots = slot, seq = 0;
	u8 tid = 0;

	BUILD_BUG_ON(sizeof(struct b67_txhdr) != 36);

	if (ieee80211_is_mgmt(wlhdr->frame_control))
		cl = &b67_txhdr_mgmt;
	else if (b67_modparam_ax_staps &&
		 ieee80211_is_pspoll(wlhdr->frame_control))
		cl = &b67_txhdr_pspoll;
	else if (ieee80211_is_ctl(wlhdr->frame_control))
		cl = &b67_txhdr_ctl;
	else if (flags & B67_TXH_F_EAPOL)
		cl = &b67_txhdr_eapol;
	else if (flags & B67_TXH_F_AMPDU)
		cl = &b67_txhdr_sta_ampdu;
	else if (flags & B67_TXH_F_RATES)
		cl = &b67_txhdr_sta_data;

	mac_lo = cl->mac_ctl_lo;
	mac_hi = cl->mac_ctl_hi;
	unk_24 = cl->unk_24;
	if (cl->unk_24_slot)
		unk_24 = slot;
	if (flags & B67_TXH_F_MCAST)
		unk_24 = (unk_24 & ~B67_TXH_RATE_SLOT) |
			 (B67_TXH_SLOT_MCAST + b67_bss_idx(wlhdr->addr2));
	if (cl->eapol)
		slots |= B67_TXH_SLOT_EAPOL;
	if (flags & (B67_TXH_F_RATES | B67_TXH_F_EAPOL)) {
		/* The TID's number, which the header has */
		if (b67_is_qos_data(wlhdr->frame_control)) {
			mac_lo &= ~B67_TXH_MAC_ASEQ;
			seq = le16_to_cpu(wlhdr->seq_ctrl);
			tid = ieee80211_get_tid((void *)skb->data);
		}
	}
	/*
	 * The slot of QoS data has its TID too, in a session or not, as the
	 * stock driver's (ofdma-dl.md 16.16.4). EAPOL's has bits of its own.
	 */
	if (!cl->eapol)
		slots |= FIELD_PREP(B67_TXH_SLOT_TID, tid);
	if (FIELD_GET(B67_TXH_COOKIE_QUEUE, cookie) ==
	    B67_TXH_COOKIE_QUEUE_GROUP)
		mac_lo |= B67_TXH_MAC_GROUP;
	if (flags & B67_TXH_F_ACK)
		mac_lo |= B67_TXH_MAC_IACK;
	if (flags & B67_TXH_F_SVHT)
		mac_hi |= B67_TXH_MAC_SVHT;
	/* As the stock driver's QoS data there (ofdma-dl.md 16.2) */
	if (user)
		mac_hi |= user->mac_ctl_hi;
	if (flags & B67_TXH_F_CRYPT) {
		mac_lo |= B67_TXH_MAC_HWCRYPT;
		len += mic;
	}
	if (modparam_ax_txh_mac_lo >= 0)
		mac_lo = modparam_ax_txh_mac_lo;
	if (modparam_ax_txh_mac_hi >= 0)
		mac_hi = modparam_ax_txh_mac_hi;
	if (modparam_ax_txh_unk24 >= 0)
		unk_24 = modparam_ax_txh_unk24;

	memset(txhdr, 0, sizeof(*txhdr));
	txhdr->toe[0] = 0x02;
	txhdr->toe[1] = modparam_ax_txh_toe >= 0 ? modparam_ax_txh_toe :
						   cl->toe;
	if (flags & B67_TXH_F_EPOCH)
		txhdr->toe[2] = B67_TXH_TOE_EPOCH;
	txhdr->mac_ctl_lo = cpu_to_le16(mac_lo);
	txhdr->mac_ctl_hi = cpu_to_le16(mac_hi);
	if (user)
		txhdr->unk_06 = cpu_to_le16(user->unk_06);
	txhdr->chanspec = cpu_to_le16(chanspec);
	txhdr->cookie = cpu_to_le16(cookie);
	txhdr->seq = cpu_to_le16(seq);
	txhdr->frame_len = cpu_to_le16(len);
	txhdr->hdr_len = cpu_to_le16(ieee80211_hdrlen(wlhdr->frame_control));
	txhdr->slot = cpu_to_le16(modparam_ax_txh_slot >= 0 ?
				  modparam_ax_txh_slot : slots);
	txhdr->unk_24 = cpu_to_le16(unk_24);
}

/* That of a TWT member's frame, as the stock driver's: B67_TXH_MAC_TWT */
static void b67_txhdr_twt(struct b67_txhdr *txhdr, u16 sp)
{
	txhdr->mac_ctl_hi &= ~cpu_to_le16(B67_TXH_MAC_RATES);
	txhdr->mac_ctl_hi |= cpu_to_le16(B67_TXH_MAC_TWT);
	txhdr->twt_sp = cpu_to_le16(sp);
}

bool b67_tx_enabled(void)
{
	return modparam_ax_tx;
}

/*
 * Whether each buffer of the frame can have a descriptor as it is: a frame with
 * pages, or with more buffers, is copied into one.
 */
static bool b67_tx_pieces_ok(const struct sk_buff *skb)
{
	const struct sk_buff *frag;
	unsigned int n = 1;

	if (skb_shinfo(skb)->nr_frags)
		return false;
	skb_walk_frags(skb, frag)
		if (++n > B67_TX_PIECES || skb_is_nonlinear(frag) ||
		    !frag->len)
			return false;
	return true;
}

/* The buffers of the frame that are mapped, in their order */
static void b67_tx_unmap_pieces(struct b67_tx *tx,
				const struct b67_tx_meta *meta,
				const struct sk_buff *skb)
{
	const struct sk_buff *frag;
	unsigned int i = 1;

	if (!meta->pieces)
		return;
	dma_unmap_single(tx->dma_dev, meta->dma[0], skb_headlen(skb),
			 DMA_TO_DEVICE);
	skb_walk_frags(skb, frag) {
		if (i >= meta->pieces)
			break;
		dma_unmap_single(tx->dma_dev, meta->dma[i++], frag->len,
				 DMA_TO_DEVICE);
	}
}

/* Of a frame that b67_tx_pieces_ok() takes, which has the TX header */
static int b67_tx_map(struct b67_tx *tx, struct b67_tx_meta *meta,
		      const struct sk_buff *skb)
{
	const struct sk_buff *frag;
	dma_addr_t dma;

	meta->pieces = 0;
	dma = dma_map_single(tx->dma_dev, skb->data, skb_headlen(skb),
			     DMA_TO_DEVICE);
	if (dma_mapping_error(tx->dma_dev, dma))
		return -ENOMEM;
	meta->dma[meta->pieces++] = dma;
	skb_walk_frags(skb, frag) {
		dma = dma_map_single(tx->dma_dev, frag->data, frag->len,
				     DMA_TO_DEVICE);
		if (dma_mapping_error(tx->dma_dev, dma)) {
			b67_tx_unmap_pieces(tx, meta, skb);
			return -ENOMEM;
		}
		meta->dma[meta->pieces++] = dma;
	}
	return 0;
}

static void b67_tx_unmap(struct b67_tx *tx,
			 struct b67_tx_meta *meta)
{
	b67_tx_unmap_pieces(tx, meta, meta->skb);
	skb_pull(meta->skb, sizeof(struct b67_txhdr));
}

/*
 * A descriptor, and with @last its copy for debugfs, from the values: the ring
 * is not read back, as it is uncached
 */
static void b67_tx_desc(struct b67_dmadesc64 *d, __le32 *last, u32 ctl0,
			u32 ctl1, u32 addr)
{
	b67_dma_desc_fill(d, ctl0, ctl1, addr);
	if (last) {
		last[0] = cpu_to_le32(ctl0);
		last[1] = cpu_to_le32(ctl1);
		last[2] = cpu_to_le32(addr);
		last[3] = 0;
	}
}

static void b67_tx_log_post(struct b67_tx *tx, struct b67_txq *q,
			    const struct sk_buff *skb, u16 id)
{
	memcpy(tx->last_hdr, skb->data, sizeof(tx->last_hdr));
	if (tx->posts_logged >= modparam_ax_tx_log)
		return;
	tx->posts_logged++;
	/* Not the frame, which has addresses */
	dev_info(tx->cdev, "TX frame 0x%04x on queue 0x%02x, %u bytes: %*ph\n",
		 id, (unsigned int)FIELD_GET(B67_TXH_COOKIE_QUEUE, id),
		 skb->len, (int)sizeof(tx->last_hdr), tx->last_hdr);
}

/* What an AQM descriptor has of the frame's class, which has the TX header */
static u32 b67_tx_aqm_mark(const struct sk_buff *skb)
{
	const struct ieee80211_hdr *hdr =
		(const void *)&skb->data[sizeof(struct b67_txhdr)];

	if (!modparam_ax_tx_aqm)
		return 0;
	if (ieee80211_is_mgmt(hdr->frame_control))
		return B67_AQM_C1_MGMT;
	if (ieee80211_is_back_req(hdr->frame_control))
		return B67_AQM_C1_BAR;
	return 0;
}

/* The XMT descriptor of a buffer of the frame, the next one of the ring */
static void b67_tx_xmt(struct b67_txq *q, u16 *wr,
		       const struct b67_tx_meta *meta, unsigned int i,
		       unsigned int len, __le32 *last)
{
	u32 ctl0 = 0;

	if (!i)
		ctl0 |= B67_DMA64_DCTL0_FRAMESTART;
	if (i == meta->pieces - 1)
		ctl0 |= B67_DMA64_DCTL0_FRAMEEND;
	/* The stock driver's ring ends were not seen: as in the open hnddma */
	if (*wr == B67_XMT_SLOTS - 1)
		ctl0 |= B67_DMA64_DCTL0_DTABLEEND;
	b67_tx_desc(&q->xmt[*wr], last, ctl0, len, meta->dma[i]);
	*wr = (*wr + 1) % B67_XMT_SLOTS;
}

/*
 * The pointers of a queue's rings after its last frame, which tell the
 * hardware of all frames before it; with the lock held. The descriptors are in
 * memory before: the bus's write32 is writel(), whose barrier orders the
 * stores before it.
 */
static void b67_txq_ring(struct b67_tx *tx, unsigned int qi)
{
	struct b67_txq *q = &tx->q[qi];
	unsigned int queue = b67_txq_sel(qi);

	__clear_bit(qi, &tx->unrung);
	q->rung = qi >= B67_TXQ_USER && qi < B67_TXQ_TWT;
	if (tx->qsel != queue) {
		b67_write32(tx->wl, B67_MMIO_INDQSEL, queue);
		tx->qsel = queue;
	}
	b67_write32(tx->wl, B67_MMIO_XMT + B67_DMA64_TXINDEX,
		    q->xmt_dma + q->xmt_wr * sizeof(*q->xmt));
	b67_write32(tx->wl, B67_MMIO_AQM + B67_DMA64_TXINDEX,
		    q->aqm_dma + q->aqm_wr * sizeof(*q->aqm));
}

/* Those of the frames posted with B67_TX_F_MORE; with the lock held */
static void __b67_tx_ring(struct b67_tx *tx)
{
	unsigned int qi;

	if (!tx->on) {
		tx->unrung = 0;
		return;
	}
	for_each_set_bit(qi, &tx->unrung, B67_TXQS_ALL)
		b67_txq_ring(tx, qi);
}

/* At the end of a turn whose last frame was posted with B67_TX_F_MORE */
void b67_tx_kick(struct b67_tx *tx)
{
	/* Set by the pulls, which the caller's pull lock keeps out */
	if (!READ_ONCE(tx->unrung))
		return;
	spin_lock_bh(&tx->lock);
	__b67_tx_ring(tx);
	spin_unlock_bh(&tx->lock);
}

/*
 * Of a frame that is mapped: an XMT descriptor for each buffer, from the start
 * of the ring on after its end as in the open hnddma, and one AQM descriptor,
 * which has their count and the first one's address. The stock driver's had
 * one to four (dma.md 6.1). With @more the pointers are written after the
 * turn's last one, not now.
 */
static void b67_tx_post(struct b67_tx *tx, unsigned int qi,
			const struct sk_buff *skb, u16 id,
			unsigned int class, bool more)
{
	struct b67_txq *q = &tx->q[qi];
	struct b67_tx_meta *meta = b67_txq_meta(q, q->aqm_wr);
	u32 xmt = q->xmt_dma + q->xmt_wr * sizeof(*q->xmt);
	const struct sk_buff *frag;
	u16 wr = q->xmt_wr;
	unsigned int i = 0;
	u32 eot;

	/* The frames in flight of a queue never go around its rings */
	BUILD_BUG_ON(B67_TXQ_MAX * B67_TX_PIECES >= B67_XMT_SLOTS);
	BUILD_BUG_ON(B67_TXQ_MAX >= B67_AQM_SLOTS);
	/* Nor do the pulls fill it up (b67_txq_room()) */
	BUILD_BUG_ON(B67_TXQ_PULL_AMPDU >= B67_TXQ_MAX);
	BUILD_BUG_ON(B67_TXQS_ALL > BITS_PER_LONG);
	BUILD_BUG_ON(FIELD_MAX(B67_AQM_C0_NXMT) < B67_TX_PIECES);

	b67_tx_xmt(q, &wr, meta, i++, skb_headlen(skb), tx->last_desc[0]);
	skb_walk_frags(skb, frag)
		b67_tx_xmt(q, &wr, meta, i++, frag->len, NULL);
	eot = q->aqm_wr == B67_AQM_SLOTS - 1 ?
	      B67_DMA64_DCTL0_DTABLEEND : 0;
	b67_tx_desc(&q->aqm[q->aqm_wr], tx->last_desc[1],
		    B67_DMA64_DCTL0_FRAMESTART |
		    B67_DMA64_DCTL0_FRAMEEND | B67_DMA64_DCTL0_IRQ | eot |
		    FIELD_PREP(B67_AQM_C0_CLASS, class) |
		    FIELD_PREP(B67_AQM_C0_NXMT, meta->pieces) |
		    lower_16_bits(xmt),
		    B67_AQM_C1_UNK19 | b67_tx_aqm_mark(skb) |
		    (q->epoch ? B67_AQM_C1_EPOCH : 0) |
		    (skb->len - sizeof(struct b67_txhdr)),
		    lower_32_bits(meta->dma[0]) +
		    sizeof_field(struct b67_txhdr, toe));
	b67_tx_log_post(tx, q, skb, id);

	meta->id = id;

	q->xmt_wr = wr;
	q->aqm_wr = (q->aqm_wr + 1) % B67_AQM_SLOTS;
	q->posted++;
	if (more)
		__set_bit(qi, &tx->unrung);
	else
		b67_txq_ring(tx, qi);
}

/*
 * One frame of an event of UL OFDMA on 0x25 (ofdma-ul.md 9.2 step 1, 9.2.1
 * [M]), the record of the user @u, or with @zeros the one of zeros after it:
 * its XMT and AQM descriptors, at the next slots of 0x25's rings, then the
 * queue's pointers after them, as for a host frame. Its frame ID is of the
 * count of the other queues (tx.md 5.1), the TSF the one now. With the lock
 * held.
 */
static void b67_tx_ul_frame(struct b67_tx *tx, u16 chanspec, u16 event,
			    const struct b67_ul_user *u, bool zeros)
{
	struct b67_tx_ul *ul = &tx->ul;
	unsigned int ring = b67_tx_ring(B67_UL_QUEUE);
	struct b67_dmadesc64 *xmt = tx->ring[ring];
	struct b67_dmadesc64 *aqm = tx->ring[ring] + B67_TX_AQM_RING;
	u32 xmt_dma = lower_32_bits(tx->ring_dma[ring]);
	u32 aqm_dma = xmt_dma + B67_TX_AQM_RING;
	unsigned int b = ul->wr % B67_UL_BUFS;
	struct b67_ul_frame *f = &ul->buf[b];
	struct b67_ul_post *p = &ul->post[b];
	u32 addr = lower_32_bits(ul->buf_dma) + b * sizeof(*f);
	u32 desc = xmt_dma + ul->xmt_wr * sizeof(*xmt);
	u16 id, h10 = B67_UL_H10, h11;
	unsigned int i;

	id = FIELD_PREP(B67_TXH_COOKIE_QUEUE, B67_UL_QUEUE) |
	     FIELD_PREP(B67_TXH_COOKIE_COUNT, tx->id_counter);
	tx->id_counter = (tx->id_counter + 1) &
			 FIELD_MAX(B67_TXH_COOKIE_COUNT);
	tx->id_posts++;

	memset(f, 0, sizeof(*f));
	f->id = cpu_to_le16(id);
	f->unk_02 = cpu_to_le16(B67_UL_UNK_17AA);
	f->chanspec = cpu_to_le16(chanspec);
	f->tsf = cpu_to_le32(b67_read32(tx->wl, B67_MMIO_REV3PLUS_TSF_LOW));
	f->unk_1c = cpu_to_le16(B67_UL_HDR_UNK_1C);
	if (!zeros) {
		f->event = cpu_to_le16(event);
		for (i = 0; i < ARRAY_SIZE(b67_ul_rec_unk); i++)
			f->rec[b67_ul_rec_unk[i].h] =
				cpu_to_le16(b67_ul_rec_unk[i].val);
		f->rec[B67_UL_REC_INDEX] = cpu_to_le16(u->index);
		h11 = u->triggered ? B67_UL_H11_LATER : B67_UL_H11_FIRST;
		if (event == B67_UL_EVENT_UPDATE) {
			h10 = u->nss == 1 ? B67_UL_H10_UPDATE_1SS :
					    B67_UL_H10_UPDATE;
			h11 = B67_UL_H11_UPDATE;
		}
		f->rec[B67_UL_REC_H10] = cpu_to_le16(h10);
		f->rec[B67_UL_REC_H11] = cpu_to_le16(h11);
		f->rec[B67_UL_REC_H13] = cpu_to_le16(b67_ul_h13(u));
		f->rec[B67_UL_REC_H14] =
			cpu_to_le16(FIELD_PREP(B67_UL_H14_NSS, u->nss - 1) |
				    FIELD_PREP(B67_UL_H14_MCS, u->mcs));
		f->rec[B67_UL_REC_H21] = cpu_to_le16(u->rx_one ? 0 : B67_UL_H21);
	}

	/* The ring ends as b67_tx_xmt()'s and b67_tx_post()'s */
	b67_tx_desc(&xmt[ul->xmt_wr], NULL,
		    B67_DMA64_DCTL0_FRAMESTART | B67_DMA64_DCTL0_FRAMEEND |
		    (ul->xmt_wr == B67_XMT_SLOTS - 1 ?
		     B67_DMA64_DCTL0_DTABLEEND : 0),
		    sizeof(*f), addr);
	b67_tx_desc(&aqm[ul->aqm_wr], NULL,
		    B67_DMA64_DCTL0_FRAMESTART | B67_DMA64_DCTL0_FRAMEEND |
		    B67_DMA64_DCTL0_IRQ |
		    (ul->aqm_wr == B67_AQM_SLOTS - 1 ?
		     B67_DMA64_DCTL0_DTABLEEND : 0) |
		    FIELD_PREP(B67_AQM_C0_CLASS, B67_AQM_CLASS_BE) |
		    FIELD_PREP(B67_AQM_C0_NXMT, 1) | lower_16_bits(desc),
		    B67_AQM_C1_UNK19 | sizeof(f->rec),
		    addr + sizeof(f->prefix));
	ul->xmt_wr = (ul->xmt_wr + 1) % B67_XMT_SLOTS;
	ul->aqm_wr = (ul->aqm_wr + 1) % B67_AQM_SLOTS;
	p->id = id;
	p->event = event;
	p->index = u->index;
	p->zeros = zeros;
	p->trigs = ul->trig_statuses;
	ul->wr++;
	ul->posted++;

	/* Stock's selects the queue for each (9.2 step 1) */
	b67_write32(tx->wl, B67_MMIO_INDQSEL, B67_UL_QUEUE);
	tx->qsel = B67_UL_QUEUE;
	b67_write32(tx->wl, B67_MMIO_XMT + B67_DMA64_TXINDEX,
		    xmt_dma + ul->xmt_wr * sizeof(*xmt));
	b67_write32(tx->wl, B67_MMIO_AQM + B67_DMA64_TXINDEX,
		    aqm_dma + ul->aqm_wr * sizeof(*aqm));
}

/*
 * The frames of half an event of UL OFDMA (ofdma-ul.md 9.2 step 1 [M]): the
 * record of @u, which @event says is an admission or an eviction, then one of
 * zeros; or the one frame of the update of a user, with none of zeros (15.6
 * [M]). Their statuses come back within a millisecond, and none waits for
 * them (9.2.1); they are counted. Returns -ENETDOWN without the TX DMA, and
 * -EBUSY if the frames of the two events before are in flight still.
 */
int b67_tx_ul_post(struct b67_tx *tx, u16 chanspec, u16 event,
		   const struct b67_ul_user *u)
{
	bool zeros = event != B67_UL_EVENT_UPDATE;
	struct b67_tx_ul *ul = &tx->ul;
	int err = 0;

	spin_lock_bh(&tx->lock);
	if (!ul->buf || !tx->on) {
		err = -ENETDOWN;
	} else if (ul->wr - ul->rd > B67_UL_BUFS - 1 - zeros) {
		ul->busy++;
		err = -EBUSY;
	} else {
		b67_tx_ul_frame(tx, chanspec, event, u, false);
		if (zeros)
			b67_tx_ul_frame(tx, chanspec, event, u, true);
	}
	spin_unlock_bh(&tx->lock);
	return err;
}

/*
 * A slot's station is a user of UL OFDMA, or not: the statuses of its
 * triggers are kept from its admission to its eviction
 */
void b67_tx_ul_user(struct b67_tx *tx, u8 slot, bool on)
{
	spin_lock_bh(&tx->lock);
	if (on)
		__set_bit(slot, tx->ul.users);
	else
		__clear_bit(slot, tx->ul.users);
	spin_unlock_bh(&tx->lock);
}

/*
 * Of the slot's station, the latest status of a trigger that it had, of those
 * kept, whose UL Length is @len; with @len < 0 the latest of all. Without the
 * lock, as the RX path reads it. Returns how many statuses of its triggers
 * there were since it joined, or 0 if none is found.
 */
unsigned int b67_tx_ul_trig(struct b67_tx *tx, u8 slot, int len,
			    struct b67_ul_trig *trig)
{
	const struct b67_tx_ul *ul = &tx->ul;
	unsigned int seq, n, i, found;

	do {
		seq = read_seqcount_begin(&ul->seq);
		n = ul->trig_n[slot];
		found = 0;
		for (i = n; i && n - i < B67_UL_TRIGS; i--) {
			const struct b67_ul_trig *t =
				&ul->trig[slot][(i - 1) % B67_UL_TRIGS];

			if (len < 0 ||
			    FIELD_GET(B67_TRIG_CI_UL_LENGTH, t->ci) == len) {
				*trig = *t;
				found = n;
				break;
			}
		}
	} while (read_seqcount_retry(&ul->seq, seq));
	return found;
}

/* With the lock held */
static void b67_tx_ul_clear(struct b67_tx *tx, u8 slot)
{
	__clear_bit(slot, tx->ul.users);
	write_seqcount_begin(&tx->ul.seq);
	memset(tx->ul.trig[slot], 0, sizeof(tx->ul.trig[slot]));
	tx->ul.trig_n[slot] = 0;
	write_seqcount_end(&tx->ul.seq);
	tx->ul.trig_mpdus[slot] = 0;
	tx->ul.trig_nulls[slot] = 0;
}

static unsigned int b67_txq_len(const struct b67_txq *q)
{
	return (q->aqm_wr - q->aqm_rd) & (B67_AQM_SLOTS - 1);
}

/*
 * The chanspec that frames may go out on, 0 for none. They go out on one that
 * the PHY is on and calibrated for: the check is under the same lock as the
 * posting, and the caller closes it before it moves the PHY.
 */
void b67_tx_allow(struct b67_tx *tx, u16 chanspec)
{
	spin_lock_bh(&tx->lock);
	tx->allowed = chanspec;
	tx->refusal_logged = false;
	spin_unlock_bh(&tx->lock);
}

/*
 * The chanspec of a visit that mac80211's off-channel frames may go out on,
 * with B67_TX_F_VISIT, or 0 for none: as b67_tx_allow(), once the PHY is on
 * it and has the visit's TX power and fixed-rate record, and closed before
 * the PHY moves. It has the calibration of the chanspec before, as stock's
 * (phy/calibration.md 8, phy/channels.md E5). Only frames on a visit have
 * the flag.
 */
void b67_tx_visit(struct b67_tx *tx, u16 chanspec)
{
	spin_lock_bh(&tx->lock);
	tx->visit = chanspec;
	spin_unlock_bh(&tx->lock);
}

/*
 * For a switch of the channel: none may go out until b67_tx_unpause(), and
 * frames are not refused for it. Those of mac80211's TX queues stay in them;
 * others wait, in turn, up to B67_TX_WAITING of them (b67_tx_frame()).
 */
void b67_tx_pause(struct b67_tx *tx)
{
	spin_lock_bh(&tx->lock);
	tx->allowed = 0;
	tx->paused = true;
	tx->refusal_logged = false;
	spin_unlock_bh(&tx->lock);
}

void b67_tx_unpause(struct b67_tx *tx)
{
	spin_lock_bh(&tx->lock);
	tx->paused = false;
	WRITE_ONCE(tx->breaks, tx->breaks + 1);
	spin_unlock_bh(&tx->lock);
}

/* The pauses that ended and the stops so far, without the lock */
u32 b67_tx_breaks(const struct b67_tx *tx)
{
	return READ_ONCE(tx->breaks);
}

/*
 * Whether frames wait. Without the lock: one that begins to wait meanwhile goes
 * at the next status, which its full queue or a frame before it waits for, or
 * at the end of the pause.
 */
bool b67_tx_waits(const struct b67_tx *tx)
{
	return READ_ONCE(tx->waits);
}

/* The next one, or NULL: then new ones no longer go after them */
struct sk_buff *b67_tx_waited(struct b67_tx *tx)
{
	struct sk_buff *skb;

	spin_lock_bh(&tx->lock);
	skb = __skb_dequeue(&tx->waiting);
	if (!skb)
		tx->waits = false;
	spin_unlock_bh(&tx->lock);
	return skb;
}

/*
 * Whether the next frame of a queue whose count is the shared one would have the
 * frame ID of one in flight there: the count has gone around since its oldest
 */
static bool b67_txq_ids_spent(const struct b67_tx *tx,
			      const struct b67_txq *q)
{
	return q != &tx->q[B67_TXQ_GROUP] && b67_txq_len(q) &&
	       tx->id_posts - b67_txq_meta(q, q->aqm_rd)->post >
	       FIELD_MAX(B67_TXH_COOKIE_COUNT);
}

/*
 * Whether a queue takes a frame of mac80211's TX queues; with the lock held.
 * A user's queue that was rung takes no more until a status of its own,
 * then all that waited, as the stock driver posts once per status under
 * load (ofdma-dl.md 16.16.2). The microcode ends an HE MU PPDU with the
 * shorter user's frames (16.17.4): a user fed each frame as it came had one
 * or two as each PPDU began, and cut it short for the other. Held, its
 * queue is empty more often, and the other user goes alone. A queue with
 * none in flight has had the status of its last one.
 */
static bool b67_txq_room(const struct b67_tx *tx,
			 const struct b67_txq *q)
{
	unsigned int pull = q->run.on ? B67_TXQ_PULL_AMPDU : B67_TXQ_PULL;

	return !tx->paused && !b67_txq_ids_spent(tx, q) &&
	       b67_txq_len(q) < pull && !q->rung;
}

/*
 * Whether the access category's queue takes a frame of mac80211's TX queues; of
 * BE, or a queue of a user in use: __b67_tx_sta_room() says which. With the
 * lock held.
 */
static bool __b67_tx_room(struct b67_tx *tx, unsigned int ac)
{
	unsigned int i;
	bool room;

	room = b67_txq_room(tx, &tx->q[b67_ac_txq(ac)]);
	for (i = 0; ac == IEEE80211_AC_BE && i < B67_DL_USERS_MAX; i++)
		if (tx->users & BIT(i))
			room |= b67_txq_room(tx, &tx->q[B67_TXQ_USER + i]);
	return room;
}

bool b67_tx_room(struct b67_tx *tx, unsigned int ac)
{
	bool room;

	spin_lock_bh(&tx->lock);
	room = __b67_tx_room(tx, ac);
	spin_unlock_bh(&tx->lock);
	return room;
}

/*
 * After __b67_tx_room(): whether the queue of the station's frames of BE takes
 * one, or with @sta NULL that of the access category. Not while it switches.
 * With no queue of a user in use it is the one that has room. A TWT member has
 * one for each access category (b67_twt_txq()). With the lock held.
 */
static bool __b67_tx_sta_room(struct b67_tx *tx, unsigned int ac,
			      const struct b67_sta *sta)
{
	unsigned int qi = b67_ac_txq(ac);

	if (sta && test_bit(sta->slot, tx->twt))
		return b67_txq_room(tx, &tx->q[b67_twt_txq(ac)]);
	if (ac != IEEE80211_AC_BE)
		return true;
	if (sta && (test_bit(sta->slot, tx->switching) ||
		    tx->route[sta->slot] == B67_TX_ROUTE_SHUT))
		return false;
	if (sta && tx->route[sta->slot] != qi)
		return b67_txq_room(tx, &tx->q[tx->route[sta->slot]]);
	if (tx->users)
		return b67_txq_room(tx, &tx->q[qi]);
	return true;
}

/* Frames posted that have no status yet, of the queues of B67_TX_WAIT_* */
static unsigned int b67_tx_posted(struct b67_tx *tx, int queues)
{
	unsigned int i, n = 0;

	spin_lock_bh(&tx->lock);
	for (i = 0; i < B67_TXQS_ALL; i++) {
		if (queues == B67_TX_WAIT_UNICAST && i == B67_TXQ_GROUP)
			continue;
		if (queues == B67_TX_WAIT_GROUP && i != B67_TXQ_GROUP)
			continue;
		n += b67_txq_len(&tx->q[i]);
	}
	spin_unlock_bh(&tx->lock);
	return n;
}

bool b67_tx_pending(struct b67_tx *tx)
{
	return b67_tx_posted(tx, B67_TX_WAIT_ALL);
}

/*
 * Whether a queue with frames in flight takes no more until a status of its
 * own. If that of its last frame was lost, none comes: only the status of a
 * later frame makes up for one (b67_tx_handle()). 0x24 gets no group data that
 * mac80211 sends at once while it has some of the BSS (b67_tx_frame()), and
 * with no station that dozes there is no other.
 */
static bool b67_txq_waits(const struct b67_tx *tx, const struct b67_txq *q)
{
	if (q == &tx->q[B67_TXQ_GROUP])
		return b67_txq_len(q);
	return b67_txq_ids_spent(tx, q);
}

/*
 * A sample of the TX-stall watchdog (b67_tx_watch()): the TX statuses read
 * since the up, the frames posted that have none yet, of all queues but the
 * group queue 0x24, whose frames wait for a DTIM, and those of TWT members,
 * which wait for a service period; and the pause of a switch.
 * Held frames are not in the rings: they wait for their station, not for the
 * hardware. Then the longest of the queues that wait for a status of their own
 * (b67_txq_waits()), in samples in which frames could go out; those of 0x24 go
 * while there are @beacons.
 */
void b67_tx_progress(struct b67_tx *tx, bool beacons,
		     struct b67_tx_progress *p)
{
	struct b67_txq *q;
	unsigned int i;
	bool group;

	p->posted = 0;
	p->still = 0;
	p->group_still = 0;
	spin_lock_bh(&tx->lock);
	p->status = tx->status;
	p->paused = tx->paused;
	for (i = 0; i < B67_TXQS_ALL; i++) {
		q = &tx->q[i];
		group = i == B67_TXQ_GROUP;
		if (!group && i < B67_TXQ_TWT)
			p->posted += b67_txq_len(q);
		if (q->done != q->seen || !b67_txq_waits(tx, q))
			q->still = 0;
		else if (tx->allowed && (!group || beacons))
			q->still++;
		q->seen = q->done;
		if (group)
			p->group_still = q->still;
		else
			p->still = max(p->still, q->still);
	}
	spin_unlock_bh(&tx->lock);
}

/*
 * The counts of a slot are read without the lock: each is what it was at some
 * time, as it would be with the lock, and their callers look again for a newer
 * one. Those of a slot:
 */
unsigned int b67_tx_slot_pending(struct b67_tx *tx, u8 slot)
{
	return READ_ONCE(tx->slot_pending[slot]);
}

/*
 * Whether a station's slot has frames in flight, with the lock held: then the
 * status that leaves it none queues the station jobs' rates again
 * (b67_ap_rates()), with the link record that waits for them
 * (__b67_sta_link_user())
 */
bool __b67_tx_link_wait(struct b67_tx *tx, u8 slot)
{
	bool wait = tx->slot_pending[slot];

	if (wait)
		__set_bit(slot, tx->link_wait);
	return wait;
}

bool b67_tx_link_wait(struct b67_tx *tx, u8 slot)
{
	bool wait;

	spin_lock_bh(&tx->lock);
	wait = __b67_tx_link_wait(tx, slot);
	spin_unlock_bh(&tx->lock);
	return wait;
}

/*
 * The TX lock, with BHs off: while it is taken, no frame is posted and no
 * status is taken. Not to sleep with it.
 */
void b67_tx_lock(struct b67_tx *tx)
{
	spin_lock_bh(&tx->lock);
}

void b67_tx_unlock(struct b67_tx *tx)
{
	spin_unlock_bh(&tx->lock);
}

/*
 * Those of a station's slot that answer its PS-Poll or trigger: they are to go
 * out while it dozes, so the PMQ's word does not name it meanwhile
 * (b67_pmq_update())
 */
unsigned int b67_tx_slot_ps(struct b67_tx *tx, u8 slot)
{
	if (slot >= B67_STAS)
		return 0;
	return READ_ONCE(tx->ps_pending[slot]);
}

/* Those that the hardware encrypts */
unsigned int b67_tx_key_pending(struct b67_tx *tx, u8 slot)
{
	return READ_ONCE(tx->key_pending[slot]);
}

/* Those in a session */
unsigned int b67_tx_tid_pending(struct b67_tx *tx, u8 slot, u8 tid)
{
	const struct b67_tx_meta *meta;
	const struct b67_txq *q;
	struct ieee80211_hdr *hdr;
	unsigned int i, j, n = 0;

	spin_lock_bh(&tx->lock);
	for (i = 0; i < B67_TXQS_ALL; i++) {
		q = &tx->q[i];
		for (j = 0; j < b67_txq_len(q); j++) {
			meta = b67_txq_meta(q, q->aqm_rd + j);
			if (!meta->ampdu || meta->slot != slot)
				continue;
			hdr = (void *)(meta->skb->data +
				       sizeof(struct b67_txhdr));
			n += ieee80211_get_tid(hdr) == tid;
		}
	}
	spin_unlock_bh(&tx->lock);
	return n;
}

static unsigned int b67_tx_left(struct b67_tx *tx, int slot, int tid)
{
	if (slot == B67_TX_WAIT_KEY)
		return b67_tx_key_pending(tx, B67_TXH_SLOT_SELF);
	if (slot < 0)
		return b67_tx_posted(tx, slot);
	if (tid < 0)
		return b67_tx_slot_pending(tx, slot);
	return b67_tx_tid_pending(tx, slot, tid);
}

/*
 * Until the frames posted of a slot (of a session of the slot with @tid >= 0),
 * or those of the queues of B67_TX_WAIT_*, have their status, for at most
 * @timeout jiffies: each batch of TX status wakes those that wait, as ath11k's
 * flush waits for its count of frames. Returns those left. Not with the
 * mutex: the interrupt thread may wait for it before it posts the held frames
 * again.
 */
unsigned int b67_tx_wait(struct b67_tx *tx, int slot, int tid,
			 unsigned long timeout)
{
	might_sleep();
	wait_event_timeout(tx->drained, !b67_tx_left(tx, slot, tid), timeout);
	return b67_tx_left(tx, slot, tid);
}

/*
 * Whether MPDUs of a station's sessions of the access category are in flight,
 * whose TX status is to come, and in @done how many had theirs. Not of a TWT
 * member: theirs may wait for its next service period. With the pull lock but
 * without the TX lock: a status that comes meanwhile is followed by a round
 * (b67_tx_poll()), which waits for the pull lock and looks again.
 */
bool b67_tx_flight(struct b67_tx *tx, u8 slot, unsigned int ac, u32 *done)
{
	*done = READ_ONCE(tx->flight[slot][ac].done);
	return READ_ONCE(tx->flight[slot][ac].posted) != *done &&
	       !test_bit(slot, tx->twt);
}

/*
 * Whether a station has as many frames in flight as it may while mac80211
 * knows no rate of it; with the lock held
 */
static bool __b67_tx_unrated(const struct b67_tx *tx,
			     const struct b67_sta *sta)
{
	return !READ_ONCE(sta->rated) &&
	       tx->slot_pending[sta->slot] >= B67_TX_UNRATED;
}

/* b67_tx_admit() with the lock held */
static bool __b67_tx_admit(struct b67_tx *tx, unsigned int ac,
			   struct b67_sta *sta, enum b67_turn *end)
{
	if (sta && test_bit(sta->slot, tx->held_first))
		*end = B67_TURN_HELD;
	else if (!__b67_tx_room(tx, ac))
		*end = B67_TURN_ROOM;
	else if (!__b67_tx_sta_room(tx, ac, sta) ||
		 (sta && __b67_tx_unrated(tx, sta)))
		*end = B67_TURN_FULL;
	else
		return true;
	/* The turn ends: its frames go */
	__b67_tx_ring(tx);
	return false;
}

/*
 * Whether the next frame of a turn of a station's TX queue goes, in one look
 * under the lock: not if some of the station's came back and go first, also in
 * the middle of the turn (B67_TURN_HELD); nor without room for the access
 * category (B67_TURN_ROOM), nor without it for the station (B67_TURN_FULL): on
 * its queue, or for more frames while mac80211 knows no rate of it. @end says
 * which when it does not. The first one begins the turn. After a frame that was
 * posted with B67_TX_F_LOOK, the look is the one that b67_tx_frame() had in its
 * hold of the lock: what makes room after it, as a TX status, is followed by a
 * round of its own. With the pull lock held.
 */
bool b67_tx_admit(struct b67_tx *tx, unsigned int ac, struct b67_sta *sta,
		  bool first, enum b67_turn *end)
{
	bool admit;

	if (tx->turn.looked) {
		tx->turn.looked = false;
		*end = tx->turn.end;
		return tx->turn.admit;
	}
	/* Its frames look up the rates again */
	if (first)
		tx->turn.rc = NULL;
	tx->turn.ac = ac;
	spin_lock_bh(&tx->lock);
	admit = __b67_tx_admit(tx, ac, sta, end);
	spin_unlock_bh(&tx->lock);
	return admit;
}

/* A station gets a slot: its frames differ from those of the one before */
void b67_tx_join(struct b67_tx *tx, struct b67_sta *sta)
{
	spin_lock_bh(&tx->lock);
	sta->gen = tx->gen[sta->slot];
	if (tx->ul.buf)
		b67_tx_ul_clear(tx, sta->slot);
	spin_unlock_bh(&tx->lock);
}

/*
 * The data of a member of a TWT agreement (twt.c), but its EAPOL frames, and
 * the frames of its block ack sessions on the members' queues from the
 * activation (@on) to the teardown, as stock's (mac/sr-twt.md 3.11.6 [M]). The
 * microcode holds them to the service period's start and sends back with reason
 * 13 those left at its end (b67_txq_complete()).
 */
void b67_tx_twt(struct b67_tx *tx, u8 slot, bool on)
{
	spin_lock_bh(&tx->lock);
	__assign_bit(slot, tx->twt, on);
	spin_unlock_bh(&tx->lock);
}

/*
 * The number of a member's service period that opens, which the TX headers of
 * its frames posted from now on have, those posted again too; with the lock, as
 * a frame may be on its way. It is of agreement @of (twt.c), which those that
 * come back with reason 13 are counted for until the next one opens.
 */
void b67_tx_twt_sp(struct b67_tx *tx, u8 slot, u8 of, u16 sp)
{
	spin_lock_bh(&tx->lock);
	tx->twt_sp[slot] = sp;
	tx->twt_of[slot] = of;
	spin_unlock_bh(&tx->lock);
}

/* The frames back with reason 13 of agreement @of, and of those before it */
unsigned int b67_tx_twt_back(const struct b67_tx *tx, u8 of)
{
	return READ_ONCE(tx->twt_back[of]);
}

/*
 * Whether a frame of a block ack session of mac80211's, whose TID's class is
 * @ac then: stock's go on the queue of the TID (mac/sr-twt.md 3.11.6 [M], of a
 * DELBA [I]). mac80211 sends a BAR and an ADDBA request at that class, but a
 * response and a DELBA at VO. One that it has encrypted can't be told from
 * other action frames: those go as they are.
 */
static bool b67_tx_of_ba(const struct sk_buff *skb, unsigned int *ac)
{
	static const u8 acs[IEEE80211_NUM_UPS] = {
		IEEE80211_AC_BE, IEEE80211_AC_BK, IEEE80211_AC_BK,
		IEEE80211_AC_BE, IEEE80211_AC_VI, IEEE80211_AC_VI,
		IEEE80211_AC_VO, IEEE80211_AC_VO,
	};
	const struct ieee80211_hdr *hdr = (void *)skb->data;
	const unsigned int len = sizeof(struct ieee80211_hdr_3addr);
	const u8 *body = skb->data + len;
	unsigned int at;
	u16 params, tid;

	if (ieee80211_is_back_req(hdr->frame_control))
		return true;
	if (!ieee80211_is_action(hdr->frame_control) ||
	    ieee80211_has_protected(hdr->frame_control) ||
	    skb_headlen(skb) < len + 2 || body[0] != WLAN_CATEGORY_BACK)
		return false;
	/* The word with the TID: after the token, and of a response its status */
	if (body[1] == WLAN_ACTION_ADDBA_REQ)
		at = 3;
	else if (body[1] == WLAN_ACTION_ADDBA_RESP)
		at = 5;
	else if (body[1] == WLAN_ACTION_DELBA)
		at = 2;
	else
		return false;
	if (skb_headlen(skb) < len + at + sizeof(params))
		return false;
	params = get_unaligned_le16(body + at);
	if (body[1] == WLAN_ACTION_DELBA)
		tid = FIELD_GET(IEEE80211_DELBA_PARAM_TID_MASK, params);
	else
		tid = FIELD_GET(IEEE80211_ADDBA_PARAM_TID_MASK, params);
	*ac = acs[tid % IEEE80211_NUM_UPS];
	return true;
}

/* Whether a station's frames go on the queue of a user */
static bool b67_tx_on_user(const struct b67_tx *tx, u8 slot)
{
	return tx->route[slot] >= B67_TXQ_USER &&
	       tx->route[slot] < B67_TXQ_TWT;
}

/* The queues of users that stations' frames go on */
static void b67_tx_users(struct b67_tx *tx)
{
	unsigned int i;

	tx->users = 0;
	for (i = 0; i < B67_STAS; i++)
		if (b67_tx_on_user(tx, i))
			tx->users |= BIT(tx->route[i] - B67_TXQ_USER);
}

/*
 * One leaves it: from here on none of its frames is posted, or held. Those of
 * the next one go on 0x21 first.
 */
void b67_tx_leave(struct b67_tx *tx, u8 slot)
{
	spin_lock_bh(&tx->lock);
	tx->gen[slot]++;
	tx->route[slot] = B67_TXQ_BE;
	__clear_bit(slot, tx->switching);
	b67_tx_users(tx);
	spin_unlock_bh(&tx->lock);
	b67_tx_drop(tx, slot);
}

/*
 * The station in a slot, for its TX status, while it has records. It is
 * cleared before mac80211's RCU wait of the station's removal
 * (b67_op_sta_pre_rcu_remove()): a delivery reads it without the lock, in its
 * RCU read section, and the station's generation with it (b67_tx_cb_sta()).
 */
void b67_tx_sta(struct b67_tx *tx, u8 slot, struct b67_sta *sta)
{
	spin_lock_bh(&tx->lock);
	/* After its generation (b67_tx_join()), which the delivery reads */
	smp_store_release(&tx->sta[slot], sta);
	spin_unlock_bh(&tx->lock);
}

/*
 * DL OFDMA (ofdma-dl.md 16.12, 16.14 Q10): a station's frames that
 * b67_tx_frame() routes go on the queue of its user while it is one; before
 * and after, those of its sessions of BE go on 0x21 and the others on their
 * own. A switch waits for those in flight on the queue that it leaves: from
 * b67_tx_switch() on none of its frames of BE is taken from mac80211's TX
 * queues, then b67_tx_shut() keeps those of its sessions from any queue
 * while there are none, and b67_tx_switched() gives the new one. Others that
 * come before the shut, as those posted again, go on the old one, and the
 * others than those of its sessions on their own while it is shut.
 */
void b67_tx_switch(struct b67_tx *tx, u8 slot)
{
	spin_lock_bh(&tx->lock);
	__set_bit(slot, tx->switching);
	spin_unlock_bh(&tx->lock);
}

/*
 * Of all the stations, or of none: returns whether they are shut, which they
 * are if none of theirs is in flight, or anyway with @force
 */
bool b67_tx_shut(struct b67_tx *tx, const u8 *slots, unsigned int n,
		 bool force)
{
	unsigned int i;
	bool shut = true;

	spin_lock_bh(&tx->lock);
	for (i = 0; i < n && !force; i++)
		shut &= !tx->routed[slots[i]];
	for (i = 0; i < n && shut; i++)
		tx->route[slots[i]] = B67_TX_ROUTE_SHUT;
	spin_unlock_bh(&tx->lock);
	return shut;
}

/* To the queue of a user of a layout, or with @layout NULL to 0x21 */
void b67_tx_switched(struct b67_tx *tx, u8 slot,
		     const struct b67_dl_layout *layout,
		     unsigned int user)
{
	const struct b67_dl_user *u = layout ? &layout->user[user] : NULL;
	unsigned int qi = u ? b67_txq_of(u->txq) : B67_TXQ_BE;

	if (WARN_ON_ONCE(qi != B67_TXQ_BE && qi < B67_TXQ_USER))
		qi = B67_TXQ_BE;
	spin_lock_bh(&tx->lock);
	tx->route[slot] = qi;
	if (qi >= B67_TXQ_USER && qi < B67_TXQ_TWT) {
		tx->q[qi].dl = u;
		tx->q[qi].layout = layout;
	}
	__clear_bit(slot, tx->switching);
	b67_tx_users(tx);
	spin_unlock_bh(&tx->lock);
}

/* The layout of a number of users at a chanspec's band and width, or NULL */
const struct b67_dl_layout *b67_tx_layout(u16 chanspec,
					  unsigned int users)
{
	unsigned int bw = FIELD_GET(B67_CHANSPEC_BW, chanspec), i;

	for (i = 0; i < ARRAY_SIZE(b67_dl_layouts); i++)
		if (b67_dl_layouts[i].band == (chanspec & B67_CHANSPEC_BAND) &&
		    b67_dl_layouts[i].bw == bw &&
		    b67_dl_layouts[i].users == users)
			return &b67_dl_layouts[i];
	return NULL;
}

/* Frames for the hardware to encrypt need a key of the slot */
void b67_tx_key(struct b67_tx *tx, u8 slot,
		struct ieee80211_key_conf *key)
{
	spin_lock_bh(&tx->lock);
	tx->key[slot] = key;
	spin_unlock_bh(&tx->lock);
}

/* Those of group frames, the key of the BSS of index BSS, or none */
void b67_tx_key_group(struct b67_tx *tx, u8 bss,
		      struct ieee80211_key_conf *key)
{
	spin_lock_bh(&tx->lock);
	tx->key[B67_TXH_SLOT_SELF] = key;
	tx->key_bss = bss;
	spin_unlock_bh(&tx->lock);
}

/* Each of the frames posted, or freed */
static void b67_tx_frames(struct b67_tx *tx, struct sk_buff_head *frames)
{
	struct sk_buff *skb;

	while ((skb = __skb_dequeue(frames)))
		if (b67_tx_frame(tx, skb, READ_ONCE(tx->allowed), NULL, 0))
			ieee80211_free_txskb(tx->hw, skb);
}

/*
 * Group data that has waited behind others (b67_tx_frame()) and is to go now,
 * with the lock held. mac80211 gave most of it for at once, as no station of
 * its BSS dozed: if one does by now, it hears it after a DTIM alone.
 */
static void b67_tx_group_late(struct b67_tx *tx, struct sk_buff_head *frames)
{
	unsigned long dozes = 0;
	const struct b67_sta *s;
	struct sk_buff *skb;
	unsigned int slot;

	/* Written with the mutex held: a state a moment old will do here */
	for (slot = 0; slot < B67_STAS; slot++) {
		s = tx->sta[slot];
		if (s && s->bss && test_bit(slot, tx->wl->ap.dozing))
			dozes |= BIT(s->bss->idx);
	}
	skb_queue_walk(frames, skb)
		if (dozes & BIT(b67_bss_idx(((struct ieee80211_hdr *)
					     skb->data)->addr2)))
			IEEE80211_SKB_CB(skb)->flags |=
				IEEE80211_TX_CTL_SEND_AFTER_DTIM;
}

/*
 * The group frames of BSS index BSS for the hardware to encrypt wait from now
 * on (ON), as those behind 0x24's (b67_tx_frame()), while the ones in flight go
 * out with the key that they were posted for; or no longer: they are posted,
 * with the key of now
 */
void b67_tx_key_wait(struct b67_tx *tx, u8 bss, bool on)
{
	struct sk_buff_head frames;

	__skb_queue_head_init(&frames);
	spin_lock_bh(&tx->lock);
	tx->key_wait = on;
	if (!on) {
		skb_queue_splice_init(&tx->group_after[bss], &frames);
		b67_tx_group_late(tx, &frames);
	}
	spin_unlock_bh(&tx->lock);
	b67_tx_frames(tx, &frames);
}

/* No more frames with keys. Returns whether there are some in flight. */
bool b67_tx_keys_off(struct b67_tx *tx)
{
	unsigned int i, n = 0;

	spin_lock_bh(&tx->lock);
	memset(tx->key, 0, sizeof(tx->key));
	for (i = 0; i < B67_SLOTS; i++)
		n += tx->key_pending[i];
	spin_unlock_bh(&tx->lock);
	return n;
}

/* How many group frames of a BSS wait for a DTIM, and the last one's ID */
unsigned int b67_tx_group(struct b67_tx *tx, u8 bss, u16 *id)
{
	unsigned int waiting;

	spin_lock_bh(&tx->lock);
	waiting = tx->group_pending[bss];
	*id = tx->group_id[bss];
	spin_unlock_bh(&tx->lock);
	return waiting;
}

/*
 * The group frames for after a DTIM (IEEE80211_TX_CTL_SEND_AFTER_DTIM) of BSS
 * index BSS are held by the host from now on (ON), not posted on queue 0x24,
 * until b67_tx_group_release(); or not. Those held are dropped either way,
 * and those that wait behind 0x24's: at a BSS's start there are none, at its
 * end they have no DTIM beacon left.
 */
void b67_tx_group_hold(struct b67_tx *tx, u8 bss, bool on)
{
	struct sk_buff_head drop;

	__skb_queue_head_init(&drop);
	spin_lock_bh(&tx->lock);
	if (on)
		tx->group_hold |= BIT(bss);
	else
		tx->group_hold &= ~BIT(bss);
	skb_queue_splice_init(&tx->group_held[bss], &drop);
	skb_queue_splice_tail_init(&tx->group_after[bss], &drop);
	spin_unlock_bh(&tx->lock);
	ieee80211_purge_tx_queue(tx->hw, &drop);
}

/* Of BSS index BSS, the group frames that the host holds */
unsigned int b67_tx_group_held(struct b67_tx *tx, u8 bss)
{
	unsigned int n;

	spin_lock_bh(&tx->lock);
	n = skb_queue_len(&tx->group_held[bss]);
	spin_unlock_bh(&tx->lock);
	return n;
}

/*
 * The group frames that the host holds of BSS index BSS, once the DTIM beacon
 * whose TIM says so is on air: each as a group frame that goes at once, on the
 * queue of its access category, which a station that dozes and has seen its
 * BSS's bit waits for, awake, up to one without More Data (802.11-2020
 * 11.2.3.6, as on queue 0x24: b67_tx_frame()). So More Data is set on all but
 * the last; CCMP's and GCMP's AAD leave the bit out (mac80211's
 * ccmp_gcmp_aad()), TKIP's and WEP's checks cover no header bit, so a frame
 * that mac80211 encrypted keeps its MIC. One that is suppressed for a station
 * that dozes comes back for after the DTIM (b67_tx_to_group()), held again.
 * Of chanspec CHANSPEC; those refused are freed. Returns how many were posted.
 */
unsigned int b67_tx_group_release(struct b67_tx *tx, u8 bss, u16 chanspec)
{
	struct sk_buff_head frames;
	struct ieee80211_hdr *hdr;
	struct sk_buff *skb;
	unsigned int n = 0;

	__skb_queue_head_init(&frames);
	spin_lock_bh(&tx->lock);
	skb_queue_splice_init(&tx->group_held[bss], &frames);
	spin_unlock_bh(&tx->lock);
	while ((skb = __skb_dequeue(&frames))) {
		hdr = (void *)skb->data;
		if (skb_queue_empty(&frames))
			hdr->frame_control &=
				~cpu_to_le16(IEEE80211_FCTL_MOREDATA);
		else
			hdr->frame_control |=
				cpu_to_le16(IEEE80211_FCTL_MOREDATA);
		IEEE80211_SKB_CB(skb)->flags &=
			~IEEE80211_TX_CTL_SEND_AFTER_DTIM;
		if (b67_tx_frame(tx, skb, chanspec, NULL, 0))
			ieee80211_free_txskb(tx->hw, skb);
		else
			n++;
	}
	spin_lock_bh(&tx->lock);
	tx->group_released += n;
	spin_unlock_bh(&tx->lock);
	return n;
}

static void b67_tx_refuse(struct b67_tx *tx, u16 chanspec)
{
	tx->refused++;
	if (tx->refusal_logged)
		return;
	tx->refusal_logged = true;
	dev_warn(tx->cdev, "TX frame for chanspec 0x%04x refused: not calibrated (ax_cal=4 at the up), or a channel switch is not done\n",
		 chanspec);
}

/*
 * The bitrate of the station's first rate, 0 for a legacy one or none. In a
 * turn, that of its first frame of the station; the pull lock keeps it.
 */
static u16 b67_tx_first(struct b67_tx *tx, struct b67_sta *sta, bool turn)
{
	if (!sta)
		return 0;
	if (!turn)
		return b67_rc_first(&sta->rc);
	if (tx->turn.rc != &sta->rc) {
		tx->turn.first = b67_rc_first(&sta->rc);
		tx->turn.rc = &sta->rc;
	}
	return tx->turn.first;
}

/*
 * The packet number of a frame that KEY's slot encrypts, as it is posted.
 * mac80211 has taken one as the frame left its queue
 * (IEEE80211_KEY_FLAG_GENERATE_IV), from 1 on, written with the key's index:
 * it is kept while it is the last that the key gave, as then no frame posted
 * before has a higher one. A new one otherwise: one that was suppressed, or
 * waited, comes after frames with higher ones, which the station would drop
 * it for. One that mac80211 sends again has that of the key of then, which the
 * key of now may have given to another.
 */
static void b67_tx_pn(struct b67_tx *tx, struct ieee80211_key_conf *key,
		      struct sk_buff *skb)
{
	struct ieee80211_hdr *hdr = (void *)skb->data;
	u8 *iv = skb->data + ieee80211_hdrlen(hdr->frame_control);
	u64 pn = get_unaligned_le16(iv) |
		 (u64)get_unaligned_le32(&iv[4]) << 16;

	if (pn && IEEE80211_SKB_CB(skb)->control.hw_key == key &&
	    !(IEEE80211_SKB_CB(skb)->flags &
	      IEEE80211_TX_INTFL_RETRANSMISSION) &&
	    iv[3] == (key->keyidx << 6 | B67_CCMP_EXT_IV) &&
	    pn == atomic64_read(&key->tx_pn)) {
		tx->pn_kept++;
		return;
	}
	pn = atomic64_inc_return(&key->tx_pn);
	tx->pn_new++;
	put_unaligned_le16(pn, iv);
	iv[2] = 0;
	iv[3] = key->keyidx << 6 | B67_CCMP_EXT_IV;
	put_unaligned_le32(pn >> 16, &iv[4]);
}

/* Whether the station has a block ack session for the TID of QoS data @hdr */
static bool b67_sta_session(const struct b67_sta *sta,
			    struct ieee80211_hdr *hdr)
{
	return b67_is_qos_data(hdr->frame_control) &&
	       test_bit(ieee80211_get_tid(hdr), &sta->agg.tids);
}

/*
 * Whether QoS data @hdr waits here for the wake of a station that dozes: that
 * of a TID that has a block ack session or had one. A station may end its
 * session at any time, with hundreds of frames in flight, and take the next.
 */
static bool b67_sta_keeps(const struct b67_sta *sta,
			  struct ieee80211_hdr *hdr)
{
	return b67_is_qos_data(hdr->frame_control) &&
	       test_bit(ieee80211_get_tid(hdr), &sta->agg.fields);
}

/* Whether the frame goes out in a block ack session of the station */
static bool b67_tx_ampdu(const struct b67_sta *sta, struct sk_buff *skb)
{
	return IEEE80211_SKB_CB(skb)->flags & IEEE80211_TX_CTL_AMPDU &&
	       b67_sta_session(sta, (void *)skb->data);
}

/*
 * Whether a frame in a session goes out in no A-MPDU with others: it is too
 * short for the station's spacing of MPDUs, whose code 1 is 1/4 us and each one
 * after it the double. It keeps the session's class, as the stock driver's
 * short frames to such a station do; whether stock sends them with others is
 * not known.
 */
static bool b67_tx_alone(struct b67_sta *s, const struct sk_buff *skb,
			 bool crypt)
{
	const struct ieee80211_sta *sta = b67_sta_to_sta(s);
	unsigned int density = sta->deflink.ht_cap.ampdu_density;
	unsigned int len = skb->len + FCS_LEN + (crypt ? READ_ONCE(s->mic) : 0);

	return density && len * 80 * 4 < B67_AMPDU_RATE << (density - 1);
}

/*
 * A BAR to a station begins the run of its TID at its starting sequence number:
 * the stock driver's first A-MPDU data after one had its epoch (tx-ampdu-qa.md,
 * 4 of 4 at the start of a session). The BAR itself changes it, as other frames
 * do. After a BAR at other times, as at a give-up, it is not known.
 */
static void b67_txq_bar_run(struct b67_run *run, u8 slot,
			    const struct sk_buff *skb)
{
	const struct ieee80211_bar *bar = (void *)skb->data;

	if (skb_headlen(skb) < sizeof(*bar) ||
	    !ieee80211_is_back_req(bar->frame_control))
		return;
	run->bar = true;
	run->slot = slot;
	run->tid = le16_get_bits(bar->control,
				 IEEE80211_BAR_CTRL_TID_INFO_MASK);
	run->next = IEEE80211_SEQ_TO_SN(le16_to_cpu(bar->start_seq_num));
}

/*
 * The run of frames that this one is in, and whether it is that of the frame
 * before it on the queue. A frame that is posted again is in none before it,
 * so it changes the epoch once, and those after it of the same run keep it, as
 * the stock driver's (tx-ampdu-qa.md).
 */
static bool b67_txq_run(const struct b67_txq *q, struct b67_run *run,
			u8 slot, const struct sk_buff *skb, bool ampdu,
			bool to_sta)
{
	struct ieee80211_hdr *hdr = (void *)skb->data;
	u16 sn = IEEE80211_SEQ_TO_SN(le16_to_cpu(hdr->seq_ctrl));

	memset(run, 0, sizeof(*run));
	if (!ampdu) {
		if (to_sta)
			b67_txq_bar_run(run, slot, skb);
		return false;
	}
	run->on = true;
	run->slot = slot;
	run->tid = ieee80211_get_tid(hdr);
	run->next = ieee80211_sn_inc(sn);
	return (q->run.on || q->run.bar) && q->run.slot == slot &&
	       q->run.tid == run->tid && q->run.next == sn;
}

/*
 * Whether the frame has the packet number to go out with, from mac80211, that of
 * a frame that it gave a session: the station sorts them by the sequence number
 * before it checks the packet number. Not if it may be one of another key, or
 * the session has ended since: the station takes them as they come then, and
 * one that went before this may have a higher number.
 */
static bool b67_tx_numbered(const struct b67_sta *sta,
			    struct sk_buff *skb)
{
	u32 flags = IEEE80211_SKB_CB(skb)->flags;

	if (!sta || !b67_tx_ampdu(sta, skb))
		return false;
	return !(flags & IEEE80211_TX_INTFL_RETRANSMISSION) ||
	       !READ_ONCE(sta->rekeyed);
}

/* The sequence number after the frame's, of those of mac80211 */
static void b67_tx_next(struct b67_sta *sta, const struct sk_buff *skb)
{
	struct ieee80211_hdr *hdr = (void *)skb->data;
	u16 sn = IEEE80211_SEQ_TO_SN(le16_to_cpu(hdr->seq_ctrl));

	if (b67_is_qos_data(hdr->frame_control))
		WRITE_ONCE(sta->agg.next[ieee80211_get_tid(hdr)],
			   ieee80211_sn_inc(sn));
}

static bool b67_tx_is_amsdu(struct ieee80211_hdr *hdr)
{
	return ieee80211_is_data_qos(hdr->frame_control) &&
	       *ieee80211_get_qos_ctl(hdr) & IEEE80211_QOS_CTL_A_MSDU_PRESENT;
}

/* The longest frame: an A-MSDU of mac80211 may be longer than others */
static unsigned int b67_tx_len_max(struct ieee80211_hdr *hdr)
{
	return b67_tx_is_amsdu(hdr) ? B67_TX_LEN_AMSDU : B67_TX_LEN_MAX;
}

/*
 * The MSDUs of the A-MSDU that starts at @off, by the lengths in the headers of
 * its subframes, each but the last padded to 4 bytes; 0 if the last does not
 * end with the frame
 */
static unsigned int b67_tx_msdus(const struct sk_buff *skb,
				 unsigned int off)
{
	unsigned int pos = off, n = 0;
	const __be16 *sub;
	__be16 buf;

	for (;;) {
		sub = skb_header_pointer(skb, pos + 2 * ETH_ALEN, sizeof(buf),
					 &buf);
		if (!sub)
			return 0;
		pos += ETH_HLEN + be16_to_cpup(sub);
		n++;
		if (pos >= skb->len)
			return pos == skb->len ? n : 0;
		pos = off + ALIGN(pos - off, 4);
	}
}

/* An A-MSDU that is posted, by its MSDUs; with the lock held */
static void b67_tx_amsdu_count(struct b67_tx *tx, struct b67_sta *sta,
			       unsigned int msdus)
{
	unsigned int kind = msdus - 2;

	BUILD_BUG_ON(B67_AMSDU_KINDS != B67_TX_PIECES);
	if (kind >= B67_AMSDU_KINDS - 1)
		kind = B67_AMSDU_KINDS - 1;
	tx->amsdus[kind]++;
	if (sta)
		sta->agg.amsdus[kind]++;
}

/*
 * A group frame at the end of a list, with the lock held: returns the oldest
 * one if it leaves the list for room, or NULL
 */
static struct sk_buff *b67_tx_group_queue(struct b67_tx *tx,
					  struct sk_buff_head *list,
					  struct sk_buff *skb)
{
	struct sk_buff *dropped = NULL;

	if (skb_queue_len(list) >= B67_TX_GROUP_HELD_MAX) {
		dropped = __skb_dequeue(list);
		tx->group_dropped++;
	}
	__skb_queue_tail(list, skb);
	return dropped;
}

/*
 * To the end of a station's held frames, with the lock held; one that is
 * flushed has a mark
 */
static void b67_tx_held_add(struct b67_tx *tx, u8 slot, struct sk_buff *skb,
			    bool flushed)
{
	b67_skb_set_reposts(skb, B67_REPOST_FLUSHED, flushed);
	__skb_queue_tail(&tx->held[slot], skb);
	tx->held_frames++;
}

/*
 * Takes the skb, which starts with the 802.11 header, when it returns 0. The
 * chanspec is that of the current channel, or with B67_TX_F_VISIT that of a
 * visit (b67_tx_visit()). Data to a station that has a rate record
 * goes out at its rates, except EAPOL frames, and all else at the fixed one,
 * whatever mac80211 asks for. Returns -EAGAIN for one that waited and waits
 * again (b67_tx_drain()), and for one that came back and is to stay held: TX is
 * closed, or its queue is full (b67_tx_again()). A mesh point's group data has
 * a fixed rate of its own, its mcast_rate (b67_txrec_load_rate()).
 */
int b67_tx_frame(struct b67_tx *tx, struct sk_buff *skb,
		 u16 chanspec, struct b67_sta *sta,
		 unsigned int flags)
{
	u8 slot = sta ? sta->slot : B67_TXH_SLOT_SELF;
	bool raw = flags & B67_TX_F_RAW;
	/* Of mac80211's control flags, which its status overwrites */
	bool ps = sta && !raw &&
		  IEEE80211_SKB_CB(skb)->control.flags &
		  IEEE80211_TX_CTRL_PS_RESPONSE;
	unsigned int hflags = 0;
	struct b67_tx_meta *meta;
	bool rates, group, mcast, epoch, ampdu = false, alone = false;
	bool numbered = false;
	bool waits, full;
	unsigned int qi, ac, msdus = 0, depth, mic = 0;
	u16 first = 0;
	const struct b67_dl_user *user = NULL;
	bool amsdu, routable, twt;
	u8 bss = 0;
	struct ieee80211_hdr *hdr;
	struct b67_txhdr *h;
	struct b67_run run;
	struct b67_txq *q;
	u16 *counter;
	struct sk_buff *dropped = NULL;
	u16 id;
	int err;

	if (!(flags & B67_TX_F_WAITED))
		atomic_inc(&tx->frames);
	err = b67_tx_pieces_ok(skb) ? 0 : skb_linearize(skb);
	if (!err)
		err = skb_cow_head(skb, sizeof(struct b67_txhdr));
	if (err)
		goto out;
	hdr = (void *)skb->data;
	err = -EINVAL;
	if (skb->len < B67_TX_LEN_MIN ||
	    skb_headlen(skb) < ieee80211_hdrlen(hdr->frame_control) ||
	    skb->len > b67_tx_len_max(hdr))
		goto out;
	if (!is_multicast_ether_addr(hdr->addr1) &&
	    (raw || !(IEEE80211_SKB_CB(skb)->flags & IEEE80211_TX_CTL_NO_ACK)))
		hflags |= B67_TXH_F_ACK;
	rates = sta && sta->rates && ieee80211_is_data(hdr->frame_control);
	if (rates && !raw && modparam_ax_tx_eapol &&
	    IEEE80211_SKB_CB(skb)->control.flags &
	    IEEE80211_TX_CTRL_PORT_CTRL_PROTO) {
		hflags |= B67_TXH_F_EAPOL;
		rates = false;
	}
	/* With VHT and HE those of other frames are not known */
	if (rates && sta->format > B67_FORMAT_HT)
		rates = b67_is_qos_data(hdr->frame_control);
	if (rates)
		hflags |= B67_TXH_F_RATES;
	/*
	 * The key itself may be gone, with a group frame that was suppressed.
	 * The header is of 8 bytes, of CCMP and GCMP alike (b67_tx_pn()).
	 */
	if (!raw && IEEE80211_SKB_CB(skb)->control.hw_key) {
		if (skb_headlen(skb) < ieee80211_hdrlen(hdr->frame_control) +
				       IEEE80211_CCMP_HDR_LEN)
			goto out;
		hflags |= B67_TXH_F_CRYPT;
	}
	/* The lengths of its MSDUs, unless they are encrypted already */
	amsdu = !raw && b67_tx_is_amsdu(hdr);
	if (amsdu && hflags & B67_TXH_F_CRYPT)
		msdus = b67_tx_msdus(skb,
				     ieee80211_hdrlen(hdr->frame_control) +
				     IEEE80211_CCMP_HDR_LEN);
	else if (amsdu && !ieee80211_has_protected(hdr->frame_control))
		msdus = b67_tx_msdus(skb,
				     ieee80211_hdrlen(hdr->frame_control));
	if (!raw) {
		first = b67_tx_first(tx, rates ? sta : NULL,
				     flags & B67_TX_F_TURN);
		/* How often it was posted again, see b67_tx_retry() */
		if (!(flags & B67_TX_F_AGAIN)) {
			b67_skb_set_reposts(skb, B67_REPOST_NOT_TRIED, 0);
			b67_skb_set_reposts(skb, B67_REPOST_FAILED, 0);
			IEEE80211_SKB_CB(skb)->control.rates[B67_REPOST_TWT].flags = 0;
		}
		numbered = b67_tx_numbered(sta, skb);
		ampdu = rates && hflags & B67_TXH_F_ACK &&
			b67_tx_ampdu(sta, skb);
		/* With a legacy rate first a frame goes as one of no session */
		if (!ampdu)
			IEEE80211_SKB_CB(skb)->flags &=
				~IEEE80211_TX_CTL_AMPDU;
		else if (first)
			hflags |= B67_TXH_F_AMPDU;
		alone = hflags & B67_TXH_F_AMPDU &&
			b67_tx_alone(sta, skb, hflags & B67_TXH_F_CRYPT);
	}
	if (rates && !(hflags & B67_TXH_F_AMPDU) &&
	    sta->format > B67_FORMAT_HT)
		hflags |= B67_TXH_F_SVHT;
	ac = b67_tx_ac(skb);
	qi = b67_ac_txq(ac);
	counter = &tx->id_counter;
	group = !raw && IEEE80211_SKB_CB(skb)->flags &
			IEEE80211_TX_CTL_SEND_AFTER_DTIM;
	mcast = !raw && ieee80211_is_data(hdr->frame_control) &&
		is_multicast_ether_addr(hdr->addr1);
	/* The BSS by the transmitter address, which is its BSSID */
	if (group || mcast)
		bss = b67_bss_idx(hdr->addr2);
	if (mcast && READ_ONCE(tx->wl->ap.mcast_rated) & BIT(bss))
		hflags |= B67_TXH_F_MCAST;
	/*
	 * Once the stock driver had made a station a user, none of its frames
	 * came from 0x20-0x23 (ofdma-dl.md 16.14 Q10): its QoS data of BE was
	 * on the queue of the user (16.2), and so were its management frames,
	 * of the ADDBA exchange and a BAR (inferred). Kept on theirs, as none
	 * was seen to a user: its data of the other classes, and EAPOL frames;
	 * and with that data, which they must not pass, the BARs and ADDBA
	 * requests of its TIDs. mac80211 sends those at the TID's class, and
	 * other management frames at VO.
	 */
	routable = !raw && sta && !group &&
		   !(IEEE80211_SKB_CB(skb)->control.flags &
		     IEEE80211_TX_CTRL_PORT_CTRL_PROTO) &&
		   (ac == IEEE80211_AC_BE ||
		    (ac == IEEE80211_AC_VO &&
		     ieee80211_is_mgmt(hdr->frame_control)));
	/* A TWT member's, but EAPOL frames (b67_tx_twt()) */
	twt = !raw && sta && !group && !ps &&
	      !(IEEE80211_SKB_CB(skb)->control.flags &
		IEEE80211_TX_CTRL_PORT_CTRL_PROTO);

	spin_lock_bh(&tx->lock);
	err = -ENETDOWN;
	if (!tx->on)
		goto unlock;
	/*
	 * mac80211's frames wait in a pause, as far as the list has room; one
	 * that waited and waits again goes back to the list's head
	 */
	waits = !(flags & (B67_TX_F_RAW | B67_TX_F_AGAIN | B67_TX_F_VISIT)) &&
		(flags & B67_TX_F_WAITED ||
		 skb_queue_len(&tx->waiting) < B67_TX_WAITING);
	if (waits && tx->paused)
		goto wait;
	err = -EPERM;
	if (flags & B67_TX_F_VISIT ? !tx->visit || chanspec != tx->visit :
	    !tx->allowed || chanspec != tx->allowed) {
		if (flags & B67_TX_F_AGAIN)
			err = -EAGAIN;
		else
			b67_tx_refuse(tx, chanspec);
		goto unlock;
	}
	err = -ENOENT;
	if (sta && sta->gen != tx->gen[slot]) {
		tx->gone_first++;
		goto unlock;
	}
	/*
	 * One without a station is a group frame, or its station has left. A
	 * group frame goes with the key of its BSS that is in use, which can be
	 * the one after its own.
	 */
	err = -ENOKEY;
	if (hflags & B67_TXH_F_CRYPT &&
	    (sta ? tx->key[slot] != IEEE80211_SKB_CB(skb)->control.hw_key :
		   !mcast || !tx->key[slot] || tx->key_bss != bss))
		goto unlock;
	/*
	 * Group data that mac80211 sends at once, as no station dozes now,
	 * while frames of its BSS for after a DTIM are held or on 0x24: after
	 * them, which have lower packet numbers, as the receivers would drop
	 * those after it (802.11-2020 12.5.3.4.4). With the held ones; or on
	 * its queue once 0x24's of the BSS are out (b67_txq_complete()), or
	 * there if a station dozes by then (b67_tx_group_late()), the oldest
	 * dropped for room. There too, those for either, until a new group key
	 * is in use (b67_tx_key_wait()).
	 */
	if (mcast && !group && tx->group_hold & BIT(bss) &&
	    !skb_queue_empty(&tx->group_held[bss])) {
		group = true;
		tx->group_behind++;
	} else if (mcast && ((!group && tx->group_pending[bss]) ||
			     (hflags & B67_TXH_F_CRYPT && tx->key_wait))) {
		dropped = b67_tx_group_queue(tx, &tx->group_after[bss], skb);
		tx->group_behind++;
		err = 0;
		goto unlock;
	}
	if (group) {
		qi = B67_TXQ_GROUP;
		counter = &tx->group_counter;
		/* As b43, whose microcode clears it on the last one */
		hdr->frame_control |= cpu_to_le16(IEEE80211_FCTL_MOREDATA);
	}
	/* The host's, for after its DTIM beacon, the oldest dropped for room */
	if (group && tx->group_hold & BIT(bss)) {
		dropped = b67_tx_group_queue(tx, &tx->group_held[bss], skb);
		err = 0;
		goto unlock;
	}
	if (hflags & B67_TXH_F_CRYPT)
		mic = tx->key[slot]->icv_len;
	err = flags & B67_TX_F_AGAIN ? -EAGAIN : -EBUSY;
	/* Those of its sessions wait as it switches; others stay on theirs */
	twt = twt && test_bit(slot, tx->twt);
	if (twt && (ieee80211_is_data(hdr->frame_control) ||
		    b67_tx_of_ba(skb, &ac))) {
		qi = b67_twt_txq(ac);
		routable = false;
	} else if (routable && (hflags & B67_TXH_F_AMPDU ||
				b67_tx_on_user(tx, slot))) {
		qi = tx->route[slot];
	} else {
		routable = false;
	}
	if (qi == B67_TX_ROUTE_SHUT)
		goto unlock;
	q = &tx->q[qi];
	full = b67_txq_len(q) >= B67_TXQ_MAX || b67_txq_ids_spent(tx, q);
	/*
	 * Those of a TWT member's block ack sessions are not data, which its
	 * gate keeps in mac80211's TX queues: here they wait for its next
	 * service period, after the frames that came back, so the BAR stays
	 * behind the data from before it (b67_twt_open()). As many at most as
	 * could be in flight, as the station's own requests make some.
	 */
	if (qi >= B67_TXQ_TWT && !ieee80211_is_data(hdr->frame_control) &&
	    !(flags & B67_TX_F_AGAIN) &&
	    (full || READ_ONCE(sta->twt_gated) ||
	     !skb_queue_empty(&tx->held[slot]))) {
		if (skb_queue_len(&tx->held[slot]) < B67_TXQ_MAX) {
			b67_tx_held_add(tx, slot, skb, false);
			tx->twt_waited++;
			err = 0;
		}
		goto unlock;
	}
	/*
	 * Those of b67_op_tx() for a queue of an access category wait after
	 * those that do, and for room, which a status makes: the pulls of
	 * mac80211's TX queues stop short of it (b67_txq_room()). Those of
	 * 0x24 and of a user are refused: others would wait for them.
	 */
	if (waits && !(flags & B67_TX_F_TURN) && qi < B67_TXQS &&
	    (full || (tx->waits && !(flags & B67_TX_F_WAITED)))) {
		if (full && !(flags & B67_TX_F_WAITED))
			q->full++;
		goto wait;
	}
	if (full)
		goto unlock;
	/*
	 * The stock driver's QoS data there had the bits of the user
	 * (ofdma-dl.md 16.14 Q3); the TX headers of its others are not known,
	 * and so are those of 0x20-0x23
	 */
	if (qi >= B67_TXQ_USER && b67_is_qos_data(hdr->frame_control))
		user = q->dl;

	/*
	 * The stock driver changed the epoch between frames that are not
	 * aggregated, with few exceptions, and not along a run of the others.
	 * Open questions: whether the hardware needs it, and what it is among
	 * stations and after an A-MPDU that failed.
	 */
	epoch = q->epoch;
	if (!b67_txq_run(q, &run, slot, skb,
			 hflags & B67_TXH_F_AMPDU && !alone, sta && !raw) &&
	    q->posted && modparam_ax_tx_epoch)
		epoch = !epoch;
	if (epoch)
		hflags |= B67_TXH_F_EPOCH;
	if (hflags & B67_TXH_F_CRYPT && !numbered)
		b67_tx_pn(tx, tx->key[slot], skb);

	if (sta && !(flags & B67_TX_F_AGAIN))
		b67_tx_next(sta, skb);
	id = FIELD_PREP(B67_TXH_COOKIE_QUEUE, b67_txq_sel(qi)) |
	     FIELD_PREP(B67_TXH_COOKIE_COUNT, *counter);
	h = (struct b67_txhdr *)(skb->data - sizeof(*h));
	b67_txhdr_fill(h, skb, chanspec, id, slot, hflags, mic, user);
	if (qi >= B67_TXQ_TWT)
		b67_txhdr_twt(h, tx->twt_sp[slot]);
	skb_push(skb, sizeof(*h));
	meta = b67_txq_meta(q, q->aqm_wr);
	err = b67_tx_map(tx, meta, skb);
	if (err) {
		skb_pull(skb, sizeof(*h));
		goto unlock;
	}
	meta->skb = skb;
	meta->slot = slot;
	meta->bss = bss;
	meta->gen = sta ? sta->gen : 0;
	meta->post = tx->id_posts;
	meta->rates = rates;
	meta->ampdu = ampdu;
	meta->routable = routable;
	meta->received = false;
	meta->mic = mic;
	meta->raw = raw;
	meta->ps = ps;
	q->epoch = epoch;
	q->run = run;
	tx->slot_pending[slot]++;
	if (ps) {
		tx->ps_pending[slot]++;
		tx->ps_posted++;
	}
	if (meta->mic)
		tx->key_pending[slot]++;
	if (routable)
		tx->routed[slot]++;
	*counter = (*counter + 1) & FIELD_MAX(B67_TXH_COOKIE_COUNT);
	if (!group)
		tx->id_posts++;
	if (group) {
		tx->group_id[bss] = id;
		tx->group_pending[bss]++;
	}
	depth = b67_txq_len(q);
	q->depth += depth;
	q->depth_max = max(q->depth_max, depth);
	b67_tx_post(tx, qi, skb, id, b67_tx_class(ac), flags & B67_TX_F_MORE);
	if (ampdu)
		WRITE_ONCE(tx->flight[slot][ac].posted,
			   tx->flight[slot][ac].posted + 1);
	if (amsdu && !(flags & B67_TX_F_AGAIN))
		b67_tx_amsdu_count(tx, sta, msdus);
	if (flags & B67_TX_F_LOOK) {
		tx->turn.admit = __b67_tx_admit(tx, tx->turn.ac, sta,
						&tx->turn.end);
		tx->turn.looked = true;
	}
	err = 0;
	goto unlock;
wait:
	if (flags & B67_TX_F_WAITED) {
		__skb_queue_head(&tx->waiting, skb);
		err = -EAGAIN;
	} else {
		__skb_queue_tail(&tx->waiting, skb);
		tx->waits = true;
		tx->waited++;
		err = 0;
	}
unlock:
	spin_unlock_bh(&tx->lock);
	if (dropped) {
		atomic_inc(&tx->dropped);
		ieee80211_free_txskb(tx->hw, dropped);
	}
out:
	if (err && err != -EAGAIN)
		atomic_inc(&tx->dropped);
	return err;
}

/* Whether the station of the frame, which had a slot, has left it */
static bool b67_tx_gone(const struct b67_tx *tx,
			const struct b67_tx_meta *meta)
{
	return meta->gen != tx->gen[meta->slot];
}

/* The station of the frame, with records */
static struct b67_sta *b67_tx_meta_sta(struct b67_tx *tx,
				       const struct b67_tx_meta *meta)
{
	if (meta->slot >= B67_STAS || b67_tx_gone(tx, meta))
		return NULL;
	return tx->sta[meta->slot];
}

/* For the delivery: the frame's station, if it had one (b67_tx_cb_sta()) */
static void b67_tx_cb_set(struct sk_buff *skb, u8 slot, u32 gen)
{
	struct b67_tx_cb *cb = b67_tx_cb(IEEE80211_SKB_CB(skb));

	cb->sta = slot < B67_STAS;
	cb->slot = slot;
	cb->gen = gen;
}

/*
 * The station of a frame's status at its delivery, in the RCU read section of
 * the delivery, while it has the slot: the generation is the station's own,
 * as the frame's (b67_tx_frame()), and none after it has left or one more has
 * come. mac80211 frees the station after an RCU wait that follows the clear
 * of its slot (b67_tx_sta()).
 */
struct ieee80211_sta *b67_tx_cb_sta(struct b67_tx *tx,
				    const struct b67_tx_cb *cb)
{
	const struct b67_sta *sta;

	if (!cb->sta)
		return NULL;
	sta = READ_ONCE(tx->sta[cb->slot]);
	return sta && sta->gen == cb->gen ? b67_sta_to_sta(sta) : NULL;
}

static u8 b67_txs_count(const struct b67_txstatus *stat)
{
	return FIELD_GET(B67_TXS_W7_COUNT, stat->raw[7]);
}

/*
 * The rate of a user of an HE MU PPDU: its MCS and streams and the GI of the
 * PPDU, at the bandwidth of entry 0, not on its RU. From the rate of the last
 * status mac80211 takes each frame's time on the air for its airtime limits
 * (AQL), and it has none for an RU: it takes that of ieee80211_tx_rate, which
 * is never reported, and so 4 us a frame. At the bandwidth it is about the
 * user's share of the channel, as the time that the station gets of the
 * status. Of the codes of the GI only those of 0.8 and 1.6 us were seen
 * (ofdma-dl.md 16.14 Q16); with another one it is entry 0's. Without entry
 * 0's rate of HE in @ri (a record copy with no image, or a station that has
 * left), the bandwidth is the BSS's, the channel's that the PPDU spans, and
 * with another code of the GI it is 0.8 us, rate_info's zero.
 */
static void b67_tx_report_mu(const struct b67_tx *tx, struct rate_info *ri,
			     const struct b67_txstatus *stat)
{
	const struct b67_wl *wl = tx->wl;
	u8 gi = FIELD_GET(B67_TXS_W3_MU_GI, stat->raw[3]);

	if (!(ri->flags & RATE_INFO_FLAGS_HE_MCS))
		*ri = (struct rate_info) {
			.bw = b67_bws[b67_chanspec_bw(READ_ONCE(wl->chanspec))],
		};
	ri->flags = RATE_INFO_FLAGS_HE_MCS;
	ri->mcs = FIELD_GET(B67_TXS_W3_MU_MCS, stat->raw[3]);
	ri->nss = FIELD_GET(B67_TXS_W3_MU_NSS, stat->raw[3]) + 1;
	if (gi == B67_RATE_HE_GI_0_8)
		ri->he_gi = NL80211_RATE_INFO_HE_GI_0_8;
	else if (gi == B67_RATE_HE_GI_1_6)
		ri->he_gi = NL80211_RATE_INFO_HE_GI_1_6;
}

/*
 * The last rate tried, of a status with its image, for the delivery: made
 * once for the status's MPDUs of a station, or of one that has left (@rc NULL)
 */
static const struct b67_tx_cb_rate *
b67_tx_report_rate(struct b67_tx *tx, struct b67_rc *rc,
		   const struct b67_txstatus *stat)
{
	struct rate_info ri = {};
	unsigned int i, last = 0;

	if (tx->report.status == tx->status && tx->report.rc == rc)
		return &tx->report.rate;
	for (i = 1; i < B67_STA_RATES; i++)
		if (stat->rate_tries[i])
			last = i;
	if (rc)
		b67_rc_report(rc, b67_txs_count(stat), last, &ri);
	if (stat->mu)
		b67_tx_report_mu(tx, &ri, stat);
	tx->report.status = tx->status;
	tx->report.rc = rc;
	tx->report.rate = (struct b67_tx_cb_rate) {
		.legacy = ri.legacy,
		.flags = ri.flags,
		.mcs = ri.mcs,
		.nss = ri.nss,
		.bw = ri.bw,
		.he_gi = ri.he_gi,
	};
	return &tx->report.rate;
}

/* The tries of a status's first frame, of an A-MPDU at least so many */
static unsigned int b67_tx_tries(const struct b67_tx_meta *meta,
				 const struct b67_txstatus *stat)
{
	unsigned int i, mpdus = meta->ampdu ? max(stat->mpdus, 1) : 1;
	unsigned int tries = 0;

	/* Of the fixed rate's frames, block 0's alone (b67_txs_fill()) */
	if (!meta->rates)
		return stat->rate_tries[0];
	for (i = 0; i < B67_STA_RATES; i++)
		tries += DIV_ROUND_UP(stat->rate_tries[i], mpdus);
	return tries;
}

/*
 * The rate of an MPDU for the delivery (b67_tx_cb), and the tries: they are of
 * MPDUs, and the first one of an A-MPDU has the report. The station counts
 * the tries after the first, as mac80211 did of ieee80211_tx_rate, which it
 * takes from the status's first MPDU and from a frame of no session, and which
 * is not reported.
 */
static void b67_tx_report_rates(struct b67_tx *tx,
				struct ieee80211_tx_info *info,
				const struct b67_tx_meta *meta,
				const struct b67_txstatus *stat)
{
	struct b67_sta *sta = b67_tx_meta_sta(tx, meta);
	unsigned int tries;

	if (!stat)
		return;
	if (meta->rates)
		b67_tx_cb(info)->rate =
			*b67_tx_report_rate(tx, sta ? &sta->rc : NULL, stat);
	if (meta->ampdu && stat->mpdu_index)
		return;
	if (meta->ampdu) {
		info->flags |= IEEE80211_TX_STAT_AMPDU;
		info->status.ampdu_len = max(stat->mpdus, 1);
		info->status.ampdu_ack_len = stat->mpdus_acked;
	}
	tries = b67_tx_tries(meta, stat);
	if (sta && tries > 1)
		WRITE_ONCE(sta->tx_retries, sta->tx_retries + tries - 1);
}

/*
 * The tries of a frame that is not done, of a suppressed status: each is a
 * retry, as another try follows, whose status has the last ones
 */
static void b67_tx_count_retries(struct b67_tx *tx,
				 const struct b67_tx_meta *meta,
				 const struct b67_txstatus *stat)
{
	struct b67_sta *sta = b67_tx_meta_sta(tx, meta);

	if (sta && !stat->mpdu_index)
		WRITE_ONCE(sta->tx_retries,
			   sta->tx_retries + b67_tx_tries(meta, stat));
}

/* A frame to a station that dozes, for mac80211 to buffer, which needs it */
static void b67_tx_filter(struct b67_tx *tx, struct sk_buff *skb, u8 slot,
			  u32 gen, struct sk_buff_head *done)
{
	struct ieee80211_tx_info *info = IEEE80211_SKB_CB(skb);

	tx->filtered++;
	if (info->flags & IEEE80211_TX_CTL_NO_PS_BUFFER)
		tx->filtered_no_buf++;
	else if (info->flags & IEEE80211_TX_INTFL_RETRIED)
		tx->filtered_retried++;
	ieee80211_tx_info_clear_status(info);
	/* mac80211 would drop it */
	info->flags &= ~IEEE80211_TX_CTL_AMPDU;
	info->flags |= IEEE80211_TX_STAT_TX_FILTERED;
	b67_tx_cb_set(skb, slot, gen);
	__skb_queue_tail(done, skb);
}

/* A group frame suppressed for a station that dozes, for after the DTIM */
static bool b67_tx_to_group(const struct b67_tx_meta *meta,
			    const struct b67_txstatus *stat)
{
	struct ieee80211_tx_info *info = IEEE80211_SKB_CB(meta->skb);
	const struct ieee80211_hdr *hdr = (void *)meta->skb->data;

	return stat && stat->supp_reason == B67_TXST_SUPP_PMQ && !meta->raw &&
	       ieee80211_is_data(hdr->frame_control) &&
	       is_multicast_ether_addr(hdr->addr1) &&
	       !(info->flags & IEEE80211_TX_CTL_SEND_AFTER_DTIM);
}

/* Whether a block ack has a frame of a queue, of the session of its @first */
static bool b67_tx_ba_has(const struct b67_tx_meta *meta,
			  const struct b67_tx_meta *first, u8 tid,
			  const struct b67_txstatus *stat)
{
	struct ieee80211_hdr *hdr;

	if (!meta->ampdu || meta->slot != first->slot)
		return false;
	hdr = (void *)(meta->skb->data + sizeof(struct b67_txhdr));
	return ieee80211_get_tid(hdr) == tid && b67_txstatus_ba_has(stat, hdr);
}

/*
 * Whether a suppressed status has a block ack of the first @n frames of the
 * queue: some that were sent before a TWT service period ended (13) or the
 * station dozed (1) were acked, and the bitmap has as many that no status
 * before had. So it was in all of b67's, 17 of reason 13 and one of 1, each
 * without the first MPDU [M]. That the bitmap is of this exchange then is
 * inferred; in one of none acked it may be an old one. With another number its
 * frames all come back. No other reason had any acked.
 */
static bool b67_txq_supp_acked(const struct b67_txq *q, unsigned int n,
			       u8 tid, const struct b67_txstatus *stat)
{
	const struct b67_tx_meta *first = b67_txq_meta(q, q->aqm_rd), *meta;
	unsigned int i, acked = 0;

	if (stat->supp_reason != B67_TXST_SUPP_TWT &&
	    stat->supp_reason != B67_TXST_SUPP_PMQ)
		return false;
	for (i = 0; i < n; i++) {
		meta = b67_txq_meta(q, q->aqm_rd + i);
		acked += !meta->received &&
			 b67_tx_ba_has(meta, first, tid, stat);
	}
	return acked == stat->mpdus_acked;
}

/*
 * The MPDUs of a session that a block ack has, also those that come after the
 * status: it is of the first ones, up to one that is missing, and theirs may be
 * one without a block ack, after others failed. Bit 15 is clear if the last try
 * had none (inferred), but the tries before it are counted. Without either the
 * bitmap says nothing new: of the stock driver's that had one it was that of
 * the status before, but for one that is not explained.
 */
static void b67_txq_block_ack(struct b67_txq *q,
			      const struct b67_txstatus *stat)
{
	struct b67_tx_meta *first = b67_txq_meta(q, q->aqm_rd), *meta;
	struct ieee80211_hdr *hdr;
	unsigned int i, n;
	u8 tid;

	if (!first->ampdu || (!stat->acked && !stat->mpdus_acked))
		return;
	n = b67_txq_len(q);
	if (stat->mpdus >= 64 || !(stat->ba_bitmap >> stat->mpdus))
		n = min_t(unsigned int, n, stat->mpdus);
	hdr = (void *)(first->skb->data + sizeof(struct b67_txhdr));
	tid = ieee80211_get_tid(hdr);
	if (stat->supp_reason && !b67_txq_supp_acked(q, n, tid, stat))
		return;
	for (i = 0; i < n; i++) {
		meta = b67_txq_meta(q, q->aqm_rd + i);
		if (b67_tx_ba_has(meta, first, tid, stat))
			meta->received = true;
	}
}

/*
 * The status of frames in a session has a bitmap, also that of one that went
 * out alone. The byte of package 2 that has the response does not tell an ACK
 * from a block ack.
 */
static bool b67_tx_acked(const struct b67_tx_meta *meta,
			 const struct b67_txstatus *stat)
{
	if (meta->ampdu)
		return meta->received;
	return stat && !stat->supp_reason && stat->acked;
}

/* Whether the station has a session for the frame's TID */
static bool b67_tx_session(struct b67_tx *tx,
			   const struct b67_tx_meta *meta)
{
	const struct b67_sta *sta = b67_tx_meta_sta(tx, meta);

	return sta && b67_sta_session(sta, (void *)meta->skb->data);
}

/*
 * Whether an MPDU of a session that has no ACK is to be posted again; without
 * the session, if the station has ended it since. The stock driver
 * does it (tx.md, "Reposts and giving up") after a status that failed,
 * of an A-MPDU or of a single one, up to 5 times, and after one that it was not
 * tried, of those after a failed one, which do not count against that. A
 * station that dozes returns it with another reason; that is not counted
 * either, see b67_txq_complete(). The repost has the rates of the record of
 * the time, from the first: the TX header has none. How often it was posted
 * again is kept with b67_skb_reposts(). Stock gave up some sooner, by their
 * age or after a return of a station that dozed, which is not known and not
 * done here.
 */
static bool b67_tx_retry(struct b67_tx *tx,
			 const struct b67_tx_meta *meta,
			 const struct b67_txstatus *stat)
{
	enum b67_repost kind;
	unsigned int n;
	bool not_tried;

	if (!stat || !meta->ampdu)
		return false;
	not_tried = stat->supp_reason == B67_TXST_SUPP_FAILED;
	if (!not_tried && stat->supp_reason)
		return false;
	kind = not_tried ? B67_REPOST_NOT_TRIED : B67_REPOST_FAILED;
	n = b67_skb_reposts(meta->skb, kind);
	if (n >= (not_tried ? B67_TX_AGAIN_NOT_TRIED : B67_TX_AGAIN_FAILED))
		return false;
	b67_skb_set_reposts(meta->skb, kind, n + 1);
	if (not_tried)
		tx->not_tried++;
	else
		tx->failed++;
	return true;
}

/*
 * Whether a frame without an ACK that the end of a TWT service period returned
 * goes in the next one: until B67_TX_TWT_TRIES, or one that always fails would
 * be the first of each service period for ever, and a session's window end 64
 * after it. The tries are of the status's first frame alone, which the others
 * wait for and which is in each PPDU (inferred): which of those were sent is
 * not known. A status without tries counts for none.
 */
static bool b67_tx_twt_retry(const struct b67_tx_meta *meta,
			     const struct b67_txstatus *stat)
{
	unsigned int n;

	if (stat->mpdu_index)
		return true;
	n = b67_skb_reposts(meta->skb, B67_REPOST_TWT) +
	    b67_tx_tries(meta, stat);
	if (n >= B67_TX_TWT_TRIES)
		return false;
	b67_skb_set_reposts(meta->skb, B67_REPOST_TWT, n);
	return true;
}

/*
 * Whether a frame to a station that is in no session is to be posted again: one
 * that fails takes the next ones in the queue with it, mostly one or two, before
 * the hardware goes on. It keeps its sequence number, as the status must prove
 * that it was not tried. Its packet number will be a new one, as of all that are
 * posted again: the old one may be a replay by then, or one of the key before.
 * Not a frame of a service period (meta->ps), whose status ends it for
 * mac80211, or one that mac80211 would not buffer again.
 */
static bool b67_tx_flushed(struct b67_tx *tx,
			   const struct b67_tx_meta *meta,
			   const struct b67_txstatus *stat)
{
	struct ieee80211_tx_info *info = IEEE80211_SKB_CB(meta->skb);
	const struct ieee80211_hdr *hdr = (void *)meta->skb->data;
	unsigned int n;

	if (!stat || stat->supp_reason != B67_TXST_SUPP_FAILED ||
	    stat->acked || stat->mpdus != 1 || stat->raw[2] || stat->raw[3] ||
	    stat->raw[4] & (B67_TXS_W4_RTS | B67_TXS_W4_CTS))
		return false;
	if (meta->raw || meta->ampdu || meta->slot >= B67_STAS ||
	    is_multicast_ether_addr(hdr->addr1) || meta->ps ||
	    info->flags & IEEE80211_TX_CTL_NO_PS_BUFFER ||
	    skb_queue_len(&tx->held[meta->slot]) >= B67_TX_HELD_MAX)
		return false;
	n = b67_skb_reposts(meta->skb, B67_REPOST_NOT_TRIED);
	if (n >= B67_TX_AGAIN_NOT_TRIED) {
		tx->flushed_given_up++;
		return false;
	}
	b67_skb_set_reposts(meta->skb, B67_REPOST_NOT_TRIED, n + 1);
	return true;
}

static void b67_tx_hold(struct b67_tx *tx,
			const struct b67_tx_meta *meta,
			struct sk_buff *skb, bool flushed)
{
	b67_tx_held_add(tx, meta->slot, skb, flushed);
	if ((meta->ampdu || flushed) &&
	    !__test_and_set_bit(meta->slot, tx->held_first))
		tx->held_since[meta->slot] = jiffies;
}

/*
 * The station waits for the number of an MPDU in a session that is given up,
 * until a BAR. mac80211 sends one for a frame that has the flag: the last one of
 * several will do. The stock driver sent one after only some of its give-ups,
 * when is not known (tx.md, "Reposts and giving up").
 */
static void b67_tx_give_up(struct b67_tx *tx, struct sk_buff *skb)
{
	struct ieee80211_hdr *hdr = (void *)skb->data, *last;

	tx->given_up++;
	if (tx->given_up_last) {
		last = (void *)tx->given_up_last->data;
		if (ether_addr_equal(hdr->addr1, last->addr1) &&
		    ieee80211_get_tid(hdr) == ieee80211_get_tid(last))
			IEEE80211_SKB_CB(tx->given_up_last)->flags &=
				~IEEE80211_TX_STAT_AMPDU_NO_BACK;
	}
	IEEE80211_SKB_CB(skb)->flags |= IEEE80211_TX_STAT_AMPDU_NO_BACK;
	tx->given_up_last = skb;
}

/* Whether a frame that comes back can't go out again */
static bool b67_tx_over(const struct b67_tx *tx,
			const struct b67_tx_meta *meta)
{
	return b67_tx_gone(tx, meta) ||
	       (meta->mic && !tx->key[meta->slot]);
}

/* The oldest frame of the queue leaves it, with a status or as lost */
static void b67_txq_complete(struct b67_tx *tx, struct b67_txq *q,
			     const struct b67_txstatus *stat,
			     struct sk_buff_head *done,
			     struct sk_buff_head *group)
{
	struct b67_tx_meta *meta = b67_txq_meta(q, q->aqm_rd);
	const struct b67_ap *ap = &tx->wl->ap;
	bool acked, session, retry, flushed, pmq, twt, to_group, no_ack;
	const struct b67_sta *sta;
	struct ieee80211_tx_info *info;
	struct sk_buff *skb = meta->skb;
	struct ieee80211_hdr *hdr;
	unsigned int ac;

	b67_tx_unmap(tx, meta);
	to_group = b67_tx_to_group(meta, stat);
	acked = b67_tx_acked(meta, stat);
	session = !acked && !meta->raw && b67_tx_session(tx, meta);
	retry = !acked && !meta->raw && b67_tx_retry(tx, meta, stat);
	flushed = !session && !retry && b67_tx_flushed(tx, meta, stat);
	pmq = !acked && stat && stat->supp_reason == B67_TXST_SUPP_PMQ &&
	      meta->slot < B67_STAS;
	/*
	 * Left at the end of a TWT service period: for the next one, or given
	 * up as one that failed. None comes before the first agreement, which
	 * gave the member's queues their data (b67_tx_twt_alloc()).
	 */
	twt = !acked && !meta->raw && stat &&
	      stat->supp_reason == B67_TXST_SUPP_TWT && meta->slot < B67_STAS &&
	      tx->q[B67_TXQ_TWT].meta && b67_tx_twt_retry(meta, stat);
	meta->skb = NULL;
	q->aqm_rd = (q->aqm_rd + 1) % B67_AQM_SLOTS;
	q->done++;
	if (!WARN_ON_ONCE(!tx->slot_pending[meta->slot]))
		tx->slot_pending[meta->slot]--;
	if (meta->slot < B67_STAS && !tx->slot_pending[meta->slot] &&
	    __test_and_clear_bit(meta->slot, tx->link_wait))
		b67_ap_rates_dirty(&tx->wl->ap);
	if (meta->ps) {
		if (!WARN_ON_ONCE(!tx->ps_pending[meta->slot]))
			tx->ps_pending[meta->slot]--;
		tx->ps_done++;
		if (IEEE80211_SKB_CB(skb)->flags & IEEE80211_TX_STATUS_EOSP)
			tx->ps_eosp++;
	}
	if (q == &tx->q[B67_TXQ_GROUP] &&
	    !WARN_ON_ONCE(!tx->group_pending[meta->bss]) &&
	    !--tx->group_pending[meta->bss])
		skb_queue_splice_tail_init(&tx->group_after[meta->bss],
					   &tx->group_out);
	if (meta->mic && !WARN_ON_ONCE(!tx->key_pending[meta->slot]))
		tx->key_pending[meta->slot]--;
	if (meta->ampdu) {
		ac = b67_tx_ac(skb);
		WRITE_ONCE(tx->flight[meta->slot][ac].done,
			   tx->flight[meta->slot][ac].done + 1);
	}
	if (meta->routable && !WARN_ON_ONCE(!tx->routed[meta->slot]))
		tx->routed[meta->slot]--;
	if (acked)
		q->acked++;
	if (meta->raw) {
		dev_kfree_skb_any(skb);
	} else if (to_group) {
		tx->regrouped++;
		__skb_queue_tail(group, skb);
	} else if ((pmq || twt || retry || flushed) && b67_tx_over(tx, meta)) {
		tx->gone_frames++;
		__skb_queue_tail(&tx->gone, skb);
	} else if (twt) {
		tx->twt_held++;
		tx->twt_back[tx->twt_of[meta->slot]]++;
		b67_tx_count_retries(tx, meta, stat);
		hdr = (void *)skb->data;
		if (meta->ampdu || !ieee80211_is_data(hdr->frame_control) ||
		    skb_queue_len(&tx->held[meta->slot]) < B67_TX_HELD_MAX)
			b67_tx_hold(tx, meta, skb, false);
		else
			b67_tx_filter(tx, skb, meta->slot, meta->gen, done);
	} else if (pmq) {
		b67_tx_count_retries(tx, meta, stat);
		sta = b67_tx_meta_sta(tx, meta);
		hdr = (void *)skb->data;
		if (meta->ampdu || (sta && b67_sta_keeps(sta, hdr)) ||
		    skb_queue_len(&tx->held[meta->slot]) < B67_TX_HELD_MAX) {
			__set_bit(meta->slot, tx->held_pmq);
			b67_skb_suppressed(skb,
					   READ_ONCE(ap->dozes[meta->slot]),
					   true);
			b67_tx_hold(tx, meta, skb, false);
		} else {
			b67_tx_filter(tx, skb, meta->slot, meta->gen, done);
		}
	} else if (retry || flushed) {
		b67_tx_hold(tx, meta, skb, flushed);
	} else {
		info = IEEE80211_SKB_CB(skb);
		no_ack = info->flags & IEEE80211_TX_CTL_NO_ACK;
		ieee80211_tx_info_clear_status(info);
		if (acked && !no_ack)
			info->flags |= IEEE80211_TX_STAT_ACK;
		else if (no_ack)
			info->flags |= IEEE80211_TX_STAT_NOACK_TRANSMITTED;
		if (session && !no_ack)
			b67_tx_give_up(tx, skb);
		b67_tx_cb_set(skb, meta->slot, meta->gen);
		b67_tx_report_rates(tx, info, meta, stat);
		__skb_queue_tail(done, skb);
	}
}

/* Slots between the oldest frame and that of the ID, or -1 */
static int b67_txq_find(const struct b67_txq *q, u16 id)
{
	unsigned int n = b67_txq_len(q), i;

	for (i = 0; i < n; i++)
		if (b67_txq_meta(q, q->aqm_rd + i)->id == id)
			return i;
	return -1;
}

/* The tries of a status, of MPDUs, at all of its rates */
static unsigned int b67_txs_tries(const struct b67_txstatus *stat)
{
	unsigned int i, tries = 0;

	for (i = 0; i < B67_STA_RATES; i++)
		tries += stat->rate_tries[i];
	return tries;
}

/*
 * Whether a status tells of its rates: one not suppressed, or one with tries
 * that the end of a TWT service period cut short. The clock ends that, not the
 * station, and its frames may get no other status: each service period begins
 * at the record's first rate again, and may be too short for the next one. The
 * tries before the other reasons may have failed for another cause: the station
 * dozed (PMQ), or the channel changed (CHAN). After one that failed (FAILED)
 * there are none, and with the rest none were seen (tx.md 5.3).
 */
static bool b67_txs_rated(const struct b67_txstatus *stat)
{
	return !stat->supp_reason ||
	       (stat->supp_reason == B67_TXST_SUPP_TWT && b67_txs_tries(stat));
}

/* The rates of a status of frames that were sent at the station's */
static void b67_tx_status_rates(struct b67_tx *tx, struct b67_sta *sta,
				const struct b67_txstatus *stat)
{
	unsigned int mpdus = stat->mpdus;
	struct b67_wl *wl = tx->wl;
	bool no_cts, due;
	u8 count;

	if (!sta || !b67_txs_rated(stat))
		return;
	if (stat->supp_reason) {
		/* Some of these MPDUs may never have been sent */
		mpdus = min(mpdus, b67_txs_tries(stat));
		b67_rc_cut(&sta->rc);
	}
	count = b67_txs_count(stat);
	no_cts = FIELD_GET(B67_TXS_W4_RTS, stat->raw[4]) &&
		 !FIELD_GET(B67_TXS_W4_CTS, stat->raw[4]);
	if (stat->mu)
		due = b67_rc_mu_status(&sta->rc, count, stat->rate_tries[0],
				       stat->mpdus_acked, no_cts);
	else
		due = b67_rc_status(&sta->rc, count, stat->rate_tries,
				    stat->rate_acked, mpdus, no_cts);
	if (due)
		b67_ap_rates_dirty(&wl->ap);
	/* Its rates past their start after a move, maybe */
	if (READ_ONCE(sta->readmit) && stat->mpdus_acked)
		b67_ofdma_settled(wl, sta);
}

/*
 * The time of a status on the air: of an HE MU PPDU each user's share, as of
 * its layout, of which all users were in each one known (ofdma-dl.md 6.1)
 */
static u32 b67_txs_us(const struct b67_txq *q,
		      const struct b67_txstatus *stat)
{
	u32 us = FIELD_GET(B67_TXS_W1_TIME, stat->raw[1]) * 2;

	if (stat->mu && q->layout)
		us /= q->layout->users;
	return us;
}

/*
 * The airtime of a status, for mac80211's fairness among the stations; with
 * the lock held, which keeps the station. All MPDUs of an A-MPDU are of the
 * first one's TID.
 */
static void b67_tx_airtime(struct b67_sta *sta,
			   const struct b67_tx_meta *meta, u32 us)
{
	if (!sta || !us)
		return;
	ieee80211_sta_register_airtime(b67_sta_to_sta(sta),
				       meta->skb->priority &
				       IEEE80211_QOS_CTL_TID_MASK, us, 0);
}

static void b67_air_add(struct b67_air *air, unsigned int mpdus, u32 us,
			const struct b67_txstatus *stat)
{
	air->sizes[b67_size(mpdus)]++;
	air->mpdus += mpdus;
	air->us += us;
	/* Of an A-MPDU or a user of an HE MU PPDU, its count; of one, its ACK */
	air->acked += stat->mpdus > 1 || stat->mu ?
		      stat->mpdus_acked :
		      (stat->acked || stat->mpdus_acked);
	if (stat->supp_reason)
		air->supp += mpdus;
	if (stat->mu) {
		air->mu++;
		air->mu_acked += FIELD_GET(B67_TXS_W2_MU_ACKED,
					   stat->raw[2]);
	}
}

/* For the counters: a status's MPDUs and time, of all and of the station */
static void b67_tx_air_count(struct b67_tx *tx, struct b67_sta *sta,
			     const struct b67_txstatus *stat, u32 us)
{
	unsigned int mpdus = max_t(unsigned int, stat->mpdus, 1);

	b67_air_add(&tx->air, mpdus, us, stat);
	if (sta)
		b67_air_add(&sta->air, mpdus, us, stat);
}

/*
 * The MPDUs by suppress reason (tx.md 5.3 [M]: 1 PMQ, 5 lifetime, 8 not tried
 * after a failure), and the first status of each reason since the up logged
 * whole, which gives its time.
 */
static void b67_tx_suppressed(struct b67_tx *tx, struct b67_txq *q,
			      const struct b67_txstatus *stat)
{
	unsigned int why = stat->supp_reason & 15;
	unsigned int qi = q - tx->q;

	q->suppressed += stat->mpdus;
	tx->supp_by[why] += stat->mpdus;
	if (tx->supp_logged & BIT(why))
		return;
	tx->supp_logged |= BIT(why);
	dev_info(tx->cdev, "TX status: the first of suppress reason %u since the up, on queue 0x%02x: %08x %08x %08x %08x, %08x %08x %08x %08x\n",
		 why, b67_txq_sel(qi), stat->raw[0], stat->raw[1],
		 stat->raw[2], stat->raw[3], stat->raw[4], stat->raw[5],
		 stat->raw[6], stat->raw[7]);
}

/*
 * A user's statuses of HE MU PPDUs without a block ack: none acked and an
 * empty scoreboard (ofdma-dl.md 6.3). The hardware sends a head that is not
 * acked in up to 7 of them, then alone (7), as the stock driver's users have
 * it (16.18.8). Users that ack as they should were seen with runs of them in
 * a row of 1 or 2 on average and of up to 14, at 100 to 1000 statuses of HE
 * MU PPDUs a second; a station whose frames sent alone were acked, but none
 * in HE MU PPDUs, with runs of thousands, for seconds. A user at an MCS that
 * its RU does not take has a run too, until its rates have gone down, a step
 * for each 16 of them (rc.c): on the upper RU one was at MCS 10 with none acked
 * that had most acked at MCS 7. So the first B67_MU_LOST_MAX of a run go to the
 * rates as others do, for five steps or so, and later ones are of the station,
 * not of its rates: they are kept from them, and once the run is
 * B67_MU_LOST_MS old the station is no user for a while, and its rates are by
 * what they do alone again at once (b67_rc_mu_end()). As each leave and join
 * holds the users' frames while theirs drain, the while is from
 * B67_MU_BENCH_MS, twice as long at each such run up to B67_MU_BENCH_MAX_MS,
 * until one of its MPDUs is acked in one again. It is a user again at a status
 * of its own acked alone after the while, in a run anew. One acked in such a
 * PPDU ends a run. One of none acked with a scoreboard, which may be of a PPDU
 * before (16.14 Q18), neither ends nor adds to it, nor do those sent alone.
 * With the lock held. Returns whether the status is kept from the rates.
 */
#define B67_MU_LOST_MAX			96
#define B67_MU_LOST_MS			250
#define B67_MU_BENCH_MS			1024
#define B67_MU_BENCH_MAX_MS		8192
static bool b67_tx_mu_run(struct b67_tx *tx, struct b67_sta *sta,
			  const struct b67_txstatus *stat)
{
	struct b67_wl *wl = tx->wl;

	if (!sta || !b67_txs_rated(stat))
		return false;
	if (!stat->mu) {
		if (sta->mu_benched && (stat->acked || stat->mpdus_acked) &&
		    time_after_eq(jiffies, sta->mu_until)) {
			WRITE_ONCE(sta->mu_benched, false);
			sta->mu_run = 0;
			b67_ap_ofdma_dirty(&wl->ap);
		}
		return false;
	}
	if (stat->mpdus_acked) {
		sta->mu_run = 0;
		sta->mu_bench_ms = 0;
		return false;
	}
	if (stat->ba_bitmap)
		return false;
	sta->air.mu_lost++;
	/* Whether the other user's was done, and whether it sent a CTS */
	sta->air.mu_lost_pair += FIELD_GET(B67_TXS_W4_CLASS, stat->raw[4]) ==
				 B67_TXS_CLASS_MU_DONE;
	sta->air.mu_lost_cts += !!FIELD_GET(B67_TXS_W4_CTS, stat->raw[4]);
	if (!sta->mu_run++) {
		sta->air.mu_runs++;
		sta->mu_since = jiffies;
	}
	sta->air.mu_run_max = max(sta->air.mu_run_max, sta->mu_run);
	if (sta->mu_run <= B67_MU_LOST_MAX)
		return false;
	if (!sta->mu_benched &&
	    time_after_eq(jiffies, sta->mu_since +
			  msecs_to_jiffies(B67_MU_LOST_MS))) {
		sta->mu_bench_ms = clamp_t(unsigned int, 2 * sta->mu_bench_ms,
					   B67_MU_BENCH_MS,
					   B67_MU_BENCH_MAX_MS);
		sta->mu_until = jiffies + msecs_to_jiffies(sta->mu_bench_ms);
		WRITE_ONCE(sta->mu_benched, true);
		b67_rc_mu_end(&sta->rc);
		sta->air.mu_benched++;
		b67_ap_ofdma_dirty(&wl->ap);
	}
	sta->air.mu_unrated++;
	return true;
}

/*
 * A status of a frame of 0x25. Those of an admission are in the layout of a
 * host frame's, those of an eviction in that of a trigger's; neither is of an
 * exchange on the air (ofdma-ul.md 9.2, 9.2.1 [M, I]). Nothing to reclaim.
 *
 * They come in the order of the posts (S4b's 24 of 24), but not always one
 * per frame: stock's S5 had 55 statuses of its 56 posts, 42 of them in the
 * layout of a trigger's (9.2 [M]). A status of N frames (w0 bits 14:8, as a
 * host frame's, tx.md 5.1, 5.2 [M]) has the frame ID of the first, and is
 * also of the N - 1 posts after it, in the order of the posts: those of 0x25
 * do not have consecutive IDs, as the counter is of all queues. b67's 4 of 4
 * such were of 2 frames, each at an admission: the zeros after the first
 * user's record, and the second user's record. Those of an eviction, in the
 * layout of a trigger's, had 1 there in all of b67's. A frame before one that
 * came back is counted lost, and the last one is kept: what it was, and
 * whether triggers were sent meanwhile.
 */
static void b67_tx_ul_back(struct b67_tx *tx,
			   const struct b67_txstatus *stat)
{
	struct b67_tx_ul *ul = &tx->ul;
	unsigned int i, n;

	for (i = ul->rd; i != ul->wr; i++) {
		if (ul->post[i % B67_UL_BUFS].id != stat->cookie)
			continue;
		if (i != ul->rd) {
			ul->lost_post = ul->post[(i - 1) % B67_UL_BUFS];
			ul->lost_trigs = ul->trig_statuses -
					 ul->lost_post.trigs;
			ul->lost_w0[0] = ul->last[0];
			ul->lost_w0[1] = stat->raw[0];
		}
		/* Of none taken as of one; of no more than are in flight */
		n = clamp_t(unsigned int, stat->mpdus, 1, ul->wr - i);
		ul->lost += i - ul->rd;
		ul->rd = i + n;
		ul->back += n;
		ul->not_one += stat->mpdus != 1;
		memcpy(ul->last, stat->raw, sizeof(ul->last));
		return;
	}
	ul->no_frame++;
}

/*
 * A per-user status of a trigger of the microcode's (ofdma-ul.md 9.3 [M]):
 * not of a host frame, nothing to reclaim. What it has of the trigger is kept
 * for the user's slot, which is its index (b67_ul_user).
 */
static void b67_tx_ul_trig_status(struct b67_tx *tx,
				  const struct b67_txstatus *stat)
{
	struct b67_tx_ul *ul = &tx->ul;
	const u32 *w = stat->raw;
	unsigned int users = FIELD_GET(B67_UL_TRIG_W0_USERS, w[0]);
	unsigned int index = FIELD_GET(B67_UL_TRIG_W3_INDEX, w[3]);
	unsigned int unk = FIELD_GET(B67_UL_TRIG_W3_UNK, w[3]);
	u8 count = FIELD_GET(B67_UL_TRIG_COOKIE_COUNT, stat->cookie);
	u8 step = count - ul->trig_at;
	struct b67_ul_trig *t;

	if (!ul->trig_statuses ||
	    count != FIELD_GET(B67_UL_TRIG_COOKIE_COUNT, ul->trig_cookie))
		ul->trig_events++;
	/*
	 * The count steps by one a trigger (9.3 [M]); a step of more than half
	 * its range is taken as one back, of a status that came late, and the
	 * next steps are from the count before it
	 */
	if (!ul->trig_statuses) {
		ul->trig_count++;
		ul->trig_at = count;
	} else if (step > U8_MAX / 2) {
		ul->trig_back++;
	} else {
		ul->trig_count += step;
		ul->trig_at = count;
	}
	ul->trig_statuses++;
	ul->trig_cookie = stat->cookie;
	ul->trig_by[min_t(unsigned int, users, B67_UL_USERS_MAX)]++;
	ul->trig_unk_stock += unk == B67_UL_TRIG_UNK_STOCK;
	ul->trig_unk_seen |= BIT(unk);
	memcpy(ul->trig_last, w, sizeof(ul->trig_last));
	if (index >= B67_STAS || !test_bit(index, ul->users)) {
		ul->trig_other++;
		return;
	}
	write_seqcount_begin(&ul->seq);
	t = &ul->trig[index][ul->trig_n[index] % B67_UL_TRIGS];
	t->ci = FIELD_GET(B67_UL_TRIG_W1_CI_LO, w[1]) |
		(u64)FIELD_GET(B67_UL_TRIG_W2_CI_HI, w[2]) << 16;
	t->ui = w[3] & B67_UL_TRIG_W3_UI;
	t->rssi = FIELD_GET(B67_UL_TRIG_W6_RSSI, w[6]);
	ul->trig_n[index]++;
	write_seqcount_end(&ul->seq);
	ul->trig_mpdus[index] += FIELD_GET(B67_UL_TRIG_W4_MPDUS, w[4]);
	ul->trig_nulls[index] += FIELD_GET(B67_UL_TRIG_W5_NULLS, w[5]);
}

/*
 * The frames of a queue that a status ends, from the oldest on: its count of
 * them, as far as one PPDU can have them: of one station, in sessions or not
 */
static unsigned int b67_txs_frames(struct b67_tx *tx,
				   const struct b67_txq *q,
				   const struct b67_txstatus *stat)
{
	const struct b67_tx_meta *meta, *first = b67_txq_meta(q, q->aqm_rd);
	unsigned int i, n = min_t(unsigned int, stat->mpdus, b67_txq_len(q));

	for (i = 1; i < n; i++) {
		meta = b67_txq_meta(q, q->aqm_rd + i);
		if (meta->slot != first->slot || meta->ampdu != first->ampdu) {
			tx->status_odd++;
			return i;
		}
	}
	return n;
}

static void b67_tx_handle(struct b67_tx *tx,
			  struct b67_txstatus *stat,
			  struct sk_buff_head *done,
			  struct sk_buff_head *group)
{
	unsigned int queue = FIELD_GET(B67_TXH_COOKIE_QUEUE, stat->cookie);
	unsigned int qi = b67_txq_of(queue);
	const struct b67_tx_meta *meta;
	struct b67_sta *sta;
	struct b67_txq *q;
	unsigned int i, n;
	int skip;
	u32 us;

	/* Only with ax_ulofdma: 0x25 is no queue of frames without */
	if (tx->ul.buf && queue == B67_UL_QUEUE) {
		b67_tx_ul_back(tx, stat);
		return;
	}
	if (tx->ul.buf && (stat->cookie & B67_UL_TRIG_COOKIE) ==
	    B67_UL_TRIG_COOKIE) {
		b67_tx_ul_trig_status(tx, stat);
		return;
	}
	if (qi >= B67_TXQS_ALL) {
		tx->status_no_frame++;
		return;
	}
	q = &tx->q[qi];
	/*
	 * Of a user of an HE MU PPDU (ofdma-dl.md 6.2, 7): read as one with
	 * rate blocks, it has the sent and acked MPDUs, the RU and the rate as
	 * tries. A head MPDU that is not acked the hardware sends again in up
	 * to 7 of them, then alone at the entry of w3[29:28] on. With
	 * ax_dlofdma alone: no SU status of the stock driver's has the bit
	 * (6.3, 16.17.6), and without it there are none of HE MU PPDUs. Not
	 * b67_ofdma_on(): one may come after the BSS went to 20 MHz.
	 */
	stat->mu = (stat->raw[4] & B67_TXS_W4_MU) && b67_modparam_ax_dlofdma;
	if (stat->mu) {
		memset(stat->rate_tries, 0, sizeof(stat->rate_tries));
		stat->rate_tries[0] = FIELD_GET(B67_TXS_W2_MU_SENT,
						stat->raw[2]);
		stat->mpdus_acked = FIELD_GET(B67_TXS_W2_MU_ACKED,
					      stat->raw[2]);
	}
	skip = b67_txq_find(q, stat->cookie);
	if (skip < 0) {
		tx->status_no_frame++;
		return;
	}
	q->refills += q->rung;
	q->rung = false;
	/* The frames before it got no status */
	q->lost += skip;
	for (i = 0; i < skip; i++)
		b67_txq_complete(tx, q, NULL, done, group);
	/*
	 * The stock driver posts a suppressed frame again under its ID, or a
	 * group frame on 0x24. Here one to a station that dozes is held, as is
	 * one that was not tried, a group frame is posted again, others are
	 * without an ACK.
	 */
	if (stat->supp_reason)
		b67_tx_suppressed(tx, q, stat);
	meta = b67_txq_meta(q, q->aqm_rd);
	sta = b67_tx_meta_sta(tx, meta);
	us = b67_txs_us(q, stat);
	if (!b67_tx_mu_run(tx, sta, stat) && meta->rates)
		b67_tx_status_rates(tx, sta, stat);
	b67_tx_airtime(sta, meta, us);
	b67_tx_air_count(tx, sta, stat, us);
	n = b67_txs_frames(tx, q, stat);
	if (n)
		b67_txq_block_ack(q, stat);
	for (i = 0; i < n; i++) {
		stat->mpdu_index = i;
		b67_txq_complete(tx, q, stat, done, group);
	}
}

/*
 * The next package of the TX status FIFO, four words of XMITSTAT_0..3, if bit
 * 0 of the first one says that it is there. Not all ones, as of a core that
 * does not answer.
 */
static bool b67_txs_package(struct b67_wl *wl, u32 *w)
{
	static const u16 reg[] = {
		B67_MMIO_XMITSTAT_0, B67_MMIO_XMITSTAT_1,
		B67_MMIO_XMITSTAT_2, B67_MMIO_XMITSTAT_3,
	};
	int i;

	w[0] = b67_read32(wl, reg[0]);
	if (!(w[0] & B67_TXS_VALID) || w[0] == U32_MAX)
		return false;
	for (i = 1; i < ARRAY_SIZE(reg); i++)
		w[i] = b67_read32(wl, reg[i]);
	return true;
}

/*
 * One TX status, in the AC microcode's layout (tx.md 5.2): two packages of
 * four words, @w and @w2, the first of which has bit 1 of its first word set.
 *
 * In the first package word 0 holds the frame ID in its high half and the
 * status bits in its low half, words 2 and 3 the transmit attempts at rate
 * blocks 0-1 and 2-3, in bits 7:0 and 23:16, as the hybrid 6.30.223 reports
 * them under 832. On a frame with FIX_RATE, one block, bits 23:16 read 1
 * once it is acknowledged, which is not an attempt: rate_tries[0] is block
 * 0's alone, and b67_tx_report_rates() takes the others only of a frame at
 * the slot's rate record.
 *
 * A status covers bits 14:8 of word 0 MPDUs, posted in a row from the frame
 * ID on; bits 15:8 and 31:24 of words 2 and 3 count the acknowledged ones
 * at each rate. Word 1 holds the sequence number of the first, and words 1
 * and 2 of the second package the block ack bitmap from it on, as the
 * agcombo's 7.14.43 reports its A-MPDUs (router-data/vd625-agcombo/
 * rxtx-1s-ht-ampdu.zip).
 */
static void b67_txs_fill(struct b67_txstatus *stat, const u32 *w,
			 const u32 *w2)
{
	u32 block;
	int i;

	memset(stat, 0, sizeof(*stat));
	for (i = 0; i < 4; i++) {
		stat->raw[i] = w[i];
		stat->raw[i + 4] = w2[i];
	}
	stat->cookie = FIELD_GET(B67_TXS_W0_COOKIE, w[0]);
	stat->acked = !!(w[0] & B67_TXS_W0_ACKED);
	stat->supp_reason = FIELD_GET(B67_TXS_W0_SUPP, w[0]);
	for (i = 0; i < B67_STA_RATES; i++) {
		block = w[2 + i / 2] >> (i % 2 ? 16 : 0);
		stat->rate_tries[i] = block & 0xff;
		stat->rate_acked[i] = (block >> 8) & 0xff;
		stat->mpdus_acked += stat->rate_acked[i];
	}
	stat->mpdus = FIELD_GET(B67_TXS_W0_MPDUS, w[0]);
	stat->ba_ssn = w[1] & IEEE80211_MAX_SN;
	stat->ba_bitmap = stat->raw[5] | ((u64)stat->raw[6] << 32);
}

/*
 * The FIFO is read to empty, into the ring of those to handle, so that none
 * wait in it for a later poll: it holds at least 12 statuses, how many more
 * and what it does when full are not known. Each status begins at its first
 * package: one without its second is lost alone, not those after it, and a
 * second one that comes later finds its first.
 */
static void b67_tx_status_read(struct b67_tx *tx)
{
	unsigned int i, n = 0;
	u32 w[4];

	for (i = 0; i < 2 * B67_TXS_MAX; i++) {
		if (tx->txs_wr - tx->txs_rd == B67_TXS_MAX ||
		    !b67_txs_package(tx->wl, w))
			break;
		if (w[0] & B67_TXS_FIRST) {
			tx->status_odd += tx->txs_half;
			memcpy(tx->txs_pkg, w, sizeof(w));
			tx->txs_half = true;
		} else if (tx->txs_half) {
			b67_txs_fill(&tx->txs[tx->txs_wr++ % B67_TXS_MAX],
				     tx->txs_pkg, w);
			tx->txs_half = false;
			n++;
		} else {
			tx->status_odd++;
		}
	}
	if (tx->txs_wr - tx->txs_rd == B67_TXS_MAX)
		tx->txs_full++;
	tx->txs_read_max = max(tx->txs_read_max, n);
	tx->txs_reads[n < 4 ? 0 : n < 12 ? 1 : n < 32 ? 2 : 3]++;
}

/* One of those read, with the lock held */
static void b67_tx_status_one(struct b67_tx *tx,
			      struct b67_txstatus *stat,
			      struct sk_buff_head *done,
			      struct sk_buff_head *group)
{
	unsigned int n = tx->status++ % B67_TXS_LOG;
	const u32 *w = stat->raw;

	memcpy(tx->log[n].w, w, sizeof(tx->log[n].w));
	if (tx->status_logged < modparam_ax_tx_log) {
		tx->status_logged++;
		dev_info(tx->cdev, "TX status: %08x %08x %08x %08x, %08x %08x %08x %08x\n",
			 w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
	}
	b67_tx_handle(tx, stat, done, group);
	if (b67_modparam_ax_staps && w[0] & B67_TXS_W0_PM_INDICATED)
		tx->status_pm++;
}

/*
 * The frames whose statuses are handled in one hold of the lock, as many as
 * mac80211 gets in one of wl->rx_lock: the statuses of few frames share it,
 * and one of a long A-MPDU has it to itself, or after at most this less one
 */
#define B67_TXS_LOCK_FRAMES	16

/* At most @budget of those read */
static void __b67_tx_status(struct b67_tx *tx,
			    struct sk_buff_head *done,
			    struct sk_buff_head *group,
			    unsigned int budget)
{
	struct b67_txstatus *stat;
	unsigned int n;

	while (budget && tx->txs_rd != tx->txs_wr) {
		spin_lock_bh(&tx->lock);
		for (n = 0; n < B67_TXS_LOCK_FRAMES && budget &&
		     tx->txs_rd != tx->txs_wr; budget--) {
			stat = &tx->txs[tx->txs_rd++ % B67_TXS_MAX];
			/* One of no frames counts as of one */
			n += max_t(unsigned int, stat->mpdus, 1);
			b67_tx_status_one(tx, stat, done, group);
		}
		spin_unlock_bh(&tx->lock);
	}
}

/*
 * In the TX NAPI's poll: the FIFO is read, and at most @budget of the
 * statuses are handled. Returns whether some are left for the next poll.
 */
bool b67_tx_status(struct b67_tx *tx, struct sk_buff_head *done,
		   unsigned int budget)
{
	struct sk_buff_head group;
	struct sk_buff *skb;

	__skb_queue_head_init(&group);
	__skb_queue_head_init(&tx->gone);
	tx->given_up_last = NULL;
	b67_tx_status_read(tx);
	__b67_tx_status(tx, done, &group, budget);
	if (wq_has_sleeper(&tx->drained))
		wake_up_all(&tx->drained);
	ieee80211_purge_tx_queue(tx->hw, &tx->gone);
	skb_queue_walk(&group, skb)
		IEEE80211_SKB_CB(skb)->flags |=
			IEEE80211_TX_CTL_SEND_AFTER_DTIM;
	b67_tx_frames(tx, &group);
	/*
	 * Those that waited behind 0x24's, after any that went there again: the
	 * statuses above alone put them in the list
	 */
	if (!skb_queue_empty(&tx->group_out)) {
		spin_lock_bh(&tx->lock);
		skb_queue_splice_init(&tx->group_out, &group);
		b67_tx_group_late(tx, &group);
		spin_unlock_bh(&tx->lock);
		b67_tx_frames(tx, &group);
	}
	return tx->txs_rd != tx->txs_wr;
}

/* How many frames are held, of all stations */
unsigned int b67_tx_held(struct b67_tx *tx)
{
	return READ_ONCE(tx->held_frames);
}

/* Whether so many wait for a wake that those of one more station do not */
bool b67_tx_doze_full(struct b67_tx *tx)
{
	return READ_ONCE(tx->held_dozes) >= B67_TX_DOZED_MAX;
}

/* Whether some are held but those that wait for a station's wake */
bool b67_tx_came_back(struct b67_tx *tx)
{
	return READ_ONCE(tx->held_frames) != READ_ONCE(tx->held_dozes);
}

/* How many TX statuses had PM indicated, with ax_staps */
unsigned int b67_tx_status_pm(struct b67_tx *tx)
{
	return READ_ONCE(tx->status_pm);
}

/*
 * Whether a station may have held frames, without the lock. Its flags are only
 * set while some are held. One held after this is seen at the next pass, which
 * the TX status that holds it kicks.
 */
bool b67_tx_slot_held(struct b67_tx *tx, u8 slot)
{
	return !skb_queue_empty_lockless(&tx->held[slot]) ||
	       test_bit(slot, tx->held_pmq) || test_bit(slot, tx->held_first);
}

static bool b67_tx_is_of(struct ieee80211_hdr *hdr, u8 tid)
{
	return b67_is_qos_data(hdr->frame_control) &&
	       ieee80211_get_tid(hdr) == tid;
}

/*
 * Whether QoS data of the TID to the slot (of @addr) is held, waits for room
 * or a pause's end (b67_tx_frame()) or is in flight, from which a status
 * could hold some, but frames of our own, which go once (meta->raw). Not those
 * that are on their way from one list to another outside the lock: the
 * interrupt thread takes the held ones under the mutex (b67_tx_again()),
 * b67_tx_drain() those that waited under the pull lock; the callers have
 * both.
 */
bool b67_tx_tid_busy(struct b67_tx *tx, u8 slot, const u8 *addr, u8 tid)
{
	const struct b67_tx_meta *meta;
	struct ieee80211_hdr *hdr;
	const struct b67_txq *q;
	struct sk_buff *skb;
	bool busy = false;
	unsigned int i, j;

	spin_lock_bh(&tx->lock);
	skb_queue_walk(&tx->held[slot], skb)
		busy |= b67_tx_is_of((void *)skb->data, tid);
	skb_queue_walk(&tx->waiting, skb) {
		hdr = (void *)skb->data;
		busy |= ether_addr_equal(hdr->addr1, addr) &&
			b67_tx_is_of(hdr, tid);
	}
	for (i = 0; i < B67_TXQS_ALL && !busy; i++) {
		q = &tx->q[i];
		for (j = 0; j < b67_txq_len(q) && !busy; j++) {
			meta = b67_txq_meta(q, q->aqm_rd + j);
			busy = !meta->raw && meta->slot == slot &&
			       b67_tx_is_of((void *)(meta->skb->data +
						     sizeof(struct b67_txhdr)),
					    tid);
		}
	}
	spin_unlock_bh(&tx->lock);
	return busy;
}

static void __b67_tx_held_take(struct b67_tx *tx, u8 slot,
			       struct sk_buff_head *list)
{
	tx->held_frames -= skb_queue_len(&tx->held[slot]);
	skb_queue_splice_init(&tx->held[slot], list);
	tx->held_dozes -= tx->held_doze[slot];
	tx->held_doze[slot] = 0;
	__clear_bit(slot, tx->held_pmq);
	__clear_bit(slot, tx->held_first);
}

static void b67_tx_held_take(struct b67_tx *tx, u8 slot,
			     struct sk_buff_head *list)
{
	__skb_queue_head_init(list);
	spin_lock_bh(&tx->lock);
	__b67_tx_held_take(tx, slot, list);
	spin_unlock_bh(&tx->lock);
}

/*
 * Ones that could not go yet, as they were: @pmq if some were suppressed,
 * @first if newer ones wait for some
 */
static void b67_tx_held_back(struct b67_tx *tx, u8 slot,
			     struct sk_buff_head *list, bool pmq, bool first)
{
	spin_lock_bh(&tx->lock);
	tx->held_frames += skb_queue_len(list);
	skb_queue_splice(list, &tx->held[slot]);
	if (pmq)
		__set_bit(slot, tx->held_pmq);
	if (first)
		__set_bit(slot, tx->held_first);
	spin_unlock_bh(&tx->lock);
}

/* A last check: those of another one are not held, see b67_tx_leave() */
static bool b67_tx_is_to(const struct sk_buff *skb,
			 const struct b67_sta *sta)
{
	const struct ieee80211_hdr *hdr = (void *)skb->data;

	return ether_addr_equal(hdr->addr1, b67_sta_to_sta(sta)->addr);
}

/*
 * To a station that is awake: they are posted again, if there are any. Those
 * that newer ones wait for do it for what is in flight, some of which may come
 * back. Those that find no place in the queue, or TX closed, stay held, for a
 * status or b67_tx_open(). With the pull lock held, as the pulls on another CPU
 * would post newer ones between them: the hardware makes no A-MPDU of such a
 * mix, and the station drops the older ones, which are behind its window, and
 * ends the session. They are looked at with it held too: while this waits for
 * it, more may come back. Returns how often one of them has been suppressed
 * since the station's last word that it dozes, the most of all. Its counts are
 * added with the lock held, as the TX statuses' run at once.
 */
unsigned int b67_tx_again(struct b67_tx *tx, struct b67_sta *sta)
{
	u8 doze = READ_ONCE(tx->wl->ap.dozes[sta->slot]);
	unsigned int gone = 0, again = 0, reposted = 0, times, most = 0, i;
	unsigned int by[B67_TX_SUPPRESSED_MAX] = {};
	bool pmq, first, flushed;
	struct sk_buff_head held;
	struct sk_buff *skb;
	int err;

	__skb_queue_head_init(&held);
	spin_lock_bh(&tx->wl->pull_lock);
	spin_lock_bh(&tx->lock);
	pmq = test_bit(sta->slot, tx->held_pmq);
	first = test_bit(sta->slot, tx->held_first);
	/* What is in flight for longer than that has lost its TX status */
	if (first && tx->slot_pending[sta->slot] &&
	    time_before(jiffies, tx->held_since[sta->slot] +
				 msecs_to_jiffies(B67_TX_AGAIN_MS))) {
		spin_unlock_bh(&tx->lock);
		spin_unlock_bh(&tx->wl->pull_lock);
		return 0;
	}
	__b67_tx_held_take(tx, sta->slot, &held);
	spin_unlock_bh(&tx->lock);
	while ((skb = __skb_dequeue(&held))) {
		if (!b67_tx_is_to(skb, sta)) {
			gone++;
			ieee80211_free_txskb(tx->hw, skb);
			continue;
		}
		times = b67_skb_suppressed(skb, doze, false);
		most = max(most, times);
		flushed = b67_skb_reposts(skb, B67_REPOST_FLUSHED);
		err = b67_tx_frame(tx, skb, READ_ONCE(tx->allowed), sta,
				   B67_TX_F_AGAIN);
		if (err == -EAGAIN) {
			__skb_queue_head(&held, skb);
			b67_tx_held_back(tx, sta->slot, &held, pmq, first);
			break;
		}
		if (times)
			by[min_t(unsigned int, times, ARRAY_SIZE(by)) - 1]++;
		if (!flushed)
			again++;
		else if (!err)
			reposted++;
		if (err)
			ieee80211_free_txskb(tx->hw, skb);
	}
	spin_lock_bh(&tx->lock);
	tx->gone_frames += gone;
	tx->again += again;
	for (i = 0; i < ARRAY_SIZE(by); i++)
		tx->again_by[i] += by[i];
	tx->flushed += reposted;
	spin_unlock_bh(&tx->lock);
	spin_unlock_bh(&tx->wl->pull_lock);
	return most;
}

/*
 * Frames that wait for a wake are not in flight, but mac80211 counts their
 * airtime so until they are done (AQL), and with enough of it gives no station
 * of the access category a frame. It takes off what a frame has as it is freed:
 * @air is one for that alone, a header with the addresses of theirs, @est their
 * sum in the unit of tx_time_est. Not a clone of a frame: with it mac80211
 * would free the other MSDUs of an A-MSDU. It has no way to count them again
 * as they go out after the wake.
 */
static void b67_tx_unpend(struct b67_tx *tx, struct sk_buff *air,
			  unsigned int ac, unsigned int est)
{
	unsigned int part;

	skb_set_queue_mapping(air, ac);
	for (; est; est -= part) {
		part = min(est, 1023U);
		IEEE80211_SKB_CB(air)->tx_time_est = part;
		ieee80211_free_txskb(tx->hw, skb_get(air));
	}
}

/*
 * To one that dozes: b67_sta_keeps() says which stay, for b67_tx_again()
 * at its wake, before newer ones. mac80211 would keep 64 of an access category
 * (STA_MAX_TX_BUFFER), drop the others, and send newer ones first, past which
 * the station takes none of the older numbers. The others are mac80211's.
 * Returns the TIDs of those that stay and came since the last call.
 */
unsigned long b67_tx_doze(struct b67_tx *tx, struct b67_sta *sta,
			  struct sk_buff_head *done)
{
	struct sk_buff_head *held = &tx->held[sta->slot];
	u16 *dozed = &tx->held_doze[sta->slot];
	unsigned int est[IEEE80211_NUM_ACS] = {};
	struct sk_buff *skb, *tmp, *air = NULL;
	struct ieee80211_tx_info *info;
	struct ieee80211_hdr *hdr;
	unsigned long tids = 0;
	unsigned int n = 0, more = 0, ac;

	spin_lock_bh(&tx->lock);
	if (skb_queue_len(held) == *dozed)
		goto unlock;
	/* Without it their airtime counts on until they are done */
	air = dev_alloc_skb(sizeof(struct ieee80211_hdr_3addr));
	skb_queue_walk_safe(held, skb, tmp) {
		if (n++ < *dozed)
			continue;
		hdr = (void *)skb->data;
		if (b67_sta_keeps(sta, hdr)) {
			more++;
			tids |= BIT(ieee80211_get_tid(hdr));
			if (!air)
				continue;
			if (!air->len)
				skb_put_data(air, hdr,
					     sizeof(struct ieee80211_hdr_3addr));
			info = IEEE80211_SKB_CB(skb);
			est[skb_get_queue_mapping(skb)] += info->tx_time_est;
			info->tx_time_est = 0;
			continue;
		}
		__skb_unlink(skb, held);
		tx->held_frames--;
		b67_tx_filter(tx, skb, sta->slot, tx->gen[sta->slot], done);
	}
	tx->dozed += more;
	tx->held_dozes += more;
	*dozed += more;
	if (*dozed) {
		__set_bit(sta->slot, tx->held_first);
	} else {
		__clear_bit(sta->slot, tx->held_pmq);
		__clear_bit(sta->slot, tx->held_first);
	}
unlock:
	spin_unlock_bh(&tx->lock);
	for (ac = 0; air && ac < IEEE80211_NUM_ACS; ac++)
		b67_tx_unpend(tx, air, ac, est[ac]);
	consume_skb(air);
	return tids;
}

/*
 * It is awake: they wait for b67_tx_again() now, which TX statuses kick the
 * thread for (b67_tx_came_back()), and that for what is in flight; or for
 * b67_tx_doze() anew
 */
void b67_tx_undoze(struct b67_tx *tx, u8 slot)
{
	spin_lock_bh(&tx->lock);
	tx->held_dozes -= tx->held_doze[slot];
	tx->held_doze[slot] = 0;
	tx->held_since[slot] = jiffies;
	spin_unlock_bh(&tx->lock);
}

/* To one that dozes: they are mac80211's */
void b67_tx_filtered(struct b67_tx *tx, u8 slot,
		     struct sk_buff_head *done)
{
	struct sk_buff_head held;
	struct sk_buff *skb;

	b67_tx_held_take(tx, slot, &held);
	/* For its counts, as the TX statuses' */
	spin_lock_bh(&tx->lock);
	while ((skb = __skb_dequeue(&held)))
		b67_tx_filter(tx, skb, slot, tx->gen[slot], done);
	spin_unlock_bh(&tx->lock);
}

/* To one that leaves, or whose key does, or that does not wake */
void b67_tx_drop(struct b67_tx *tx, u8 slot)
{
	struct sk_buff_head held;

	b67_tx_held_take(tx, slot, &held);
	ieee80211_purge_tx_queue(tx->hw, &held);
}

/* Returns the control word it found */
static u32 b67_tx_engine_init(struct b67_wl *wl, u16 engine,
			      unsigned int i, dma_addr_t ring)
{
	u32 ctl;

	b67_write32(wl, B67_MMIO_INDQSEL, b67_tx_queue(i));
	ctl = b67_read32(wl, engine + B67_DMA64_TXCTL);
	b67_write32(wl, engine + B67_DMA64_TXCTL, B67_TX_CTL_SETUP);
	b67_write32(wl, engine + B67_DMA64_TXRINGLO, lower_32_bits(ring));
	b67_write32(wl, engine + B67_DMA64_TXRINGHI, 0);
	b67_read32(wl, engine + B67_DMA64_TXCTL);
	b67_write32(wl, engine + B67_DMA64_TXCTL, B67_TX_CTL);
	return ctl;
}

/* UL OFDMA's, with 0x25's rings at their start as the init writes them */
static void b67_tx_ul_reset(struct b67_tx *tx)
{
	struct b67_tx_ul *ul = &tx->ul;
	unsigned int ring = b67_tx_ring(B67_UL_QUEUE), slot;

	memset(&ul->state, 0, sizeof(ul->state));
	for (slot = 0; slot < B67_STAS; slot++)
		b67_tx_ul_clear(tx, slot);
	memset(tx->ring[ring], 0,
	       B67_XMT_SLOTS * sizeof(struct b67_dmadesc64));
	memset(tx->ring[ring] + B67_TX_AQM_RING, 0,
	       B67_AQM_SLOTS * sizeof(struct b67_dmadesc64));
}

static void b67_tx_reset(struct b67_tx *tx)
{
	unsigned int i;

	atomic_set(&tx->frames, 0);
	atomic_set(&tx->dropped, 0);
	/* With the TX NAPI disabled */
	memset(&tx->fifo, 0, sizeof(tx->fifo));
	memset(&tx->state, 0, sizeof(tx->state));
	memset(&tx->pending, 0, sizeof(tx->pending));
	memset(&tx->stats, 0, sizeof(tx->stats));
	tx->qsel = U32_MAX;
	memset(tx->route, B67_TXQ_BE, sizeof(tx->route));
	if (tx->ul.buf)
		b67_tx_ul_reset(tx);
	for (i = 0; i < B67_TXQS_ALL; i++) {
		struct b67_txq *q = &tx->q[i];

		memset(&q->state, 0, sizeof(q->state));
		memset(q->xmt, 0, B67_XMT_SLOTS * sizeof(*q->xmt));
		memset(q->aqm, 0, B67_AQM_SLOTS * sizeof(*q->aqm));
	}
}

/* Before RCV0, which selects queue 0x20 again */
void b67_tx_init(struct b67_tx *tx)
{
	struct b67_wl *wl = tx->wl;
	unsigned int i, odd = 0;
	u32 ctl;

	spin_lock_bh(&tx->lock);
	b67_tx_reset(tx);
	spin_unlock_bh(&tx->lock);
	for (i = 0; i < B67_TX_QUEUES; i++) {
		ctl = b67_tx_engine_init(wl, B67_MMIO_XMT, i,
					 tx->ring_dma[i]);
		if (ctl != B67_TX_CTL_CS)
			odd++;
	}
	b67_write16(wl, B67_MMIO_UNK_940, 1);
	for (i = 0; i < B67_TX_QUEUES; i++) {
		ctl = b67_tx_engine_init(wl, B67_MMIO_AQM, i,
					 tx->ring_dma[i] +
					 B67_TX_AQM_RING);
		if (ctl != B67_TX_CTL_CS)
			odd++;
	}
	spin_lock_bh(&tx->lock);
	tx->on = true;
	spin_unlock_bh(&tx->lock);

	dev_info(tx->cdev, "TX DMA: XMT and AQM of %u queues on empty rings, %u engines not at 0x%08x before; queue 0x%02x control 0x%08x / 0x%08x, status 0x%08x / 0x%08x\n",
		 B67_TX_QUEUES, odd, B67_TX_CTL_CS,
		 b67_tx_queue(B67_TX_QUEUES - 1),
		 b67_read32(wl, B67_MMIO_XMT + B67_DMA64_TXCTL),
		 b67_read32(wl, B67_MMIO_AQM + B67_DMA64_TXCTL),
		 b67_read32(wl, B67_MMIO_XMT + B67_DMA64_TXSTATUS),
		 b67_read32(wl, B67_MMIO_AQM + B67_DMA64_TXSTATUS));
}

/* The frames in flight, which no status came for */
static void b67_tx_purge(struct b67_tx *tx)
{
	struct b67_tx_meta *meta;
	unsigned int i, n = 0;

	for (i = 0; i < B67_TXQS_ALL; i++) {
		struct b67_txq *q = &tx->q[i];

		while (b67_txq_len(q)) {
			meta = b67_txq_meta(q, q->aqm_rd);
			b67_tx_unmap(tx, meta);
			if (meta->raw)
				dev_kfree_skb_any(meta->skb);
			else
				ieee80211_free_txskb(tx->hw, meta->skb);
			meta->skb = NULL;
			q->aqm_rd = (q->aqm_rd + 1) % B67_AQM_SLOTS;
			n++;
		}
	}
	for (i = 0; i < B67_STAS; i++)
		b67_tx_drop(tx, i);
	memset(&tx->pending, 0, sizeof(tx->pending));
	memset(tx->flight, 0, sizeof(tx->flight));
	if (n)
		dev_info(tx->cdev, "%u TX frames without a status\n", n);
}

/* With the MAC suspended, before RCV0 is stopped */
void b67_tx_stop(struct b67_tx *tx)
{
	struct b67_wl *wl = tx->wl;
	struct sk_buff_head waiting;
	unsigned int i, busy = 0;
	u32 stat, first = 0;

	if (!tx->on)
		return;
	__skb_queue_head_init(&waiting);
	spin_lock_bh(&tx->lock);
	tx->on = false;
	WRITE_ONCE(tx->breaks, tx->breaks + 1);
	tx->allowed = 0;
	tx->paused = false;
	tx->waits = false;
	skb_queue_splice_init(&tx->waiting, &waiting);
	for (i = 0; i < B67_BSSES; i++) {
		skb_queue_splice_tail_init(&tx->group_held[i], &waiting);
		skb_queue_splice_tail_init(&tx->group_after[i], &waiting);
	}
	spin_unlock_bh(&tx->lock);
	ieee80211_purge_tx_queue(tx->hw, &waiting);

	for (i = 0; i < B67_TX_QUEUES; i++) {
		b67_write32(wl, B67_MMIO_INDQSEL, b67_tx_queue(i));
		b67_write32(wl, B67_MMIO_XMT + B67_DMA64_TXCTL, 0);
		b67_write32(wl, B67_MMIO_INDQSEL, b67_tx_queue(i));
		b67_write32(wl, B67_MMIO_AQM + B67_DMA64_TXCTL, 0);
		stat = b67_read32(wl, B67_MMIO_AQM + B67_DMA64_TXSTATUS);
		if (!i)
			first = stat;
		if (stat & B67_DMA64_TXSTAT)
			busy++;
	}
	b67_tx_purge(tx);
	wake_up_all(&tx->drained);

	dev_info(tx->cdev, "TX DMA stopped: AQM status 0x%08x (queue 0x%02x), %u of %u not disabled\n",
		 first, b67_tx_queue(0), busy, B67_TX_QUEUES);
}

void b67_tx_summary(struct b67_tx *tx)
{
	unsigned int i;

	if (!b67_tx_enabled())
		return;
	spin_lock_bh(&tx->lock);
	for (i = 0; i < B67_TXQS_ALL; i++) {
		struct b67_txq *q = &tx->q[i];

		if (q->posted)
			dev_info(tx->cdev, "TX queue 0x%02x: %u posted, %u completed, %u acked, %u suppressed, %u lost\n",
				 b67_txq_sel(i), q->posted, q->done,
				 q->acked, q->suppressed, q->lost);
	}
	dev_info(tx->cdev, "TX status: %u, %u odd, %u without a frame, %u filtered, %u regrouped; %d frames, %d dropped, %u of them refused, %u waited\n",
		 tx->status, tx->status_odd, tx->status_no_frame,
		 tx->filtered, tx->regrouped, atomic_read(&tx->frames),
		 atomic_read(&tx->dropped), tx->refused, tx->waited);
	dev_info(tx->cdev, "filtered TX frames: %u retried before, %u not to be buffered, %u others; %u held, %u posted again\n",
		 tx->filtered_retried, tx->filtered_no_buf,
		 tx->filtered - tx->filtered_retried - tx->filtered_no_buf,
		 tx->held_frames, tx->again);
	if (tx->group_released || tx->group_dropped)
		dev_info(tx->cdev, "group frames held by the host: %u posted after a DTIM beacon, %u dropped for room\n",
			 tx->group_released, tx->group_dropped);
	if (tx->ps_posted)
		dev_info(tx->cdev, "TX frames that answer a PS-Poll or a trigger: %u posted, %u back, %u of them the end of a service period\n",
			 tx->ps_posted, tx->ps_done, tx->ps_eosp);
	for (i = 0; i < ARRAY_SIZE(tx->supp_by); i++)
		if (tx->supp_by[i])
			dev_info(tx->cdev, "suppressed TX MPDUs of reason %u: %u\n",
				 i, tx->supp_by[i]);
	spin_unlock_bh(&tx->lock);
}

static void b67_tx_dump_engine(struct b67_tx *tx, struct seq_file *s,
			       const char *name, u16 engine)
{
	struct b67_wl *wl = tx->wl;

	seq_printf(s, "  %s: control 0x%08x, pointer 0x%08x, base 0x%08x, status 0x%08x 0x%08x\n",
		   name, b67_read32(wl, engine + B67_DMA64_TXCTL),
		   b67_read32(wl, engine + B67_DMA64_TXINDEX),
		   b67_read32(wl, engine + B67_DMA64_TXRINGLO),
		   b67_read32(wl, engine + B67_DMA64_TXSTATUS),
		   b67_read32(wl, engine + B67_DMA64_TXERROR));
}

static void b67_air_print(const struct b67_air *air,
			  struct seq_file *s)
{
	seq_printf(s, "TX statuses by MPDUs: %u of 1, %u of 2-7, %u of 8-15, %u of 16-31, %u of 32-63, %u of more; %llu MPDUs, %llu us on the air\n",
		   air->sizes[0], air->sizes[1], air->sizes[2], air->sizes[3],
		   air->sizes[4], air->sizes[5], air->mpdus, air->us);
	seq_printf(s, "HE MU PPDUs: %u, %llu MPDUs acked in them\n", air->mu,
		   air->mu_acked);
	if (air->mu_lost)
		seq_printf(s, "HE MU PPDUs without a block ack: %u, %u of them kept from the rates, %u where the other user's was done (0x%02x), %u after a CTS of its own; %u runs, the longest %u, %u of which made it no user for a while\n",
			   air->mu_lost, air->mu_unrated, air->mu_lost_pair,
			   B67_TXS_CLASS_MU_DONE, air->mu_lost_cts,
			   air->mu_runs, air->mu_run_max, air->mu_benched);
}

/* A copy of @of, a station's or all, as a status leaves it */
void b67_tx_air_get(struct b67_tx *tx, const struct b67_air *of,
		    struct b67_air *air)
{
	spin_lock_bh(&tx->lock);
	*air = *of;
	spin_unlock_bh(&tx->lock);
}

/*
 * UL OFDMA's counters of all for the file ul (enum b67_ulc): of the
 * triggers' statuses, of queue 0x25 and of the time of all statuses
 */
void b67_tx_ul_counts(struct b67_tx *tx, u32 *c)
{
	const struct b67_tx_ul *ul = &tx->ul;

	spin_lock_bh(&tx->lock);
	c[B67_ULC_TRIGS] = ul->trig_count;
	c[B67_ULC_TRIGS_BACK] = ul->trig_back;
	c[B67_ULC_TRIG_STATUSES] = ul->trig_statuses;
	c[B67_ULC_TRIG_1USER] = ul->trig_by[1];
	c[B67_ULC_TRIG_2USERS] = ul->trig_by[2];
	c[B67_ULC_POSTED] = ul->posted;
	c[B67_ULC_BACK] = ul->back;
	c[B67_ULC_LOST] = ul->lost;
	c[B67_ULC_TX_US] = tx->air.us;
	spin_unlock_bh(&tx->lock);
}

/* The statuses of the triggers of the slot's station while it was a user */
u32 b67_tx_ul_trigs(struct b67_tx *tx, u8 slot)
{
	return READ_ONCE(tx->ul.trig_n[slot]);
}

/* What they brought: MPDUs, and those of them that are QoS nulls */
void b67_tx_ul_brought(struct b67_tx *tx, u8 slot, u32 *mpdus, u32 *nulls)
{
	spin_lock_bh(&tx->lock);
	*mpdus = tx->ul.trig_mpdus[slot];
	*nulls = tx->ul.trig_nulls[slot];
	spin_unlock_bh(&tx->lock);
}

/* What the statuses of a station tell of the air */
void b67_tx_air_dump(struct b67_tx *tx, const struct b67_air *of,
		     struct seq_file *s)
{
	struct b67_air air;

	b67_tx_air_get(tx, of, &air);
	b67_air_print(&air, s);
}

/* With the lock held */
static void b67_tx_supp_print(const struct b67_tx *tx, struct seq_file *s)
{
	unsigned int i;

	seq_puts(s, "suppressed MPDUs by reason:");
	for (i = 0; i < ARRAY_SIZE(tx->supp_by); i++)
		if (tx->supp_by[i])
			seq_printf(s, " %u of %u", tx->supp_by[i], i);
	seq_puts(s, "\n");
}

/* A status's eight words */
static void b67_txs_words(struct seq_file *s, const u32 *w)
{
	seq_printf(s, "%08x %08x %08x %08x, %08x %08x %08x %08x\n",
		   w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
}

/* With the lock held */
static void b67_tx_ul_dump(struct b67_tx *tx, struct seq_file *s)
{
	const struct b67_tx_ul *ul = &tx->ul;
	const struct b67_ul_post *p = &ul->lost_post;
	unsigned int i;

	seq_printf(s, "UL OFDMA: queue 0x%02x: %u frames posted, %u back, %u lost, %u in flight, %u statuses of none, %u posts refused; XMT slot %u, AQM slot %u; last status ",
		   B67_UL_QUEUE, ul->posted, ul->back, ul->lost,
		   ul->wr - ul->rd, ul->no_frame, ul->busy, ul->xmt_wr,
		   ul->aqm_wr);
	b67_txs_words(s, ul->last);
	seq_printf(s, "UL OFDMA: queue 0x%02x: %u statuses of other than one frame; the last frame lost: ",
		   B67_UL_QUEUE, ul->not_one);
	if (ul->lost)
		seq_printf(s, "ID 0x%04x, the %s of slot %u of event 0x%04x, %u trigger statuses from its post to the next status; statuses before and after it %08x %08x\n",
			   p->id, p->zeros ? "zeros after the record" : "record",
			   p->index, p->event, ul->lost_trigs, ul->lost_w0[0],
			   ul->lost_w0[1]);
	else
		seq_puts(s, "none\n");
	if (tx->on) {
		b67_write32(tx->wl, B67_MMIO_INDQSEL, B67_UL_QUEUE);
		tx->qsel = B67_UL_QUEUE;
		seq_printf(s, "UL OFDMA: queue 0x%02x's engines\n", B67_UL_QUEUE);
		b67_tx_dump_engine(tx, s, "XMT", B67_MMIO_XMT);
		b67_tx_dump_engine(tx, s, "AQM", B67_MMIO_AQM);
	}
	seq_printf(s, "UL OFDMA: %u statuses of %u triggers, by the trigger's users:",
		   ul->trig_statuses, ul->trig_events);
	for (i = 0; i <= B67_UL_USERS_MAX; i++)
		seq_printf(s, " %u%s %u", i, i == B67_UL_USERS_MAX ? "+" : "",
			   ul->trig_by[i]);
	seq_printf(s, "; %u of no user; users %*pbl; word 3 bits 11:8: %u with stock's 0x%x, values seen, as bits, 0x%04x; last status ",
		   ul->trig_other, B67_STAS, ul->users, ul->trig_unk_stock,
		   B67_UL_TRIG_UNK_STOCK, ul->trig_unk_seen);
	b67_txs_words(s, ul->trig_last);
}

/* Of a core that is up */
void b67_tx_dump(struct b67_tx *tx, struct seq_file *s)
{
	unsigned int i, n;

	spin_lock_bh(&tx->lock);
	seq_printf(s, "%s, %s, allowed on chanspec 0x%04x%s, %d frames, %d dropped, %u of them refused, %u waited, %u waiting, TX status %u, %u odd, %u without a frame, %u filtered, %u regrouped, next frame ID count %u\n",
		   tx->on ? "on" : "off",
		   modparam_ax_tx ? "transmit enabled" : "transmit disabled",
		   tx->allowed, tx->paused ? " (paused)" : "",
		   atomic_read(&tx->frames), atomic_read(&tx->dropped),
		   tx->refused, tx->waited, skb_queue_len(&tx->waiting),
		   tx->status, tx->status_odd, tx->status_no_frame,
		   tx->filtered, tx->regrouped, tx->id_counter);
	seq_printf(s, "filtered: %u retried before, %u not to be buffered, %u others; %u held, %u posted again, %u waited for a wake\n",
		   tx->filtered_retried, tx->filtered_no_buf,
		   tx->filtered - tx->filtered_retried - tx->filtered_no_buf,
		   tx->held_frames, tx->again, tx->dozed);
	seq_puts(s, "posted again by the times that each was suppressed in a wake:");
	for (i = 0; i < ARRAY_SIZE(tx->again_by); i++)
		seq_printf(s, " %u", tx->again_by[i]);
	seq_puts(s, "\n");
	seq_printf(s, "packet numbers of the frames that the hardware encrypts, as posted: %u of mac80211's kept, %u new\n",
		   tx->pn_kept, tx->pn_new);
	seq_printf(s, "group frames held by the host: BSSes 0x%04x, %u posted after a DTIM beacon, %u dropped for room\n",
		   tx->group_hold, tx->group_released, tx->group_dropped);
	n = skb_queue_len(&tx->group_out);
	for (i = 0; i < B67_BSSES; i++)
		n += skb_queue_len(&tx->group_after[i]);
	seq_printf(s, "group data for at once behind that for after a DTIM: %u, %u waiting\n",
		   tx->group_behind, n);
	seq_printf(s, "answers to PS-Polls and triggers: %u posted, %u back, %u of them the end of a service period\n",
		   tx->ps_posted, tx->ps_done, tx->ps_eosp);
	seq_printf(s, "in sessions: %u failed, %u not tried, %u given up\n",
		   tx->failed, tx->not_tried, tx->given_up);
	b67_tx_supp_print(tx, s);
	seq_printf(s, "TX status FIFO reads: at most %u at once, %u that stopped at a full ring of %u; under 4 %u, under 12 %u, under 32 %u, more %u\n",
		   READ_ONCE(tx->txs_read_max), READ_ONCE(tx->txs_full),
		   B67_TXS_MAX, READ_ONCE(tx->txs_reads[0]),
		   READ_ONCE(tx->txs_reads[1]), READ_ONCE(tx->txs_reads[2]),
		   READ_ONCE(tx->txs_reads[3]));
	seq_printf(s, "DL OFDMA: queues of users in use 0x%lx, stations switching %*pbl\n",
		   tx->users, B67_STAS, tx->switching);
	if (tx->q[B67_TXQ_TWT].meta) {
		seq_puts(s, "TWT: slot ");
		if (bitmap_empty(tx->twt, B67_STAS))
			seq_puts(s, "-1");
		else
			seq_printf(s, "%*pbl", B67_STAS, tx->twt);
		seq_printf(s, " on 0x%02x to 0x%02x, %u frames back with reason 13, %u of block ack sessions waited for a service period\n",
			   B67_TXQ_SEL_TWT, b67_txq_sel(B67_TXQS_ALL - 1),
			   tx->twt_held, tx->twt_waited);
	}
	if (tx->ul.buf)
		b67_tx_ul_dump(tx, s);
	seq_printf(s, "A-MSDUs posted: %u of 2 MSDUs, %u of 3, %u of 4, %u others\n",
		   tx->amsdus[0], tx->amsdus[1], tx->amsdus[2], tx->amsdus[3]);
	b67_air_print(&tx->air, s);
	seq_printf(s, "after a flush: %u posted again, %u given up after %u times\n",
		   tx->flushed, tx->flushed_given_up,
		   B67_TX_AGAIN_NOT_TRIED);
	seq_printf(s, "of stations and keys that left: %u freed, %u not posted\n",
		   tx->gone_frames, tx->gone_first);
	/* 0x00 to 0x03 from the first TWT agreement on (b67_tx_twt_alloc()) */
	n = tx->q[B67_TXQ_TWT].meta ? B67_TXQS_ALL : B67_TXQ_TWT;
	for (i = 0; i < n; i++) {
		struct b67_txq *q = &tx->q[i];

		seq_printf(s, "queue 0x%02x: XMT slot %u, AQM slots %u to %u, epoch %u; %u posted, %u completed, %u acked, %u suppressed, %u lost\n",
			   b67_txq_sel(i), q->xmt_wr, q->aqm_rd,
			   q->aqm_wr, q->epoch, q->posted, q->done, q->acked,
			   q->suppressed, q->lost);
		seq_printf(s, "queue 0x%02x: %llu frames in flight as they were posted, at most %u; %u of b67_op_tx() found it full and waited; %u statuses that ended a wait for one\n",
			   b67_txq_sel(i), q->depth, q->depth_max, q->full,
			   q->refills);
		if (!tx->on)
			continue;
		b67_write32(tx->wl, B67_MMIO_INDQSEL, b67_txq_sel(i));
		b67_tx_dump_engine(tx, s, "XMT", B67_MMIO_XMT);
		b67_tx_dump_engine(tx, s, "AQM", B67_MMIO_AQM);
	}
	tx->qsel = U32_MAX;

	seq_printf(s, "last header: %*ph\n", (int)sizeof(tx->last_hdr),
		   tx->last_hdr);
	seq_printf(s, "last XMT descriptor: %*ph\n",
		   (int)sizeof(tx->last_desc[0]), tx->last_desc[0]);
	seq_printf(s, "last AQM descriptor: %*ph\n",
		   (int)sizeof(tx->last_desc[1]), tx->last_desc[1]);
	n = min(tx->status, B67_TXS_LOG);
	for (i = tx->status - n; i != tx->status; i++) {
		seq_puts(s, "status ");
		b67_txs_words(s, tx->log[i % B67_TXS_LOG].w);
	}
	spin_unlock_bh(&tx->lock);
}
