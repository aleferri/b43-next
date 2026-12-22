// SPDX-License-Identifier: GPL-2.0
/* The AC 784, 802 and 928 layouts, compressed BA indexing and the A-MPDU
 * figures for rate control, without a radio. */
#include "b43.h"
#include "xmit.h"
#include "fw_layout.h"

struct ieee80211_sta *txhdr_sta;

/* The firmware layout references these callbacks. Never poll hardware. */
void b43_txstatus_drain_ac(struct b43_wldev *dev) { __builtin_trap(); }
void b43_txstatus_poll_ac(struct b43_wldev *dev) { __builtin_trap(); }
void b43_txstatus_drain_fw4(struct b43_wldev *dev) { __builtin_trap(); }
void b43_txstatus_poll_fw4(struct b43_wldev *dev) { __builtin_trap(); }

static bool ampdu_figures(struct b43_wldev *dev, u8 mpdus, u8 lost, u8 try0,
			  u8 try1, u8 count0, u8 count1, u8 len)
{
	struct ieee80211_tx_info info = { .flags = IEEE80211_TX_CTL_AMPDU };
	const struct b43_txstatus st = {
		.acked = 1, .mpdus = mpdus, .mpdus_lost = lost,
		.frame_count = try0, .rate_tries = { try0, try1 },
	};

	info.status.rates[2].idx = -1;
	b43_fill_txstatus_report(dev, &info, &st);
	if (info.flags & IEEE80211_TX_STAT_AMPDU)
		return false;
	b43_fill_txstatus_ampdu(&info, &st);
	return info.flags & IEEE80211_TX_STAT_AMPDU &&
	       info.status.rates[0].count == count0 &&
	       info.status.rates[1].count == count1 &&
	       info.status.ampdu_len == len &&
	       info.status.ampdu_ack_len == mpdus - lost;
}

int main(void)
{
	static struct b43_wldev dev;
	struct ieee80211_hdr hdr = {};
	struct sk_buff skb = { .data = (u8 *)&hdr };
	struct b43_txstatus st = {
		.acked = 1, .ba_ssn = 4095, .ba_bitmap = BIT_ULL(0) | BIT_ULL(63),
	};
	const struct b43_fw_family *family;
	unsigned int core, i;

	for (core = 40; core <= 42; core += 2) {
		family = b43_fw_family_find(core, B43_PHYTYPE_AC);
		if (!family)
			return 1;
		dev.fw.layout = *b43_fw_layout_get(family, 928);
		if (!dev.fw.layout.ampdu || !dev.fw.layout.shm ||
		    dev.fw.layout.shm->mac_cfg != 0x8ec ||
		    !dev.fw.layout.shm->mac_cfg_16 || !dev.fw.layout.shm->mac_cfg_0020 ||
		    dev.fw.layout.shm->cts_duration != 29000 ||
		    !dev.fw.layout.tpl || dev.fw.layout.tpl->bcn_size != 0x280)
			return 7;
		dev.fw.layout = *b43_fw_layout_get(family, 784);
		if (dev.fw.layout.hdr != &b43_ac_hdr_784 ||
		    !dev.fw.layout.ampdu || !dev.fw.layout.shm ||
		    dev.fw.layout.shm->mac_cfg != 0x894 ||
		    dev.fw.layout.shm->txerr != 0x16c8 ||
		    !dev.fw.layout.tpl || dev.fw.layout.tpl->hdr_len != 12)
			return 8;
		dev.fw.layout = *b43_fw_layout_get(family, 802);
		if (dev.fw.layout.hdr != &b43_ac_hdr_784 ||
		    !dev.fw.layout.ampdu || !dev.fw.layout.shm ||
		    dev.fw.layout.shm->mac_cfg != 0x894 ||
		    dev.fw.layout.shm->cts_duration != 20000 ||
		    !dev.fw.layout.tpl || dev.fw.layout.tpl->hdr_len != 12)
			return 2;
		for (i = 0; i <= 64; i++) {
			hdr.seq_ctrl = cpu_to_le16(IEEE80211_SN_TO_SEQ((4095 + i) & 4095));
			if (b43_txstatus_mpdu_acked(&st, &skb) != (i == 0 || i == 63))
				return 3;
		}
		if (!ampdu_figures(&dev, 32, 0, 32, 0, 1, 0, 32) ||
		    !ampdu_figures(&dev, 32, 32, 32, 0, 1, 0, 32) ||
		    !ampdu_figures(&dev, 32, 1, 33, 0, 1, 0, 33) ||
		    !ampdu_figures(&dev, 32, 0, 64, 0, 2, 0, 32) ||
		    !ampdu_figures(&dev, 4, 0, 0, 5, 0, 1, 5) ||
		    !ampdu_figures(&dev, 32, 0, 32, 5, 1, 1, 32) ||
		    !ampdu_figures(&dev, 1, 1, 3, 0, 3, 0, 1))
			return 4;
	}
	st.acked = 0;
	hdr.seq_ctrl = cpu_to_le16(IEEE80211_SN_TO_SEQ(4095));
	if (b43_txstatus_mpdu_acked(&st, &skb))
		return 5;
	family = b43_fw_family_find(40, B43_PHYTYPE_AC);
	if (!b43_fw_layout_get(family, 801)->unknown ||
	    !b43_fw_layout_get(family, 927)->unknown ||
	    !b43_fw_layout_get(family, 929)->unknown)
		return 6;
	family = b43_fw_family_find(42, B43_PHYTYPE_AC);
	return !b43_fw_layout_get(family, 803)->unknown;
}
