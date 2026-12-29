// SPDX-License-Identifier: GPL-2.0
/*
 * Run the template writer of beacon.c with the layouts of fw_layout.c against a
 * model of the template RAM. The pointer is written once with the full base, and
 * the header with the PLCP and the frame follow it.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

#define FCS_LEN		4
#define U32_MAX		UINT32_MAX
#define B43_SHM_SHARED	1
#define B43_WARN_ON(x)	assert(!(x))
#define swab32(x)	__builtin_bswap32(x)

struct b43_plcp_hdr4 {
	union {
		u32 data;
		u8 raw[4];
	};
};

#include "beacon_tpl_types.inc"

struct b43_wldev {
	struct {
		struct {
			const struct b43_tpl_layout *tpl;
		} layout;
	} fw;
};

static u32 macctl, pointer, ram[64];
static unsigned int pointer_writes, words;
static u16 shm_offset, shm_value;

static u32 b43_read32(struct b43_wldev *dev, u16 reg)
{
	assert(reg == B43_MMIO_MACCTL);
	return macctl;
}

static void b43_write32(struct b43_wldev *dev, u16 reg, u32 val)
{
	if (reg == B43_MMIO_RAM_CONTROL) {
		pointer = val;
		pointer_writes++;
		return;
	}
	assert(reg == B43_MMIO_RAM_DATA && words < 64);
	ram[words++] = val;
}

static void b43_shm_write16(struct b43_wldev *dev, u16 routing, u16 offset,
			    u16 val)
{
	assert(routing == B43_SHM_SHARED);
	shm_offset = offset;
	shm_value = val;
}

static bool b43_ram_in_sequence(struct b43_wldev *dev)
{
	return true;
}

static bool b43_is_cck_rate(int rate)
{
	return rate == 2;
}

static void b43_generate_plcp_hdr(struct b43_plcp_hdr4 *plcp, u16 octets,
				  u8 rate)
{
	const u8 raw[4] = { 0xa0, octets, rate, 0xa3 };

	memcpy(plcp->raw, raw, sizeof(raw));
}

#include "beacon_tpl.inc"

static void check(const struct b43_tpl_layout *tpl, u32 base, u8 rate,
		  unsigned int plcp_off, bool swap)
{
	struct b43_wldev dev = { .fw.layout.tpl = tpl };
	const u8 plcp[4] = { 0xa0, 10 + FCS_LEN, rate, 0xa3 };
	u8 frame[10], want[24] = {};
	unsigned int i;
	u32 val;

	for (i = 0; i < sizeof(frame); i++)
		frame[i] = 0x11 + i;
	memcpy(want + plcp_off, plcp, sizeof(plcp));
	memcpy(want + 12, frame, sizeof(frame));

	macctl = swap ? B43_MACCTL_BE : 0;
	pointer_writes = 0;
	words = 0;
	b43_write_template_common(&dev, frame, sizeof(frame), tpl->bcn_base[1],
				  0x001a, rate);

	assert(pointer_writes == 1 && pointer == base);
	assert(words == sizeof(want) / 4);
	for (i = 0; i < words; i++) {
		val = want[4 * i] | want[4 * i + 1] << 8 |
		      want[4 * i + 2] << 16 | (u32)want[4 * i + 3] << 24;
		assert(ram[i] == (swap ? swab32(val) : val));
	}
	assert(shm_offset == 0x001a && shm_value == 12 + sizeof(frame));
}

int main(void)
{
	/* 832 fits 16 bits, 937 does not */
	check(&b43_tpl_layout_ac_832, 0x0480, 0x0c, 3, false);
	check(&b43_tpl_layout_ac_937, 0x14480, 0x0c, 3, false);
	check(&b43_tpl_layout_ac_937, 0x14480, 0x0c, 3, true);
	check(&b43_tpl_layout_ac_937, 0x14480, 2, 6, false);
	return 0;
}
