// SPDX-License-Identifier: GPL-2.0
/* The AC 784, 802 and 928 layouts and compressed BA indexing, without a radio. */
#include "b43.h"
#include "xmit.h"
#include "fw_layout.h"

struct ieee80211_sta *txhdr_sta;

/* The firmware layout references these callbacks. Never poll hardware. */
void b43_txstatus_drain_ac(struct b43_wldev *dev) { __builtin_trap(); }
void b43_txstatus_poll_ac(struct b43_wldev *dev) { __builtin_trap(); }
void b43_txstatus_drain_fw4(struct b43_wldev *dev) { __builtin_trap(); }
void b43_txstatus_poll_fw4(struct b43_wldev *dev) { __builtin_trap(); }

int main(void)
{
	static struct b43_wldev dev;
	struct ieee80211_hdr hdr = {};
	struct sk_buff skb = { .data = (u8 *)&hdr };
	struct b43_txstatus st = {
		.acked = 1, .ba_ssn = 4095, .ba_bitmap = BIT_ULL(0) | BIT_ULL(63),
		.frame_count = 3, .mpdus = 2, .mpdus_lost = 1,
	};
	const struct b43_fw_family *family;
	unsigned int core, i;

	for (core = 40; core <= 42; core += 2) {
		struct ieee80211_tx_info info = {};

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
		info.flags = IEEE80211_TX_CTL_AMPDU;
		info.status.rates[1].idx = -1;
		b43_fill_txstatus_report(&dev, &info, &st);
		if (info.flags & IEEE80211_TX_STAT_AMPDU)
			return 9;
		b43_fill_txstatus_ampdu(&info, &st);
		if (!(info.flags & IEEE80211_TX_STAT_AMPDU) ||
		    info.status.ampdu_len != 2 || info.status.ampdu_ack_len != 1 ||
		    info.status.rates[0].count != 2)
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
