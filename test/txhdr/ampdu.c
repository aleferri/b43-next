// SPDX-License-Identifier: GPL-2.0
/*
 * An AC A-MPDU's TX status through dma.c: which MPDUs are reported, which
 * are queued again, and the one sample rate control gets of them. And the
 * epoch that bounds an A-MPDU, where each core's microcode looks for it.
 */
#include "dma.c"

#define FIRST_SN	4090

struct ieee80211_sta *txhdr_sta;

/* Reached only with a radio */
void b43_txstatus_drain_ac(struct b43_wldev *dev) { __builtin_trap(); }
void b43_txstatus_poll_ac(struct b43_wldev *dev) { __builtin_trap(); }
void b43_txstatus_drain_fw4(struct b43_wldev *dev) { __builtin_trap(); }
void b43_txstatus_poll_fw4(struct b43_wldev *dev) { __builtin_trap(); }
void dma_unmap_page_attrs(struct device *dev, dma_addr_t addr, size_t size,
			  enum dma_data_direction dir, unsigned long attrs) { __builtin_trap(); }
void b43_controller_restart(struct b43_wldev *dev, const char *reason) { __builtin_trap(); }

/* The kernel's side: locks that lock nothing, the queue primitives */
unsigned long _raw_spin_lock_irqsave(raw_spinlock_t *lock) { return 0; }
void _raw_spin_unlock_irqrestore(raw_spinlock_t *lock, unsigned long flags) { }
void kfree(const void *p) { }
void b43warn(struct b43_wl *wl, const char *fmt, ...) { }
void b43dbg(struct b43_wl *wl, const char *fmt, ...) { }

void skb_queue_tail(struct sk_buff_head *list, struct sk_buff *skb)
{
	__skb_queue_tail(list, skb);
}

void ieee80211_queue_work(struct ieee80211_hw *hw, struct work_struct *work) { }
void ieee80211_wake_queue(struct ieee80211_hw *hw, int queue) { }
void b43_ps_tx_status(struct b43_wldev *dev, struct sk_buff *skb, bool acked) { }
u32 ieee80211_calc_tx_airtime(struct ieee80211_hw *hw,
			      struct ieee80211_tx_info *info, int len) { return 0; }
struct ieee80211_sta *ieee80211_find_sta_by_ifaddr(struct ieee80211_hw *hw,
					       const u8 *addr,
					       const u8 *localaddr) { return NULL; }
void ieee80211_sta_register_airtime(struct ieee80211_sta *pubsta, u8 tid,
				    u32 tx_airtime, u32 rx_airtime) { }

static unsigned int bars;

void ieee80211_send_bar(struct ieee80211_vif *vif, u8 *ra, u16 tid, u16 ssn)
{
	bars++;
}

static struct ieee80211_tx_info update;
static unsigned int updates;

void ieee80211_tx_rate_update(struct ieee80211_hw *hw, struct ieee80211_sta *sta,
			      struct ieee80211_tx_info *info)
{
	update = *info;
	updates++;
}

static struct b43_dmadesc_meta metas[256];

static struct b43_dmadesc_generic *test_idx2desc(struct b43_dmaring *ring, int slot,
						 struct b43_dmadesc_meta **meta)
{
	*meta = &metas[slot];
	return NULL;
}

struct result {
	unsigned int reported, resent, samples, updates;
	unsigned int len, ack_len, count, bars;
};

/*
 * @n MPDUs acknowledged by @bitmap in @tries attempts. @retried: they had
 * been queued again already. @stale: a cookie of the status before.
 */
static struct result run(unsigned int n, u64 bitmap, u8 tries, bool retried, bool stale)
{
	static const struct b43_dma_ops ops = { .idx2desc = test_idx2desc };
	static struct b43_wldev dev;
	static struct b43_wl wl;
	static struct ieee80211_hw hw;
	static struct b43_dmaring ring;
	static struct sk_buff skbs[64];
	static struct {
		struct ieee80211_qos_hdr hdr;
		u8 pad[8];
	} frames[64];
	static struct ieee80211_vif vif;
	static struct {
		struct ieee80211_sta sta;
		struct b43_sta priv;
	} sta;
	struct b43_txstatus st = {
		.cookie = 0x2000, .acked = !!bitmap, .mpdus = n, .frame_count = tries,
		.rate_tries = { tries }, .ba_ssn = FIRST_SN, .ba_bitmap = bitmap,
	};
	struct result r = {};
	struct sk_buff *skb;
	unsigned int i;

