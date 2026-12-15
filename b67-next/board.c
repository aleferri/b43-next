// SPDX-License-Identifier: GPL-2.0
/*
 * The board's data, from the firmware file b67/<board>.txt: the stock
 * NVRAM's key=value entries, one a line or NUL-terminated as in the stock
 * firmware's own file (the RAX50v2's /etc/wlan/nvram/RAX50v2.nvm), <board>
 * the first compatible of the device tree's root with '/' as '-'. The
 * WLAN's slice is sb/0/, the only one the BCA host maps. Without the file,
 * or for a key it lacks, the defaults: the values of the board b67 was
 * traced on.
 */

#include <linux/device.h>
#include <linux/firmware.h>
#include <linux/kernel.h>
#include <linux/minmax.h>
#include <linux/of.h>
#include <linux/string.h>

#include "b67.h"
#include "board.h"
#include "phy_ax.h"
#include "tables_phy_ax.h"

#define B67_NVRAM_PREFIX		"sb/0/"

/* The end of the entry at @p: its newline or NUL, else @end */
static const char *b67_nvram_end(const char *p, const char *end)
{
	while (p < end && *p != '\n' && *p)
		p++;
	return p;
}

/*
 * The first @n numbers of @key's comma list under the slice's prefix,
 * false if the file lacks the key or the list is shorter
 */
static bool b67_nvram_list(const struct firmware *fw, const char *key,
			   u32 *vals, unsigned int n)
{
	const char *p = (const char *)fw->data, *end = p + fw->size;
	size_t plen = strlen(B67_NVRAM_PREFIX), klen = strlen(key);
	const char *nl, *v, *c;
	char buf[16];
	unsigned int i;
	size_t len;

	for (; p < end; p = nl + 1) {
		nl = b67_nvram_end(p, end);
		if ((size_t)(nl - p) <= plen + klen ||
		    memcmp(p, B67_NVRAM_PREFIX, plen) ||
		    memcmp(p + plen, key, klen) || p[plen + klen] != '=')
			continue;
		v = p + plen + klen + 1;
		if (nl > v && nl[-1] == '\r')
			nl--;
		for (i = 0; i < n; i++, v = c + 1) {
			c = memchr(v, ',', nl - v) ?: nl;
			len = c - v;
			if (v > nl || !len || len >= sizeof(buf))
				return false;
			memcpy(buf, v, len);
			buf[len] = '\0';
			if (kstrtou32(buf, 0, &vals[i]))
				return false;
		}
		return true;
	}
	return false;
}

static bool b67_nvram_u32(const struct firmware *fw, const char *key, u32 *val)
{
	return b67_nvram_list(fw, key, val, 1);
}

/*
 * The cells of each state in the table of a 2.4 GHz init, the 5 GHz ones
 * too, as pmap's map of the RAX50v2's wl has them with swctrlmap4_cfg 3. A
 * core's cell is the state's fem3to0 nibble with its fem7to4 nibble above,
 * the low nibbles core 0's, the high ones core 1's.
 */
static const struct {
	const char *state;
	u8 cells[8];
	u8 n;
} b67_fem_2g_states[] = {
	{ "misc2g", { 0, 1, 4, 5, 8, 10, 12, 14 }, 8 },
	{ "RX2g", { 2, 6 }, 2 },
	{ "RXByp2g", { 3, 7 }, 2 },
	{ "TX2g", { 9, 11, 13, 15 }, 4 },
	{ "misc5g", { 16, 17, 20, 21, 24, 26, 28, 30 }, 8 },
	{ "RX5g", { 18, 22 }, 2 },
	{ "RXByp5g", { 19, 23 }, 2 },
	{ "TX5g", { 25, 27, 29, 31 }, 4 },
};

static void b67_board_fem_2g(struct b67_board *b, const struct firmware *fw,
			     struct device *dev)
{
	char key[40];
	u32 lo, hi;
	unsigned int i, j, c;

