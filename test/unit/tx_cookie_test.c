// SPDX-License-Identifier: GPL-2.0
/* A ring holds more frames than the 6-bit counter of a cookie counts, so
 * frames in flight can share a cookie.
 */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint16_t u16;

#define MAX_SLOTS	512
#define COUNTERS	64

struct b43_dmaring;
struct b43_dmadesc_generic;

struct b43_dmadesc_meta {
	bool is_last_fragment;
};

struct b43_dma_ops {
	struct b43_dmadesc_generic *(*idx2desc)(struct b43_dmaring *ring,
						int slot,
						struct b43_dmadesc_meta **meta);
};

struct b43_dmaring {
	const struct b43_dma_ops *ops;
	int nr_slots, used_slots, current_slot, index;
	struct b43_dmadesc_meta meta[MAX_SLOTS];
};

struct b43_wldev {
	struct {
		struct b43_dmaring *tx_ring_AC_BK, *tx_ring_AC_BE;
		struct b43_dmaring *tx_ring_AC_VI, *tx_ring_AC_VO;
		struct b43_dmaring *tx_ring_mcast;
	} dma;
};

static unsigned int warnings;

#define B43_WARN_ON(x)		assert(!(x))
#define b43warn(...)		(++warnings)
#define b43dbg(...)		((void)0)
#define unlikely(x)		(x)
#define ARRAY_SIZE(a)		(sizeof(a) / sizeof((a)[0]))
#define FIELD_MAX(mask)		((mask) >> __builtin_ctz(mask))
#define FIELD_PREP(mask, val)	(((val) << __builtin_ctz(mask)) & (mask))
#define FIELD_GET(mask, val)	(((val) & (mask)) >> __builtin_ctz(mask))

#include "tx_cookie.inc"

static struct b43_dmadesc_generic *idx2desc(struct b43_dmaring *ring, int slot,
					    struct b43_dmadesc_meta **meta)
{
	assert(slot >= 0 && slot < ring->nr_slots);
	*meta = &ring->meta[slot];
	return NULL;
}

static const struct b43_dma_ops ops = { .idx2desc = idx2desc };
static struct b43_dmaring rings[5];
static struct b43_wldev dev = {
	.dma = {
		.tx_ring_AC_BK = &rings[0],
		.tx_ring_AC_BE = &rings[1],
		.tx_ring_AC_VI = &rings[2],
		.tx_ring_AC_VO = &rings[3],
		.tx_ring_mcast = &rings[4],
	},
};

static void reset(struct b43_dmaring *ring, int index, int nr_slots)
{
	memset(ring, 0, sizeof(*ring));
	ring->ops = &ops;
	ring->index = index;
	ring->nr_slots = nr_slots;
	ring->current_slot = -1;
}

static int post(struct b43_dmaring *ring, int n)
{
	int i, header = next_slot(ring, ring->current_slot);

	for (i = 0; i < n; i++) {
		ring->current_slot = next_slot(ring, ring->current_slot);
		ring->used_slots++;
		ring->meta[ring->current_slot].is_last_fragment = i == n - 1;
	}
	assert(ring->used_slots <= ring->nr_slots);
	return header;
}

static void check_slot(struct b43_dmaring *ring, u16 cookie, int want)
{
	int slot = -2;

	assert(parse_cookie_fifo(&dev, cookie, &slot) == ring);
	assert(slot == want);
}

static void check_order(struct b43_dmaring *ring, int min, int max)
{
	int frame, n, size = min, header, last = -1;

	for (frame = 0; frame < 4 * ring->nr_slots; frame++) {
		while (ring->nr_slots - ring->used_slots >= size) {
			header = post(ring, size);
			/* Two frames in a row never share an ID. */
			assert(last < 0 ||
			       cookie_fifo(ring, header) != cookie_fifo(ring, last));
			last = header;
			size = size < max ? size + 1 : min;
		}
		header = first_used_slot(ring);
		check_slot(ring, cookie_fifo(ring, header), header);
		/* The status of the oldest frame got lost. */
		n = tx_frame_slots(ring, header);
		assert(n >= min && n <= max);
		header = (header + n) % ring->nr_slots;
		check_slot(ring, cookie_fifo(ring, header), header);
		ring->used_slots -= n;
	}
}

/* An ID of no frame in flight must not pass for one. */
static void check_no_match(struct b43_dmaring *ring)
{
	int count, header;

	for (count = 0; count < COUNTERS; count++)
		check_slot(ring, ring->index | count << 9, -1);
	header = post(ring, TX_SLOTS_MIN);
	for (count = 0; count < COUNTERS; count++) {
		u16 cookie = ring->index | count << 9;

		check_slot(ring, cookie,
			   cookie == cookie_fifo(ring, header) ? header : -1);
	}
}

int main(void)
{
	static const int sizes[] = { 256, 512 };
	unsigned int i, s;
	int slot;

	for (s = 0; s < ARRAY_SIZE(sizes); s++) {
		for (i = 0; i < ARRAY_SIZE(rings); i++) {
			reset(&rings[i], i, sizes[s]);
			assert(cookie_fifo(&rings[i], 0) == i);
			assert(cookie_fifo(&rings[i], 2) == (0x0200 | i));
			assert(cookie_fifo(&rings[i], 126) == (0x7e00 | i));
			assert(cookie_fifo(&rings[i], 128) == i);
			check_order(&rings[i], TX_SLOTS_MIN, TX_SLOTS_MIN);
			reset(&rings[i], i, sizes[s]);
			check_order(&rings[i], TX_SLOTS_MIN, TX_SLOTS_MAX);
			reset(&rings[i], i, sizes[s]);
			check_no_match(&rings[i]);
		}
	}

	assert(!warnings);
	for (i = ARRAY_SIZE(rings); i < 8; i++)
		assert(!parse_cookie_fifo(&dev, i, &slot));
	assert(warnings == 3);
	return 0;
}