	memset(&sta, 0, sizeof(sta));
	memset(&ring, 0, sizeof(ring));
	txhdr_sta = &sta.sta;
	bars = updates = 0;
	wl.hw = &hw;
	dev.wl = &wl;
	dev.phy.type = B43_PHYTYPE_AC;
	dev.fw.layout = *b43_fw_layout_get(b43_fw_family_find(42, B43_PHYTYPE_AC), 928);
	__skb_queue_head_init(&wl.txstatus_queue);
	for (i = 0; i < ARRAY_SIZE(wl.tx_queue); i++)
		__skb_queue_head_init(&wl.tx_queue[i]);
	ring.dev = &dev;
	ring.ops = &ops;
	ring.tx = true;
	ring.index = 1;
	ring.nr_slots = ARRAY_SIZE(metas);
	ring.used_slots = 2 * n;
	ring.current_slot = 2 * n - 1;
	ring.queue_prio = 0;
	if (stale) {
		st.cookie = 0x20f0;
		ring.txst_last_cookie = st.cookie;
		ring.txst_last_ba_ssn = st.ba_ssn;
		ring.txst_last_next = 0;
	}
	dev.dma.tx_ring_AC_BE = &ring;
	for (i = 0; i < n; i++) {
		struct ieee80211_tx_info *info = IEEE80211_SKB_CB(&skbs[i]);

		memset(&skbs[i], 0, sizeof(skbs[i]));
		memset(&frames[i], 0, sizeof(frames[i]));
		skbs[i].data = (u8 *)&frames[i];
		frames[i].hdr.frame_control =
			cpu_to_le16(IEEE80211_FTYPE_DATA | IEEE80211_STYPE_QOS_DATA |
				    (retried ? IEEE80211_FCTL_RETRY : 0));
		frames[i].hdr.seq_ctrl =
			cpu_to_le16(IEEE80211_SN_TO_SEQ((FIRST_SN + i) & IEEE80211_MAX_SN));
		info->flags = IEEE80211_TX_CTL_AMPDU;
		info->control.vif = &vif;
		info->control.rates[0].idx = 9;
		info->control.rates[1].idx = -1;
		metas[2 * i] = (struct b43_dmadesc_meta) {};
		metas[2 * i + 1] = (struct b43_dmadesc_meta) {
			.skb = &skbs[i], .is_last_fragment = true,
		};
	}

	b43_dma_handle_txstatus(&dev, &st);

	skb_queue_walk(&wl.txstatus_queue, skb) {
		struct ieee80211_tx_info *info = IEEE80211_SKB_CB(skb);

		r.reported++;
		if (info->flags & IEEE80211_TX_STAT_AMPDU) {
			r.samples++;
			update = *info;
		}
	}
	for (i = 0; i < ARRAY_SIZE(wl.tx_queue); i++)
		r.resent += skb_queue_len(&wl.tx_queue[i]);
	r.updates = updates;
	r.bars = bars;
	if (r.samples || r.updates) {
		r.len = update.status.ampdu_len;
		r.ack_len = update.status.ampdu_ack_len;
		r.count = update.status.rates[0].count;
	}
	return r;
}

/* The epoch in both of its places over a gap in the sequence numbers. */
static bool epoch_ok(u8 core_rev, bool in_tso)
{
	static const struct {
		u16 sn;
		bool epoch;
	} mpdus[] = { { 100, 1 }, { 101, 1 }, { 90, 0 }, { 91, 0 }, { 102, 1 } };
	static struct b43_wldev dev;
	struct b43_dmaring ring = { .dev = &dev };
	unsigned int i;

	dev.fw.layout = *b43_fw_layout_get(b43_fw_family_find(core_rev, B43_PHYTYPE_AC), 784);
	for (i = 0; i < ARRAY_SIZE(mpdus); i++) {
		struct ieee80211_qos_hdr hdr = {
			.frame_control = cpu_to_le16(IEEE80211_FTYPE_DATA |
						     IEEE80211_STYPE_QOS_DATA),
			.seq_ctrl = cpu_to_le16(IEEE80211_SN_TO_SEQ(mpdus[i].sn)),
		};
		struct sk_buff skb = { .data = (u8 *)&hdr };
		struct b43_txhdr_ac txh = {
			.toe = { 0x02, 0, 0x02 },
			.mac_ctl_lo = cpu_to_le16(B43_TXH_AC_MAC_AMPDU),
		};

		ring.ac_epoch = b43_dma_ac_epoch_prepare(&ring, &skb, &txh);
		if (txh.toe[2] != (mpdus[i].epoch ? 0x02 : 0) ||
		    le16_to_cpu(txh.tso_info) != (in_tso && mpdus[i].epoch ? 0x0200 : 0))
			return false;
	}
	return true;
}

int main(void)
{
	const struct {
		unsigned int n;
		u64 bitmap;
		u8 tries;
		bool retried, stale;
		struct result r;
	} cases[] = {
		/* reported, resent, samples, updates, len, ack_len, count, bars */
		{ 32, 0xffffffff, 32, 0, 0, { 32, 0, 1, 0, 32, 32, 1, 0 } },
		{ 32, 0xffffffff, 33, 0, 0, { 32, 0, 1, 0, 33, 32, 1, 0 } },
		/* a hole in the middle, at the end */
		{ 32, 0xfffffffd, 32, 0, 0, { 31, 1, 1, 0, 32, 31, 1, 0 } },
		{ 32, 0x7fffffff, 32, 0, 0, { 31, 1, 1, 0, 32, 31, 1, 0 } },
		/* none acknowledged, once and twice */
		{ 32, 0, 32, 0, 0, { 0, 32, 0, 1, 32, 0, 1, 0 } },
		{ 1, 0, 1, 0, 0, { 0, 1, 0, 1, 1, 0, 1, 0 } },
		{ 4, 0, 4, 1, 0, { 4, 0, 1, 0, 4, 0, 1, 1 } },
		{ 8, 0xc3, 8, 1, 0, { 8, 0, 1, 0, 8, 4, 1, 1 } },
		/* a stale cookie: all sent again, nothing said of the rate */
		{ 8, 0xff, 8, 0, 1, { 0, 8, 0, 0, 0, 0, 0, 0 } },
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		struct result r = run(cases[i].n, cases[i].bitmap, cases[i].tries,
				      cases[i].retried, cases[i].stale);

		if (memcmp(&r, &cases[i].r, sizeof(r)))
			return i + 1;
	}
	if (!epoch_ok(40, true))
		return 40;
	if (!epoch_ok(42, false))
		return 42;
	return 0;
}