	if (!b67_nvram_u32(fw, "swctrlmap4_cfg", &lo))
		return;
	if (lo != 3) {
		dev_warn(dev, "swctrlmap4_cfg %u, not 3: the defaults' FEM map\n",
			 lo);
		return;
	}
	for (i = 0; i < ARRAY_SIZE(b67_fem_2g_states); i++) {
		snprintf(key, sizeof(key), "swctrlmap4_%s_fem3to0",
			 b67_fem_2g_states[i].state);
		if (!b67_nvram_u32(fw, key, &lo))
			continue;
		snprintf(key, sizeof(key), "swctrlmap4_%s_fem7to4",
			 b67_fem_2g_states[i].state);
		if (!b67_nvram_u32(fw, key, &hi))
			continue;
		for (c = 0; c < B67_PHY_AX_CORES; c++)
			for (j = 0; j < b67_fem_2g_states[i].n; j++)
				b->fem_2g[c][b67_fem_2g_states[i].cells[j]] =
					(lo >> (4 * c) & 0xf) |
					(hi >> (4 * c) & 0xf) << 4;
	}
}

/*
 * PHY table 0x07's cell of each core's TSSI detector: AvVmid_cN's first
 * pair, the 2.4 GHz one, as (Vmid << 3) | Av (pmap's map of the RAX50v2's
 * wl: Av 3 to 7 and Vmid 0x25 to 0x71 each land there so)
 */
static void b67_board_avvmid(struct b67_board *b, const struct firmware *fw)
{
	char key[16];
	u32 av_vmid[2];
	unsigned int c;

	for (c = 0; c < B67_PHY_AX_CORES; c++) {
		snprintf(key, sizeof(key), "AvVmid_c%u", c);
		if (b67_nvram_list(fw, key, av_vmid, 2))
			b->avvmid_2g[c] = av_vmid[1] << 3 | (av_vmid[0] & 7);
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
 * PHY table 0x40 (core 0) and 0x60 (core 1) at 2.4 GHz: by cell, the
 * estimated power of 20 MHz OFDM (pa2gaN) in bits 7:0, of 40 MHz OFDM
 * (pa2g40aN) in 15:8, of CCK (pa2g20cckaN) in 23:16. All three or none.
 */
static void b67_board_est_2g(struct b67_board *b, const struct firmware *fw)
{
	static const char *const keys[] = { "pa2ga", "pa2g40a", "pa2g20ccka" };
	u32 v[4];
	s16 pa[ARRAY_SIZE(keys)][4];
	char key[16];
	unsigned int c, k, j;
	int i;

	for (c = 0; c < B67_PHY_AX_CORES; c++) {
		for (k = 0; k < ARRAY_SIZE(keys); k++) {
			snprintf(key, sizeof(key), "%s%u", keys[k], c);
			if (!b67_nvram_list(fw, key, v, 4))
				return;
			for (j = 0; j < 4; j++)
				pa[k][j] = (s16)v[j];
		}
		for (i = 0; i < B67_EST_CELLS; i++)
			b->est_2g[c][i] = b67_est_power(pa[0], i) |
					  b67_est_power(pa[1], i) << 8 |
					  b67_est_power(pa[2], i) << 16;
	}
	b->est_2g_valid = true;
}

int b67_board_load(struct b67_wl *wl)
{
	struct b67_board *b = &wl->board;
	struct device *dev = &wl->core->dev;
	const struct firmware *fw;
	const char *board;
	char name[96], *s;
	unsigned int c;
	int err;

	for (c = 0; c < B67_PHY_AX_CORES; c++) {
		memcpy(b->fem_2g[c], b67_axtab_0x0a_2g, sizeof(b->fem_2g[c]));
		b->avvmid_2g[c] = B67_AVVMID_DEFAULT;
	}
	b->est_2g_valid = false;

	if (of_property_read_string(of_root, "compatible", &board))
		return 0;
	snprintf(name, sizeof(name), "b67/%s.txt", board);
	for (s = name + strlen("b67/"); *s; s++)
		if (*s == '/')
			*s = '-';
	err = firmware_request_nowarn(&fw, name, dev);
	if (err == -ENOENT) {
		dev_info_once(dev, "no %s: the defaults' board data\n", name);
		return 0;
	}
	if (err) {
		dev_err(dev, "%s: request failed (%d)\n", name, err);
		return err;
	}
	b67_board_fem_2g(b, fw, dev);
	b67_board_avvmid(b, fw);
	b67_board_est_2g(b, fw);
	release_firmware(fw);
	return 0;
}
