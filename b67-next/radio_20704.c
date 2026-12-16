// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Broadcom 802.11ax wireless driver
 * 20704 radio: its init, its tuning to a channel and its own steps of the
 * AX-PHY's sequences, with their tables
 */

#include <linux/delay.h>

#include "b67.h"
#include "phy_ax.h"
#include "phy_ax_tune.h"
#include "radio_20704.h"
#include "tables_phy_ax.h"

/*
 * The radio's preferred values, which the init writes first: the RF cores',
 * then the shared ones. The 54 pairs, in this order, are a table of the
 * RAX50v2's wl.o (.rodata + 0xa2b00).
 */
static const u16 b67_radio_20704_prefregs[][2] = {
	{ 0x002e, 0x1cc3 }, { 0x0053, 0x0800 }, { 0x0054, 0x1000 },
	{ 0x006a, 0x0080 }, { 0x006f, 0xe0f0 }, { 0x0071, 0x038e },
	{ 0x0072, 0x0ef0 }, { 0x0073, 0x0c06 }, { 0x0075, 0x0380 },
	{ 0x009f, 0x1800 }, { 0x00a0, 0x8450 }, { 0x00a3, 0x7cbf },
	{ 0x00a4, 0x007f }, { 0x00a5, 0x0e00 }, { 0x01c4, 0xb7d4 },
	{ 0x01c7, 0x2000 }, { 0x01f2, 0x009e }, { 0x01f3, 0xecdb },
	{ 0x01f4, 0xf1ff },
	{ 0x022e, 0x1cc3 }, { 0x0253, 0x0800 }, { 0x0254, 0x1000 },
	{ 0x026a, 0x0080 }, { 0x026f, 0xe0f0 }, { 0x0271, 0x038e },
	{ 0x0272, 0x0ef0 }, { 0x0273, 0x0c06 }, { 0x0275, 0x0380 },
	{ 0x029f, 0x1800 }, { 0x02a0, 0x8450 }, { 0x02a3, 0x7cbf },
	{ 0x02a4, 0x007f }, { 0x02a5, 0x0e00 }, { 0x03c4, 0xb7d4 },
	{ 0x03c7, 0x2000 }, { 0x03f2, 0x009e }, { 0x03f3, 0xecdb },
	{ 0x03f4, 0xf1ff },
	{ 0x082a, 0x0000 }, { 0x0832, 0x1498 }, { 0x0833, 0x038c },
	{ 0x0839, 0x0207 }, { 0x0841, 0x5f41 }, { 0x0845, 0x098a },
	{ 0x0847, 0x3048 }, { 0x0849, 0x098a }, { 0x084a, 0x03d9 },
	{ 0x084b, 0x0027 }, { 0x084c, 0x0600 }, { 0x084d, 0x0700 },
	{ 0x0854, 0x0003 }, { 0x0858, 0x01b3 }, { 0x085a, 0x0646 },
	{ 0x09f5, 0xa678 },
};

const struct b67_radio_20704_rccal b67_radio_20704_rccal_passes[2] = {
	{
		.mod_2f0 = { { 0x0040, 0x0040 }, { 0x0000, 0x0000 } },
		.mod_2ee = { 0x1300, 0x1000 },
		.mod_2ef = { 0x022d, 0x022d },
		.start_us = { 147, 105 },
		.poll_us = { 134, 111 },
		.done_us = { 619, 618 },
	}, {
		.mod_2f0 = { { 0x0040, 0x0000 }, { 0x0010, 0x0010 } },
		.mod_2ee = { 0x5c00, 0x4000 },
		.mod_2ef = { 0x0327, 0x0102 },
		.start_us = { 104, 104 },
		.poll_us = { 127, 107 },
		.done_us = { 514, 515 },
	},
};

#define RADIOREGS(r00, r01, r02, r03, r04, r05, r06, r07, r08, r09, r10, r11,\
		  r12, r13, r14, r15)					\
	.radio_81b = r00,						\
	.radio_821 = r01,						\
	.radio_822 = r02,						\
	.radio_823 = r03,						\
	.radio_824 = r04,						\
	.radio_826 = r05,						\
	.radio_847 = r06,						\
	.radio_848 = r07,						\
	.radio_849 = r08,						\
	.radio_84a = r09,						\
	.radio_84b = r10,						\
	.radio_84c = r11,						\
	.radio_84d = r12,						\
	.radio_854 = r13,						\
	.radio_85a = r14,						\
	.radio_9f6 = r15

static const struct b67_radio_20704_chan
b67_radio_20704_chans[] = {
	{ /* channel 1 */
		.freq = 2412,
		.pll_mult = 36,
		RADIOREGS(0x8078, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3043, 0x0029, 0x0996, 0x03d9, 0x0027, 0x0514,
			  0x0614, 0x0003, 0x0646, 0xe400),
	},
	{ /* channel 2 */
		.freq = 2417,
		.pll_mult = 36,
		RADIOREGS(0x8078, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3043, 0x0029, 0x0996, 0x03d9, 0x0027, 0x0514,
			  0x0614, 0x0003, 0x0646, 0xe400),
	},
	{ /* channel 3 */
		.freq = 2422,
		.pll_mult = 36,
		RADIOREGS(0x8078, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3043, 0x0029, 0x0996, 0x03d9, 0x0027, 0x0514,
			  0x0614, 0x0003, 0x0646, 0xe400),
	},
	{ /* channel 4 */
		.freq = 2427,
		.pll_mult = 32,
		RADIOREGS(0x8082, 0x7c64, 0x6366, 0x0008, 0x0008, 0x0952,
			  0x304b, 0x0000, 0x098a, 0x03d9, 0x0027, 0x0af0,
			  0x0bf0, 0x0003, 0x0a06, 0xc400),
	},
	{ /* channel 5 */
		.freq = 2432,
		.pll_mult = 32,
		RADIOREGS(0x8082, 0x7d65, 0x6467, 0x0008, 0x0008, 0x0951,
			  0x304b, 0x0000, 0x098a, 0x03d9, 0x0027, 0x0af0,
			  0x0bf0, 0x0003, 0x0a06, 0xc400),
	},
	{ /* channel 6 */
		.freq = 2437,
		.pll_mult = 36,
		RADIOREGS(0x8076, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3043, 0x0029, 0x0996, 0x03d9, 0x0027, 0x0514,
			  0x0614, 0x0003, 0x0646, 0xe400),
	},
	{ /* channel 7 */
		.freq = 2442,
		.pll_mult = 36,
		RADIOREGS(0x8076, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3043, 0x0029, 0x0996, 0x03d9, 0x0027, 0x0514,
			  0x0614, 0x0003, 0x0646, 0xe400),
	},
	{ /* channel 8 */
		.freq = 2447,
		.pll_mult = 32,
		RADIOREGS(0x8082, 0x7f67, 0x6568, 0x0008, 0x0008, 0x0950,
			  0x304b, 0x0000, 0x098a, 0x03d9, 0x0027, 0x0af0,
			  0x0bf0, 0x0003, 0x0a06, 0xc400),
	},
	{ /* channel 9 */
		.freq = 2452,
		.pll_mult = 32,
		RADIOREGS(0x8082, 0x7f67, 0x6669, 0x0008, 0x0008, 0x0950,
			  0x304b, 0x0000, 0x098a, 0x03d9, 0x0027, 0x0af0,
			  0x0bf0, 0x0003, 0x0a06, 0xc400),
	},
	{ /* channel 10 */
		.freq = 2457,
		.pll_mult = 32,
		RADIOREGS(0x8082, 0x8068, 0x6669, 0x0008, 0x0008, 0x0950,
			  0x304b, 0x0000, 0x098a, 0x03d9, 0x0027, 0x0af0,
			  0x0bf0, 0x0003, 0x0a06, 0xc400),
	},
	{ /* channel 11 */
		.freq = 2462,
		.pll_mult = 32,
		RADIOREGS(0x8082, 0x8068, 0x676a, 0x0008, 0x0008, 0x094f,
			  0x304b, 0x0000, 0x098a, 0x03d9, 0x0027, 0x0af0,
			  0x0bf0, 0x0003, 0x0a06, 0xc400),
	},
	{ /* channel 36 */
		.freq = 5180,
		.pll_mult = 18,
		RADIOREGS(0x8068, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3086, 0x0029, 0x13e7, 0x03ce, 0x0032, 0x02ee,
			  0x03ee, 0x0005, 0x0a06, 0xe400),
	},
	{ /* channel 38 (40 MHz) */
		.freq = 5190,
		.pll_mult = 16,
		RADIOREGS(0x8082, 0x8f78, 0x7679, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x13ce, 0x03ce, 0x0032, 0x079e,
			  0x089e, 0x0005, 0x0a06, 0xc400),
	},
	{ /* channel 40 */
		.freq = 5200,
		.pll_mult = 16,
		RADIOREGS(0x8082, 0x9079, 0x777a, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x13ce, 0x03ce, 0x0032, 0x079e,
			  0x089e, 0x0005, 0x0a06, 0xc400),
	},
	{ /* channel 42 (80 MHz) */
		.freq = 5210,
		.pll_mult = 16,
		RADIOREGS(0x8082, 0x9079, 0x777a, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x13ce, 0x03ce, 0x0032, 0x079e,
			  0x089e, 0x0005, 0x0a06, 0xc400),
	},
	{ /* channel 44 */
		.freq = 5220,
		.pll_mult = 16,
		RADIOREGS(0x8082, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x13ce, 0x03ce, 0x0032, 0x079e,
			  0x089e, 0x0005, 0x0a06, 0xc400),
	},
	{ /* channel 46 (40 MHz) */
		.freq = 5230,
		.pll_mult = 16,
		RADIOREGS(0x8082, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x13ce, 0x03ce, 0x0032, 0x079e,
			  0x089e, 0x0005, 0x0a06, 0xc400),
	},
	{ /* channel 48 */
		.freq = 5240,
		.pll_mult = 16,
		RADIOREGS(0x8082, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x13ce, 0x03ce, 0x0032, 0x079e,
			  0x089e, 0x0005, 0x0a06, 0xc400),
	},
	/*
	 * 5260-5720 MHz: the 28 centres of the DFS chanspecs of
	 * phy/channels.md, addendum of 2026-12-05 and its stock session 6a
	 * addendum (channels-5g-dfs.tsv [M]), generated from the TSV. R 0x821,
	 * 0x823, 0x824, 0x826, 0x84a, 0x84b and 0x85a are those of the other 5
	 * GHz rows (the addendum: the same as at 36-48 and 149-165); of R 0x06e
	 * bits 15:12 are written, the low byte's bits 2:1 are not the channel's
	 * (phy/dfs.md 17.1). The PLL's mode B, at 5320, 5500, 5540-5560, 5580,
	 * 5620 and 5630 MHz, is the TSV's (R 0x847, 0x848, 0x9f6): no rule is
	 * known for which centres have it.
	 */
	{ /* channel 52 */
		.freq = 5260,
		.pll_mult = 16,
		RADIOREGS(0x8080, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x14fa, 0x03ce, 0x0032, 0x079e,
			  0x089e, 0x0005, 0x0a06, 0xc400),
	},
	{ /* channel 54 (40 MHz) */
		.freq = 5270,
		.pll_mult = 16,
		RADIOREGS(0x8080, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x14fa, 0x03ce, 0x0032, 0x079e,
			  0x089e, 0x0005, 0x0a06, 0xc400),
	},
	{ /* channel 56 */
		.freq = 5280,
		.pll_mult = 16,
		RADIOREGS(0x8080, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x14fa, 0x03ce, 0x0032, 0x079e,
			  0x089e, 0x0005, 0x0a06, 0xc400),
	},
	{ /* channel 58 (80 MHz) */
		.freq = 5290,
		.pll_mult = 16,
		RADIOREGS(0x807e, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x14fa, 0x03ce, 0x0032, 0x079e,
			  0x089e, 0x0005, 0x0a06, 0xc400),
	},
	{ /* channel 60 */
		.freq = 5300,
		.pll_mult = 16,
		RADIOREGS(0x807e, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x14fa, 0x03ce, 0x0032, 0x079e,
			  0x089e, 0x0005, 0x0a06, 0xc400),
	},
	{ /* channel 62 (40 MHz) */
		.freq = 5310,
		.pll_mult = 16,
		RADIOREGS(0x807e, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x14fa, 0x03ce, 0x0032, 0x079e,
			  0x089e, 0x0005, 0x0a06, 0xc400),
	},
	{ /* channel 64 (mode B) */
		.freq = 5320,
		.pll_mult = 18,
		RADIOREGS(0x8062, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3086, 0x0029, 0x1515, 0x03ce, 0x0032, 0x02ee,
			  0x03ee, 0x0005, 0x0a06, 0xe400),
	},
	{ /* channel 100 (mode B) */
		.freq = 5500,
		.pll_mult = 18,
		RADIOREGS(0x805c, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3086, 0x0029, 0x1661, 0x03ce, 0x0032, 0x0190,
			  0x0290, 0x0008, 0x0a06, 0xe400),
	},
	{ /* channel 102 (40 MHz) */
		.freq = 5510,
		.pll_mult = 16,
		RADIOREGS(0x8074, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x0514,
			  0x0614, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 104 */
		.freq = 5520,
		.pll_mult = 16,
		RADIOREGS(0x8074, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x0514,
			  0x0614, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 106 (80 MHz) */
		.freq = 5530,
		.pll_mult = 16,
		RADIOREGS(0x8074, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x0514,
			  0x0614, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 108 (mode B) */
		.freq = 5540,
		.pll_mult = 18,
		RADIOREGS(0x805a, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3086, 0x0029, 0x1661, 0x03ce, 0x0032, 0x0190,
			  0x0290, 0x0008, 0x0a06, 0xe400),
	},
	{ /* channel 110 (40 MHz, mode B) */
		.freq = 5550,
		.pll_mult = 18,
		RADIOREGS(0x805a, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3086, 0x0029, 0x1661, 0x03ce, 0x0032, 0x0190,
			  0x0290, 0x0008, 0x0a06, 0xe400),
	},
	{ /* channel 112 (mode B) */
		.freq = 5560,
		.pll_mult = 18,
		RADIOREGS(0x805a, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3086, 0x0029, 0x1661, 0x03ce, 0x0032, 0x0190,
			  0x0290, 0x0008, 0x0a06, 0xe400),
	},
	{ /* channel 116 (mode B) */
		.freq = 5580,
		.pll_mult = 18,
		RADIOREGS(0x8058, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3086, 0x0029, 0x1661, 0x03ce, 0x0032, 0x0190,
			  0x0290, 0x0008, 0x0a06, 0xe400),
	},
	{ /* channel 118 (40 MHz) */
		.freq = 5590,
		.pll_mult = 16,
		RADIOREGS(0x8072, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x0514,
			  0x0614, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 120 */
		.freq = 5600,
		.pll_mult = 16,
		RADIOREGS(0x8070, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x0514,
			  0x0614, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 122 (80 MHz) */
		.freq = 5610,
		.pll_mult = 16,
		RADIOREGS(0x8070, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x0514,
			  0x0614, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 124 (mode B) */
		.freq = 5620,
		.pll_mult = 18,
		RADIOREGS(0x8058, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3086, 0x0029, 0x1661, 0x03ce, 0x0032, 0x0190,
			  0x0290, 0x0008, 0x0a06, 0xe400),
	},
	{ /* channel 126 (40 MHz, mode B) */
		.freq = 5630,
		.pll_mult = 18,
		RADIOREGS(0x8058, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3086, 0x0029, 0x1661, 0x03ce, 0x0032, 0x0190,
			  0x0290, 0x0008, 0x0a06, 0xe400),
	},
	{ /* channel 128 */
		.freq = 5640,
		.pll_mult = 16,
		RADIOREGS(0x8070, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x0514,
			  0x0614, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 132 */
		.freq = 5660,
		.pll_mult = 16,
		RADIOREGS(0x806e, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x0514,
			  0x0614, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 134 (40 MHz) */
		.freq = 5670,
		.pll_mult = 16,
		RADIOREGS(0x806e, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x0514,
			  0x0614, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 136 */
		.freq = 5680,
		.pll_mult = 16,
		RADIOREGS(0x806e, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x0514,
			  0x0614, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 138 (80 MHz) */
		.freq = 5690,
		.pll_mult = 16,
		RADIOREGS(0x806e, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x0514,
			  0x0614, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 140 */
		.freq = 5700,
		.pll_mult = 16,
		RADIOREGS(0x806c, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x02ee,
			  0x03ee, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 142 (40 MHz) */
		.freq = 5710,
		.pll_mult = 16,
		RADIOREGS(0x806c, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x02ee,
			  0x03ee, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 144 */
		.freq = 5720,
		.pll_mult = 16,
		RADIOREGS(0x806c, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x02ee,
			  0x03ee, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 149 */
		.freq = 5745,
		.pll_mult = 16,
		RADIOREGS(0x806a, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x02ee,
			  0x03ee, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 151 (40 MHz) */
		.freq = 5755,
		.pll_mult = 16,
		RADIOREGS(0x806a, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x02ee,
			  0x03ee, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 153 */
		.freq = 5765,
		.pll_mult = 16,
		RADIOREGS(0x806a, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x02ee,
			  0x03ee, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 155 (80 MHz) */
		.freq = 5775,
		.pll_mult = 16,
		RADIOREGS(0x806a, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x02ee,
			  0x03ee, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 157 */
		.freq = 5785,
		.pll_mult = 16,
		RADIOREGS(0x806a, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x02ee,
			  0x03ee, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 159 (40 MHz) */
		.freq = 5795,
		.pll_mult = 16,
		RADIOREGS(0x8068, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x02ee,
			  0x03ee, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 161 */
		.freq = 5805,
		.pll_mult = 16,
		RADIOREGS(0x8068, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x02ee,
			  0x03ee, 0x0008, 0x0a06, 0xc400),
	},
	{ /* channel 165 */
		.freq = 5825,
		.pll_mult = 16,
		RADIOREGS(0x8068, 0x9079, 0x787b, 0x0007, 0x0007, 0x0847,
			  0x3096, 0x0000, 0x1644, 0x03ce, 0x0032, 0x02ee,
			  0x03ee, 0x0008, 0x0a06, 0xc400),
	},
};

const struct b67_radio_20704_chan *b67_radio_20704_find(u16 freq)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(b67_radio_20704_chans); i++) {
		if (b67_radio_20704_chans[i].freq == freq)
			return &b67_radio_20704_chans[i];
	}

	return NULL;
}

/*
 * The channels' fields, tables of the RAX50v2's wl.o (.rodata + 0xa0250 at
 * 2.4 GHz, + 0xa1e50 at 5 GHz), the ones that the captures fit: the
 * RAX50v2's at 2.4 GHz, the RT-AX56U's WLAN1 at 5 GHz. wl.o has three
 * tables of each band: at 2.4 GHz they are the same, at 5 GHz they differ
 * in fields 3 and 4. Its tables at .rodata + 0x9f230 to + 0xa0250, of both
 * bands in one, differ at 2.4 GHz in fields 7 and 8, which no capture fits.
 */
static const struct b67_radio_20704_chan_fields
b67_radio_20704_chan_fields_2g[] = {
	{   1, 2412, { 15, 15, 15, 12, 12, 14, 14, 15, 15,  1,  1,  0 } },
	{   2, 2417, { 15, 15, 15, 12, 12, 14, 14, 15, 15,  1,  1,  0 } },
	{   3, 2422, { 15, 15, 15, 12, 12, 14, 14, 15, 15,  1,  1,  0 } },
	{   4, 2427, { 15, 15, 15, 11, 11, 13, 13, 14, 14,  1,  1,  0 } },
	{   5, 2432, { 14, 15, 15, 11, 11, 13, 13, 14, 14,  1,  1,  0 } },
	{   6, 2437, { 14, 15, 15, 11, 11, 13, 13, 14, 14,  1,  1,  0 } },
	{   7, 2442, { 14, 15, 15, 11, 11, 13, 13, 14, 14,  1,  1,  0 } },
	{   8, 2447, { 14, 15, 15, 11, 11, 13, 13, 14, 14,  1,  1,  0 } },
	{   9, 2452, { 14, 15, 15, 11, 11, 13, 13, 14, 14,  1,  1,  0 } },
	{  10, 2457, { 14, 15, 15, 11, 11, 13, 13, 14, 14,  1,  1,  0 } },
	{  11, 2462, { 14, 15, 15, 10, 10, 13, 13, 14, 14,  1,  1,  0 } },
	{  12, 2467, { 14, 15, 15, 10, 10, 13, 13, 14, 14,  1,  1,  0 } },
	{  13, 2472, { 13, 15, 15, 10, 10, 13, 13, 14, 14,  1,  1,  0 } },
	{  14, 2484, { 13, 15, 15, 10, 10, 13, 13, 14, 14,  1,  1,  0 } },
};

static const struct b67_radio_20704_chan_fields
b67_radio_20704_chan_fields_5g[] = {
	{ 65535, 4915, { 15, 13, 13, 13, 13,  3,  3,  1,  1,  1,  1,  0 } },
	{ 184, 4920, { 15, 13, 13, 13, 13,  3,  3,  1,  1,  1,  1,  0 } },
	{ 185, 4925, { 15, 13, 13, 13, 13,  3,  3,  1,  1,  1,  1,  0 } },
	{ 187, 4935, { 15, 13, 13, 13, 13,  3,  3,  1,  1,  1,  1,  0 } },
	{ 188, 4940, { 15, 13, 13, 13, 13,  3,  3,  1,  1,  1,  1,  0 } },
	{ 189, 4945, { 15, 13, 13, 13, 13,  3,  3,  1,  1,  1,  1,  0 } },
	{ 192, 4960, { 15, 12, 12, 13, 13,  3,  3,  1,  1,  1,  1,  0 } },
	{ 196, 4980, { 15, 12, 12, 12, 12,  3,  3,  1,  1,  1,  1,  0 } },
	{ 207, 5035, { 15, 12, 12, 12, 12,  3,  3,  1,  1,  1,  1,  0 } },
	{ 208, 5040, { 15, 12, 12, 12, 12,  3,  3,  1,  1,  1,  1,  0 } },
	{ 209, 5045, { 15, 11, 11, 12, 12,  3,  3,  1,  1,  1,  1,  0 } },
	{ 210, 5050, { 15, 11, 11, 11, 11,  3,  3,  1,  1,  1,  1,  0 } },
	{ 212, 5060, { 15, 11, 11, 11, 11,  3,  3,  1,  1,  1,  1,  0 } },
	{ 216, 5080, { 15, 11, 11, 11, 11,  3,  3,  1,  1,  1,  1,  0 } },
	{  34, 5170, { 14, 10, 10, 10, 10,  3,  3,  1,  1,  1,  1,  0 } },
	{  36, 5180, { 14, 10, 10,  9,  9,  3,  3,  1,  1,  1,  1,  0 } },
	{  38, 5190, { 14, 10, 10,  9,  9,  3,  3,  1,  1,  1,  1,  0 } },
	{  40, 5200, { 14, 10, 10, 11, 11,  3,  3,  1,  1,  1,  1,  0 } },
	{  42, 5210, { 14, 10, 10, 11, 11,  3,  3,  1,  1,  1,  1,  0 } },
	{  44, 5220, { 13, 10, 10, 11, 11,  3,  3,  1,  1,  1,  1,  0 } },
	{  46, 5230, { 13,  9,  9, 11, 11,  3,  3,  1,  1,  1,  1,  0 } },
	{  48, 5240, { 13,  9,  9, 11, 11,  3,  3,  1,  1,  1,  1,  0 } },
	{  50, 5250, { 13,  9,  9, 11, 11,  3,  3,  1,  1,  1,  1,  0 } },
	{  52, 5260, { 13,  9,  9, 11, 11,  3,  3,  1,  1,  1,  1,  0 } },
	{  54, 5270, { 13,  9,  9, 11, 11,  3,  3,  1,  1,  1,  1,  0 } },
	{  56, 5280, { 12,  9,  9, 10, 10,  3,  3,  1,  1,  1,  1,  0 } },
	{  58, 5290, { 12,  9,  9, 10, 10,  3,  3,  1,  1,  1,  1,  0 } },
	{  60, 5300, { 12,  9,  9, 10, 10,  3,  3,  1,  1,  1,  1,  0 } },
	{  62, 5310, { 12,  9,  9, 10, 10,  3,  3,  1,  1,  1,  1,  0 } },
	{  64, 5320, { 12,  8,  8, 10, 10,  3,  3,  1,  1,  1,  1,  0 } },
	{ 100, 5500, {  9,  7,  7,  6,  6,  3,  3,  1,  1,  1,  1,  0 } },
	{ 102, 5510, {  9,  6,  6,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 104, 5520, {  9,  6,  6,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 106, 5530, {  9,  6,  6,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 108, 5540, {  8,  6,  6,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 110, 5550, {  8,  6,  6,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 112, 5560, {  8,  6,  6,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 114, 5570, {  8,  6,  6,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 116, 5580, {  8,  6,  6,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 118, 5590, {  8,  6,  6,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 120, 5600, {  7,  5,  5,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 122, 5610, {  7,  5,  5,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 124, 5620, {  7,  5,  5,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 126, 5630, {  7,  5,  5,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 128, 5640, {  7,  5,  5,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 130, 5650, {  7,  5,  5,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 132, 5660, {  7,  5,  5,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 134, 5670, {  6,  5,  5,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 136, 5680, {  6,  5,  5,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 138, 5690, {  6,  4,  4,  7,  7,  3,  3,  0,  0,  0,  0,  0 } },
	{ 140, 5700, {  6,  4,  4,  7,  7,  3,  3,  0,  0,  0,  0,  0 } },
	{ 142, 5710, {  6,  4,  4,  7,  7,  3,  3,  0,  0,  0,  0,  0 } },
	{ 144, 5720, {  6,  4,  4,  7,  7,  3,  3,  0,  0,  0,  0,  0 } },
	{ 145, 5725, {  6,  4,  4,  7,  7,  3,  3,  0,  0,  0,  0,  0 } },
	{ 146, 5730, {  5,  4,  4,  7,  7,  3,  3,  0,  0,  0,  0,  0 } },
	{ 147, 5735, {  5,  4,  4,  7,  7,  3,  3,  0,  0,  0,  0,  0 } },
	{ 148, 5740, {  5,  4,  4,  7,  7,  3,  3,  0,  0,  0,  0,  0 } },
	{ 149, 5745, {  5,  4,  4,  7,  7,  3,  3,  0,  0,  0,  0,  0 } },
	{ 151, 5755, {  5,  4,  4,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 153, 5765, {  5,  4,  4,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 155, 5775, {  5,  4,  4,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 157, 5785, {  5,  3,  3,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 159, 5795, {  4,  3,  3,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 161, 5805, {  4,  3,  3,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 163, 5815, {  4,  3,  3,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 165, 5825, {  4,  3,  3,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 167, 5835, {  4,  3,  3,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 169, 5845, {  4,  3,  3,  6,  6,  3,  3,  0,  0,  0,  0,  0 } },
	{ 170, 5850, {  4,  3,  3,  0,  0,  3,  3,  0,  0,  0,  0,  0 } },
	{ 171, 5855, {  4,  3,  3,  0,  0,  3,  3,  0,  0,  0,  0,  0 } },
	{ 173, 5865, {  4,  3,  3,  0,  0,  3,  3,  0,  0,  0,  0,  0 } },
	{ 175, 5875, {  4,  3,  3,  0,  0,  3,  3,  0,  0,  0,  0,  0 } },
	{ 177, 5885, {  4,  3,  3,  0,  0,  3,  3,  0,  0,  0,  0,  0 } },
	{ 179, 5895, {  4,  3,  3,  0,  0,  3,  3,  0,  0,  0,  0,  0 } },
	{ 180, 5900, {  3,  2,  2,  0,  0,  3,  3,  0,  0,  0,  0,  0 } },
};

const struct b67_radio_20704_chan_fields *
b67_radio_20704_chan_fields_find(u16 freq)
{
	const struct b67_radio_20704_chan_fields *rows;
	unsigned int i, n;

	if (freq < 4000) {
		rows = b67_radio_20704_chan_fields_2g;
		n = ARRAY_SIZE(b67_radio_20704_chan_fields_2g);
	} else {
		rows = b67_radio_20704_chan_fields_5g;
		n = ARRAY_SIZE(b67_radio_20704_chan_fields_5g);
	}
	for (i = 0; i < n; i++) {
		if (rows[i].freq == freq)
			return &rows[i];
	}

	return NULL;
}

void b67_radio_20704_upload_prefregs(struct b67_wl *wl, bool is_5g)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(b67_radio_20704_prefregs); i++) {
		/* The 2.4 GHz captures pause here, before core 0's 0x075 */
		if (!is_5g && i == 8)
			fsleep(91);
		b67_radio_write(wl, b67_radio_20704_prefregs[i][0],
				b67_radio_20704_prefregs[i][1]);
	}
}

static u32 b67_radio_20704_poll_read(struct b67_wl *wl, u16 reg)
{
	return b67_radio_read(wl, reg);
}

/* Inference: radio 0x087a takes a measured value */
static void b67_radio_20704_pll_087a(struct b67_wl *wl)
{
	u16 v;

	v = b67_radio_read(wl, B67_RADIO_AX_PLL_0882);
	v &= B67_RADIO_AX_PLL_0882_MASK;
	b67_radio_rmw(wl, B67_RADIO_AX_PLL_087A,
		      B67_RADIO_AX_PLL_087A_MASK, v);
}

/* Inference: the bring-up and calibration of the PLL */
static void b67_radio_20704_pll_init(struct b67_wl *wl,
				     const struct b67_phy_ax_tune *t)
{
	static const u16 radio_080d[] = {
		0x080d, 0x080d, 0x080d, 0x080d, 0x080d, 0x080d, 0x080f,
	};
	unsigned int core;
	u16 co;

	b67_radio_set(wl, 0x0884, 0x0008);
	b67_radio_set(wl, 0x09fa, 0x0100);
	b67_radio_set(wl, 0x09fa, 0x1000);
	b67_radio_ax_rewrite(wl, 0x080e);
	b67_radio_set(wl, 0x080e, 0x0001);
	b67_radio_ax_rewrite_list(wl, 0, radio_080d, ARRAY_SIZE(radio_080d));
	b67_radio_set(wl, 0x080f, 0x0100);
	b67_radio_set(wl, 0x09f9, 0x2000);
	b67_radio_set(wl, 0x09f9, 0x4000);
	b67_radio_set(wl, 0x083c, 0x0032);
	b67_radio_ax_rewrite(wl, 0x0815);
	b67_radio_ax_rewrite(wl, 0x083d);
	b67_radio_set(wl, 0x0815, 0x0010);
	b67_radio_clear(wl, 0x09f9, 0x4000);
	b67_radio_clear(wl, 0x09f9, 0x2000);
	b67_radio_ax_rewrite(wl, 0x088b);
	b67_radio_set(wl, 0x09f9, 0x2000);
	b67_radio_ax_rewrite(wl, 0x087b);
	b67_radio_clear(wl, 0x087b, 0x0008);
	b67_radio_ax_rewrite(wl, 0x087b);
	b67_radio_set(wl, 0x087b, 0x0020);
	b67_radio_set(wl, 0x0815, 0x0040);
	fsleep(34);
	b67_radio_ax_rewrite(wl, 0x0812);
	b67_radio_clear(wl, 0x0812, 0x4000);
	fsleep(35);
	b67_radio_set(wl, 0x087b, 0x0001);
	fsleep(t->is_5g ? 30 : 29);
	b67_radio_read(wl, B67_RADIO_AX_PLL_0882);
	for (core = 0; core < B67_PHY_AX_CORES; core++) {
		co = core * B67_PHY_AX_CORE_STRIDE;
		b67_radio_set(wl, 0x0056 + co, 0x0001);
		b67_radio_ax_rewrite(wl, 0x006a + co);
	}
	b67_radio_20704_pll_087a(wl);
	b67_radio_set(wl, 0x087b, 0x0040);
	b67_radio_set(wl, 0x087b, 0x0008);
	b67_radio_clear(wl, 0x087b, 0x0002);
	b67_radio_clear(wl, 0x087b, 0x0001);
	b67_radio_clear(wl, 0x09f9, 0x2000);
	b67_radio_set(wl, 0x09f9, 0x2000);
	b67_radio_set(wl, 0x09f9, 0x4000);
	b67_radio_set(wl, 0x0231, 0x0100);
	b67_radio_set(wl, 0x03e9, 0x0001);
	b67_radio_ax_rewrite(wl, 0x0813);
	b67_radio_set(wl, B67_RADIO_AX_PLL_087C, 0x0001);
	fsleep(t->is_5g ? 1013 : 1005);
	b67_radio_read(wl, B67_RADIO_AX_PLL_087C);
	b67_radio_read(wl, B67_RADIO_AX_PLL_087C);
	b67_radio_ax_mod(wl, 0x083d, t->is_5g ? 0x0004 : 0x0007, 0x0005);
	b67_radio_ax_rewrite(wl, 0x0815);
	b67_radio_ax_mod(wl, 0x083c, t->is_5g ? 0x0004 : 0x0007, 0x0005);
	b67_radio_ax_rewrite(wl, 0x0815);
	b67_radio_clear(wl, 0x0231, 0x0100);
	b67_radio_clear(wl, 0x03e9, 0x0001);
	b67_radio_clear(wl, 0x0813, 0x0080);
	b67_radio_clear(wl, B67_RADIO_AX_PLL_087C, 0x0001);
	b67_radio_clear(wl, 0x09f9, 0x4000);
	b67_radio_clear(wl, 0x09f9, 0x2000);
	b67_radio_set(wl, 0x09f9, 0x2000);
}

/* The result is the difference of the engine's two. */
static int b67_radio_20704_rccal_pass(struct b67_wl *wl,
				      const struct b67_phy_ax_tune *t,
				      const struct b67_radio_20704_rccal *p,
				      int *result)
{
	unsigned int band = t->is_5g ? 0 : 1;
	u16 res_2f4;
	int err;

	b67_radio_ax_rewrite(wl, B67_RADIO_AX_RCCAL_CTL);
	b67_radio_ax_mod(wl, B67_RADIO_AX_RCCAL_2F0, p->mod_2f0[0].mask,
			 p->mod_2f0[0].set);
	b67_radio_ax_mod(wl, B67_RADIO_AX_RCCAL_2F0, p->mod_2f0[1].mask,
			 p->mod_2f0[1].set);
	b67_radio_ax_mod(wl, B67_RADIO_AX_RCCAL_CTL, p->mod_2ee.mask,
			 p->mod_2ee.set);
	b67_radio_ax_mod(wl, B67_RADIO_AX_RCCAL_2EF, p->mod_2ef.mask,
			 p->mod_2ef.set);
	b67_radio_ax_rewrite(wl, B67_RADIO_AX_RCCAL_2F0);
	b67_radio_set(wl, B67_RADIO_AX_RCCAL_2F0, 0x0001);
	fsleep(39);
	b67_radio_ax_rewrite(wl, B67_RADIO_AX_RCCAL_CTL);
	b67_radio_set(wl, B67_RADIO_AX_RCCAL_CTL, B67_RADIO_AX_RCCAL_CTL_START);
	fsleep(p->start_us[band]);
	err = __b67_phy_ax_poll(wl, "radio", b67_radio_20704_poll_read,
				B67_RADIO_AX_RCCAL_STAT, B67_RADIO_AX_RCCAL_STAT_DONE,
				B67_RADIO_AX_RCCAL_STAT_DONE, p->poll_us[band]);
	if (err)
		return err;
	fsleep(p->done_us[band]);
	b67_radio_clear(wl, B67_RADIO_AX_RCCAL_CTL, B67_RADIO_AX_RCCAL_CTL_START);
	res_2f4 = b67_radio_read(wl, B67_RADIO_AX_RCCAL_RES_2F4);
	*result = b67_radio_read(wl, B67_RADIO_AX_RCCAL_RES_2F2) - res_2f4;
	b67_radio_clear(wl, B67_RADIO_AX_RCCAL_2F0, 0x0001);

	return 0;
}

/*
 * What the registers do is unknown. The factor is a fit: it gives every
 * captured value of the stock driver, and these are well within the bounds.
 */
static void b67_radio_20704_rccal_apply(struct b67_wl *wl, int result)
{
	int val = (result * 3137 + 256) >> 9;
	unsigned int core;
	u16 co;

	if (val < 0x1000 || val > 0x1400) {
		dev_warn(&wl->core->dev, "radio 20704: rccal result %d not used\n",
			 result);
		return;
	}
	for (core = 0; core < B67_PHY_AX_CORES; core++) {
		co = core * B67_PHY_AX_CORE_STRIDE;
		b67_radio_rmw(wl, 0x0085 + co, 0xffff, val);
		b67_radio_rmw(wl, 0x0049 + co, 0xffff, val);
		b67_radio_rmw(wl, 0x004a + co, 0xffff, val);
	}
}

/*
 * Inference: an RC calibration. What uses the second pass's result is
 * unknown.
 */
static int b67_radio_20704_rccal(struct b67_wl *wl,
				 const struct b67_phy_ax_tune *t)
{
	int results[ARRAY_SIZE(b67_radio_20704_rccal_passes)];
	unsigned int i;
	int err;

	for (i = 0; i < ARRAY_SIZE(b67_radio_20704_rccal_passes); i++) {
		err = b67_radio_20704_rccal_pass(wl, t,
						 &b67_radio_20704_rccal_passes[i],
						 &results[i]);
		if (err)
			return err;
	}
	b67_radio_20704_rccal_apply(wl, results[0]);

	return 0;
}

int b67_radio_20704_init(struct b67_wl *wl,
			 const struct b67_phy_ax_tune *t)
{
	unsigned int core;
	u16 co;
	int err;

	b67_radio_20704_upload_prefregs(wl, t->is_5g);

	b67_radio_set(wl, 0x088b, 0x0001);
	b67_radio_set(wl, 0x088c, 0x0004);
	b67_radio_set(wl, 0x09f6, 0x4000);
	b67_radio_set(wl, B67_RADIO_AX_PLL_088A, 0x0001);
	b67_radio_set(wl, B67_RADIO_AX_PLL_088A, 0x0100);
	b67_radio_set(wl, B67_RADIO_AX_PLL_088A, 0x0002);
	b67_radio_ax_rewrite(wl, B67_RADIO_AX_PLL_088A);
	for (core = 0; core < B67_PHY_AX_CORES; core++) {
		co = core * B67_PHY_AX_CORE_STRIDE;
		b67_radio_set(wl, 0x01f1 + co, 0x4000);
		b67_radio_set(wl, 0x01f1 + co, 0x8000);
		b67_radio_set(wl, 0x01f1 + co, 0x0002);
		b67_radio_set(wl, 0x01f1 + co, 0x2000);
		b67_radio_set(wl, 0x01f2 + co, 0x0001);
		b67_radio_set(wl, 0x01f2 + co, 0x0040);
		b67_radio_set(wl, 0x01f2 + co, 0x0800);
		b67_radio_set(wl, 0x01f2 + co, 0x1000);
	}
	for (core = 0; core < B67_PHY_AX_CORES; core++) {
		co = core * B67_PHY_AX_CORE_STRIDE;
		b67_radio_set(wl, 0x01f2 + co, 0x0020);
		b67_radio_set(wl, 0x01f2 + co, 0x0200);
		b67_radio_set(wl, 0x00a3 + co, 0x8000);
	}

	b67_phy_write(wl, 0x0417, 0x000d);
	b67_phy_write(wl, 0x0408, 0x0002);
	b67_phy_write(wl, B67_PHY_AX_BOTH_CORES | 0x0728, 0x0180);
	fsleep(t->is_5g ? 1033 : 1002);
	b67_phy_write(wl, 0x0417, 0x0004);
	b67_phy_write(wl, B67_PHY_AX_BOTH_CORES | 0x0728, 0x0080);
	b67_phy_write(wl, B67_PHY_AX_BOTH_CORES | 0x0720, 0x0180);

	b67_radio_20704_pll_init(wl, t);
	err = b67_radio_20704_rccal(wl, t);
	if (err)
		return err;

	b67_radio_clear(wl, 0x09f9, 0x2000);
	b67_radio_set(wl, 0x083e, 0x0020);
	b67_radio_set(wl, 0x083e, 0x0010);
	b67_radio_set(wl, 0x0837, 0x0020);
	b67_radio_set(wl, 0x0837, 0x0010);
	b67_radio_set(wl, 0x083e, 0x0400);
	b67_radio_set(wl, 0x083e, 0x0100);
	b67_radio_set(wl, 0x083e, 0x0200);
	b67_radio_set(wl, 0x083e, 0x0080);
	b67_radio_set(wl, 0x0818, 0x2000);
	b67_radio_set(wl, 0x0829, 0x0008);
	b67_radio_set(wl, 0x0829, 0x0002);
	b67_radio_set(wl, 0x0829, 0x0010);
	b67_radio_ax_rewrite(wl, 0x0827);
	b67_radio_set(wl, 0x0829, 0x1a00);
	b67_radio_ax_rewrite(wl, 0x0831);
	b67_radio_ax_rewrite(wl, 0x0825);
	b67_radio_ax_rewrite(wl, 0x0833);
	b67_radio_set(wl, 0x09f6, 0x8000);

	return 0;
}

static void b67_radio_20704_channel_setup_5g(struct b67_wl *wl,
					     const struct b67_phy_ax_tune *t)
{
	static const u16 radio_01c6[] = {
		0x01c6, 0x002d, 0x01c6, 0x01c9, 0x01c9, 0x01c9, 0x01f3,
	};
	static const u16 radio_09f6[] = {
		0x09f6, 0x088a, 0x088a, 0x09f6, 0x09f5,
	};
	const u8 *cf = t->cf->v;
	unsigned int core;
	u16 co;

	b67_radio_ax_mod(wl, 0x09f5, 0x000f, cf[B67_RADIO_20704_CF_9F5]);
	b67_radio_ax_mod(wl, 0x01f4, 0x000f, cf[B67_RADIO_20704_CF_1F4_5G]);
	b67_radio_ax_mod(wl, 0x03f4, 0x000f, cf[B67_RADIO_20704_CF_1F4_5G + 1]);
	b67_radio_ax_mod(wl, 0x006e, 0xf000,
			 cf[B67_RADIO_20704_CF_06E_5G] << 12);
	b67_radio_ax_mod(wl, 0x026e, 0xf000,
			 cf[B67_RADIO_20704_CF_06E_5G + 1] << 12);
	b67_radio_ax_rewrite(wl, 0x0073);
	b67_radio_ax_rewrite(wl, 0x0273);
	b67_radio_ax_mod(wl, 0x002d, t->sw ? 0x0001 : 0x0007,
			 cf[B67_RADIO_20704_CF_02D_5G]);
	b67_radio_ax_mod(wl, 0x022d, t->sw ? 0x0001 : 0x0007,
			 cf[B67_RADIO_20704_CF_02D_5G + 1]);
	b67_radio_ax_mod(wl, 0x01c6, t->sw ? 0x0008 : 0x0038,
			 cf[B67_RADIO_20704_CF_1C6_5G] << 3);
	b67_radio_ax_mod(wl, 0x03c6, t->sw ? 0x0008 : 0x0038,
			 cf[B67_RADIO_20704_CF_1C6_5G + 1] << 3);
	for (core = 0; core < B67_PHY_AX_CORES; core++) {
		co = core * B67_PHY_AX_CORE_STRIDE;
		b67_radio_ax_rewrite(wl, 0x01f1 + co);
		b67_radio_ax_rewrite(wl, 0x01f1 + co);
		b67_radio_ax_mod(wl, 0x01f6 + co, t->up & 0x0400, 0x0400);
		b67_radio_ax_rewrite(wl, 0x01f1 + co);
		b67_radio_ax_mod(wl, 0x01f6 + co, t->up & 0x0800, 0x0800);
		b67_radio_ax_mod(wl, 0x01f2 + co, t->up & 0x0100, 0x0100);
		b67_radio_ax_mod(wl, 0x01f2 + co, t->up & 0x0400, 0x0400);
		b67_radio_ax_mod(wl, 0x01f1 + co, t->up & 0x0400, 0x0000);
		b67_radio_ax_rewrite(wl, 0x0074 + co);
		b67_radio_ax_mod(wl, 0x0074 + co, t->up & 0x4000, 0x4000);
		b67_radio_ax_mod(wl, 0x0073 + co, t->up & 0x0001, 0x0001);
		b67_radio_ax_mod(wl, 0x002e + co, t->up & 0x0003, 0x0000);
		b67_radio_ax_rewrite(wl, 0x002e + co);
		if (!t->sw && !core)
			fsleep(27);
		b67_radio_ax_mod(wl, 0x0029 + co, t->up & 0x0001, 0x0001);
		b67_radio_ax_rewrite(wl, 0x01df + co);
		b67_radio_ax_mod(wl, 0x0018 + co, t->up & 0x0008, 0x0008);
		b67_radio_ax_mod(wl, 0x01c6 + co, t->up & 0x0004, 0x0004);
		b67_radio_ax_mod(wl, 0x0029 + co, t->up & 0x0004, 0x0004);
		b67_radio_ax_rewrite_list(wl, co, radio_01c6,
					  ARRAY_SIZE(radio_01c6));
		b67_radio_ax_mod(wl, 0x002d + co, t->up & 0x0010, 0x0010);
	}
	b67_radio_ax_mod(wl, B67_RADIO_AX_PLL_088A, t->up & 0x0080, 0x0080);
	b67_radio_ax_rewrite_list(wl, 0, radio_09f6, ARRAY_SIZE(radio_09f6));
}

static void b67_radio_20704_channel_setup_2g(struct b67_wl *wl,
					     const struct b67_phy_ax_tune *t)
{
	static const u16 radio_01f2[] = { 0x01f2, 0x01f2, 0x01f1, 0x01c9 };
	static const struct b67_phy_ax_gap gaps_01f2_i2[] = { { 2, 46 }, { } };
	static const u16 radio_01c6[] = {
		0x01c6, 0x002d, 0x002d, 0x01c9, 0x01c9, 0x01c9, 0x01f3,
	};
	const u8 *cf = t->cf->v;
	unsigned int core;
	u16 co;

	if (!t->sw)
		fsleep(79);
	b67_radio_ax_mod(wl, 0x09f5, t->sw ? 0x0001 : 0x0007,
			 cf[B67_RADIO_20704_CF_9F5]);
	b67_radio_ax_rewrite(wl, 0x006e);
	b67_radio_ax_rewrite(wl, 0x026e);
	b67_radio_ax_mod(wl, 0x01f4, 0x0007, cf[B67_RADIO_20704_CF_1F4_2G]);
	b67_radio_ax_mod(wl, 0x03f4, 0x0007, cf[B67_RADIO_20704_CF_1F4_2G + 1]);
	b67_radio_ax_mod(wl, 0x002d, t->sw ? 0x0003 : 0x000b,
			 cf[B67_RADIO_20704_CF_02D_2G]);
	b67_radio_ax_mod(wl, 0x022d, t->sw ? 0x0003 : 0x000b,
			 cf[B67_RADIO_20704_CF_02D_2G + 1]);
	b67_radio_ax_mod(wl, 0x01c6, t->sw ? 0x0078 : 0x0048,
			 cf[B67_RADIO_20704_CF_1C6_2G] << 3);
	b67_radio_ax_mod(wl, 0x03c6, t->sw ? 0x0078 : 0x0048,
			 cf[B67_RADIO_20704_CF_1C6_2G + 1] << 3);
	b67_radio_ax_mod(wl, 0x0073, t->up & 0x0004, 0x0000);
	b67_radio_ax_mod(wl, 0x0273, t->up & 0x0004, 0x0000);
	for (core = 0; core < B67_PHY_AX_CORES; core++) {
		co = core * B67_PHY_AX_CORE_STRIDE;
		b67_radio_ax_mod(wl, 0x01f1 + co, t->up & 0x0100, 0x0100);
		b67_radio_ax_mod(wl, 0x01f6 + co, t->up & 0x0800, 0x0800);
		b67_radio_ax_rewrite(wl, 0x01f1 + co);
		b67_radio_ax_mod(wl, 0x01f6 + co, t->up & 0x0400, 0x0400);
		b67_radio_ax_mod(wl, 0x01f1 + co, t->up & 0x0001, 0x0001);
		__b67_radio_ax_rewrite_list(wl, co, radio_01f2,
					    ARRAY_SIZE(radio_01f2),
					    !t->sw && !core ? gaps_01f2_i2 :
					    NULL);
		b67_radio_ax_mod(wl, 0x0074 + co, t->up & 0x0100, 0x0100);
		b67_radio_ax_rewrite(wl, 0x0074 + co);
		b67_radio_ax_rewrite(wl, 0x0073 + co);
		b67_radio_ax_rewrite(wl, 0x002e + co);
		b67_radio_set(wl, 0x01c6 + co, 0x0001);
		b67_radio_ax_mod(wl, 0x002d + co, t->up & 0x0010, 0x0010);
		b67_radio_ax_mod(wl, 0x002d + co, t->up & 0x0020, 0x0020);
		b67_radio_ax_rewrite(wl, 0x0018 + co);
		b67_radio_ax_rewrite(wl, 0x0029 + co);
		b67_radio_ax_mod(wl, 0x01c6 + co, t->up & 0x0004, 0x0000);
		b67_radio_ax_mod(wl, 0x0029 + co, t->up & 0x0004, 0x0004);
		b67_radio_ax_mod(wl, 0x01c6 + co, t->up & 0x0002, 0x0002);
		b67_radio_ax_rewrite_list(wl, co, radio_01c6,
					  ARRAY_SIZE(radio_01c6));
		b67_radio_ax_mod(wl, 0x01df + co, t->up & 0x2000, 0x2000);
		b67_radio_ax_mod(wl, B67_RADIO_AX_PLL_088A,
				 core ? 0 : t->up & B67_RADIO_AX_PLL_088A_TUNED,
				 B67_RADIO_AX_PLL_088A_TUNED);
		b67_radio_ax_rewrite(wl, 0x09f6);
		b67_radio_ax_rewrite(wl, 0x088a);
		b67_radio_ax_rewrite(wl, 0x088a);
		b67_radio_ax_rewrite(wl, 0x09f6);
		b67_radio_ax_rewrite(wl, 0x09f5);
	}
	for (core = 0; core < B67_PHY_AX_CORES; core++) {
		co = core * B67_PHY_AX_CORE_STRIDE;
		b67_radio_ax_mod(wl, 0x002f + co, t->up & 0x0300, 0x0200);
		b67_radio_ax_mod(wl, 0x0030 + co, t->up & 0x0008, 0x0000);
		b67_radio_ax_rewrite(wl, 0x002e + co);
		b67_radio_clear(wl, 0x01c6 + co, 0x0001);
		b67_radio_clear(wl, 0x01c6 + co, 0x0078);
	}
}

static void b67_radio_20704_pll_setup(struct b67_wl *wl,
				      const struct b67_phy_ax_tune *t)
{
	u32 scaled = t->e->freq * t->e->pll_mult;
	static const u16 radio_0841[] = {
		0x0841, 0x0841, 0x0841, 0x0841, 0x0841, 0x0841, 0x0841, 0x0846,
	};
	static const u16 radio_0851[] = {
		0x0851, 0x084f, 0x0841, 0x0841, 0x0841, 0x082e,
	};
	static const struct b67_phy_ax_gap gaps_0851_i2[] = { { 5, 21 }, { } };
	static const u16 radio_0858[] = {
		0x0858, 0x0858, 0x0858, 0x0858, 0x0858, 0x085a,
	};
	static const u16 radio_0857[] = { 0x0857, 0x0857, 0x09f6, 0x09f6 };
	static const u16 radio_0841_2[] = {
		0x0841, 0x084f, 0x085c, 0x0841, 0x0841, 0x0841,
	};
	u16 pll_int, pll_frac;

	pll_int = scaled / B67_RADIO_AX_PLL_DIV;
	pll_frac = DIV_ROUND_CLOSEST((scaled % B67_RADIO_AX_PLL_DIV) << 16,
				     B67_RADIO_AX_PLL_DIV);

	b67_radio_ax_rewrite(wl, 0x09fa);
	b67_radio_ax_rewrite(wl, 0x082a);
	b67_radio_ax_mod(wl, 0x09f6, 0x2000, t->e->radio_9f6);
	b67_phy_ax_gap(t, 89, 30, 27, 28);
	b67_radio_set(wl, 0x085c, 0x0001);
	b67_radio_ax_mod(wl, 0x085c, t->up & 0x0002, 0x0002);
	b67_radio_ax_mod(wl, 0x085c, t->up & 0x0004, 0x0004);
	b67_radio_ax_mod(wl, 0x085c, t->up & 0x0008, 0x0008);
	b67_radio_ax_mod(wl, 0x085c, t->up & 0x0010, 0x0010);
	b67_radio_ax_mod(wl, 0x085c, t->up & 0x0020, 0x0020);
	b67_radio_ax_mod(wl, 0x083e, t->up & 0x0800, 0x0800);
	b67_radio_ax_mod(wl, 0x0879, t->up & 0x0003, 0x0003);
	b67_radio_ax_mod(wl, 0x0852, t->up & 0x0008, 0x0000);
	b67_radio_ax_mod(wl, 0x0843, t->up & 0x03e8, 0x01e0);
	b67_radio_ax_mod(wl, 0x0844, t->up & 0x0002, 0x0000);
	b67_radio_ax_mod(wl, 0x0847,
			 b67_phy_ax_sel(t, 0x00de, 0x000b, 0x0010, 0x0008),
			 t->e->radio_847);
	b67_phy_ax_gap(t, 0, 31, 0, 0);
	b67_radio_ax_rewrite(wl, 0x0847);
	b67_radio_ax_mod(wl, 0x0848, 0x0029, t->e->radio_848);
	b67_radio_ax_mod(wl, 0x0854,
			 b67_phy_ax_sel(t, 0x000f, 0x0000, 0x000d, 0x0000),
			 t->e->radio_854);
	b67_radio_ax_mod(wl, 0x084c,
			 b67_phy_ax_sel(t, 0x07fe, 0x0ff4, 0x07fe, 0x0fe4),
			 t->e->radio_84c);
	b67_radio_ax_mod(wl, 0x084d,
			 b67_phy_ax_sel(t, 0x0ffe, 0x0df4, 0x0ffe, 0x0de4),
			 t->e->radio_84d);
	b67_radio_ax_mod(wl, 0x084a, t->up & (t->is_5g ? 0x0017 : 0x0000),
			 0x0006);
	b67_radio_ax_mod(wl, 0x084b, t->up & (t->is_5g ? 0x0015 : 0x0000),
			 0x0010);
	b67_radio_ax_mod(wl, 0x0853, t->up & 0x0004, 0x0000);
	b67_radio_ax_rewrite_list(wl, 0, radio_0841, ARRAY_SIZE(radio_0841));
	b67_radio_ax_mod(wl, 0x0849,
			 b67_phy_ax_sel(t, 0x1fff, 0x001c, 0x07ff, 0x001c),
			 t->e->radio_849);
	__b67_radio_ax_rewrite_list(wl, 0, radio_0851, ARRAY_SIZE(radio_0851),
				    !t->is_5g && !t->sw ? gaps_0851_i2 : NULL);
	b67_radio_ax_mod(wl, B67_RADIO_AX_FREQ,
			 b67_phy_ax_sel(t, 0x1fff, 0x00ff, 0x03fd, 0x00ff) |
			 (t->wide & 0x1fff), t->e->freq);
	b67_radio_ax_rewrite(wl, 0x0842);
	b67_radio_ax_rewrite(wl, 0x0842);
	b67_radio_ax_mod(wl, B67_RADIO_AX_PLL_INT,
			 b67_phy_ax_sel(t, 0x07ff, 0x06bf, 0x01ff, 0x009f),
			 pll_int);
	b67_radio_ax_mod(wl, B67_RADIO_AX_PLL_FRAC, 0xffff, pll_frac);
	b67_radio_ax_rewrite(wl, 0x082e);
	b67_radio_ax_mod(wl, 0x0832, t->up & 0x0180, 0x0100);
	b67_radio_ax_rewrite(wl, 0x0832);
	b67_radio_ax_rewrite(wl, 0x0831);
	b67_radio_ax_rewrite(wl, 0x0830);
	b67_radio_ax_mod(wl, 0x0823,
			 b67_phy_ax_sel(t, 0x000a, 0x000f, 0x0000, 0x000f),
			 t->e->radio_823);
	b67_radio_ax_mod(wl, 0x0824,
			 b67_phy_ax_sel(t, 0x000a, 0x000f, 0x0000, 0x000f),
			 t->e->radio_824);
	b67_radio_ax_mod(wl, 0x0826,
			 b67_phy_ax_sel(t, 0x00c7, 0x00df, 0x0000, 0x001f),
			 t->e->radio_826);
	b67_radio_ax_mod(wl, 0x0826,
			 b67_phy_ax_sel(t, 0x0700, 0x0700, 0x0000, 0x0100),
			 t->e->radio_826);
	b67_radio_ax_mod(wl, 0x0821,
			 b67_phy_ax_sel(t, 0xe800, 0xff00, 0x0000, 0xff00) |
			 (t->wide & 0xff00), t->e->radio_821);
	b67_radio_ax_mod(wl, 0x0821,
			 b67_phy_ax_sel(t, 0x0019, 0x001f, 0x0000, 0x001f) |
			 (t->wide & 0x001f), t->e->radio_821);
	b67_radio_ax_mod(wl, 0x0822,
			 b67_phy_ax_sel(t, 0x2f00, 0x3f00, 0x0f00, 0x1f00) |
			 (t->wide & 0x3f00), t->e->radio_822);
	b67_radio_ax_mod(wl, 0x0822,
			 b67_phy_ax_sel(t, 0x0019, 0x001f, 0x0001, 0x001f) |
			 (t->wide & 0x001f), t->e->radio_822);
	b67_radio_ax_mod(wl, 0x081b, t->up & 0x1700, 0x0000);
	b67_radio_ax_mod(wl, 0x081b, 0x00fe, t->e->radio_81b);
	b67_radio_ax_rewrite(wl, 0x0833);
	b67_radio_ax_rewrite(wl, 0x0833);
	b67_radio_ax_mod(wl, 0x0833, t->up & 0x0008, 0x0000);
	b67_radio_ax_mod(wl, 0x0858, t->up & 0x0100, 0x0000);
	b67_radio_ax_rewrite_list(wl, 0, radio_0858, ARRAY_SIZE(radio_0858));
	b67_radio_ax_mod(wl, 0x085a,
			 b67_phy_ax_sel(t, 0x0c40, 0x0c40, 0x0000, 0x0c40),
			 t->e->radio_85a);
	b67_radio_ax_rewrite(wl, 0x0859);
	b67_radio_ax_mod(wl, 0x0855, t->up & 0x1000, 0x1000);
	b67_radio_ax_mod(wl, 0x0855, t->up & 0x0fff, 0x0fff);
	b67_radio_ax_mod(wl, 0x0856, t->up & 0x1000, 0x1000);
	b67_radio_ax_mod(wl, 0x0856, t->up & 0x007f, 0x007f);
	b67_radio_ax_rewrite_list(wl, 0, radio_0857, ARRAY_SIZE(radio_0857));
	b67_radio_set(wl, 0x09f9, 0x8000);
	b67_radio_ax_rewrite_list(wl, 0, radio_0841_2,
				  ARRAY_SIZE(radio_0841_2));
	b67_radio_ax_mod(wl, 0x0841, t->sw ? 0x0080 : 0x0000, 0x0000);
	b67_radio_set(wl, 0x0841, 0x0080);
	b67_radio_clear(wl, 0x082a, 0x0001);
	b67_radio_ax_mod(wl, 0x082a, t->sw ? 0x0001 : 0x0000, 0x0001);
	b67_phy_set(wl, 0x0070, 0x1000);
	b67_phy_clear(wl, 0x0070, 0x1000);
}

void b67_radio_20704_channel_setup(struct b67_wl *wl,
				   const struct b67_phy_ax_tune *t)
{
	if (t->is_5g)
		b67_radio_20704_channel_setup_5g(wl, t);
	else
		b67_radio_20704_channel_setup_2g(wl, t);
	b67_radio_20704_pll_setup(wl, t);
}

/* Unknown: the radio's per core block from 0x09f to 0x0c2 */
void b67_radio_20704_00a2_cal(struct b67_wl *wl,
			      const struct b67_phy_ax_tune *t,
			      unsigned int core)
{
	u16 co = core * B67_PHY_AX_CORE_STRIDE;
	unsigned int i, n;

	b67_radio_ax_rewrite(wl, 0x009f + co);
	b67_radio_set(wl, 0x00c2 + co, 0x0080);
	b67_radio_ax_rewrite(wl, 0x009f + co);
	b67_radio_set(wl, 0x00c2 + co, 0x0040);
	b67_radio_ax_rewrite(wl, 0x009f + co);
	b67_radio_set(wl, 0x00c2 + co, 0x0020);
	b67_radio_ax_rewrite(wl, 0x009f + co);
	b67_radio_set(wl, 0x00c2 + co, 0x0010);
	b67_radio_set(wl, 0x009f + co, 0x0010);
	b67_radio_set(wl, 0x00c2 + co, 0x0100);
	b67_radio_ax_rewrite(wl, 0x00a2 + co);
	b67_radio_set(wl, 0x00c2 + co, 0x0008);
	b67_radio_ax_rewrite(wl, 0x00a2 + co);
	b67_radio_set(wl, 0x00c2 + co, 0x0004);
	b67_radio_ax_rewrite(wl, 0x00a2 + co);
	b67_radio_set(wl, 0x00a2 + co, 0x0060);
	b67_radio_set(wl, 0x00c2 + co, 0x0002);
	b67_radio_set(wl, 0x00a2 + co, 0x0002);
	b67_radio_set(wl, 0x009f + co, 0x0400);
	b67_radio_ax_rewrite(wl, 0x0043 + co);
	b67_radio_set(wl, 0x004c + co, 0x0400);
	b67_radio_clear(wl, 0x0043 + co, 0x0040);
	b67_radio_set(wl, 0x004c + co, 0x0800);
	b67_radio_clear(wl, 0x0043 + co, 0x0020);
	b67_radio_set(wl, 0x004c + co, 0x1000);
	b67_radio_ax_rewrite(wl, 0x0043 + co);
	b67_radio_set(wl, 0x004c + co, 0x2000);
	b67_radio_ax_rewrite(wl, 0x0043 + co);
	b67_radio_set(wl, 0x004d + co, 0x0001);
	b67_radio_ax_rewrite(wl, 0x0043 + co);
	b67_radio_set(wl, 0x004d + co, 0x0002);
	b67_radio_clear(wl, 0x0043 + co, 0x0002);
	b67_radio_set(wl, 0x004d + co, 0x0004);
	b67_radio_ax_rewrite(wl, 0x00a3 + co);
	b67_radio_ax_mod(wl, 0x00a3 + co, t->sw ? 0x0100 : 0, 0);
	b67_radio_ax_rewrite(wl, 0x00a2 + co);
	b67_radio_ax_rewrite(wl, 0x00a2 + co);
	b67_radio_ax_mod(wl, 0x00a2 + co, t->sw ? 0x0200 : 0, 0);
	b67_radio_ax_mod(wl, 0x00a2 + co, t->sw ? 0x0080 : 0, 0);
	fsleep(t->is_5g || core ? 104 : 111);
	b67_radio_set(wl, 0x00a2 + co, 0x0200);
	b67_radio_set(wl, 0x00a2 + co, 0x0080);
	fsleep(t->is_5g || core ? 104 : 105);
	b67_radio_set(wl, 0x00a5 + co, 0x0180);
	b67_radio_set(wl, 0x00a5 + co, 0x0018);
	b67_radio_set(wl, 0x00a2 + co, 0x0008);
	b67_radio_set(wl, 0x00a2 + co, 0x0004);
	n = core && !t->is_5g ? 6 : 4;
	for (i = 0; i < n; i++)
		b67_radio_read(wl, 0x00c0 + co);
	b67_radio_ax_rewrite(wl, 0x00a3 + co);
	b67_radio_set(wl, 0x00a3 + co, 0x0100);
	b67_radio_clear(wl, 0x00a2 + co, 0x0002);
	b67_radio_clear(wl, 0x00a2 + co, 0x0008);
	b67_radio_clear(wl, 0x00a2 + co, 0x0004);
}

void b67_radio_20704_0002_setup(struct b67_wl *wl,
				const struct b67_phy_ax_tune *t,
				unsigned int core, u16 up)
{
	u16 co = core * B67_PHY_AX_CORE_STRIDE;

	b67_radio_read(wl, 0x0088 + co);
	b67_radio_read(wl, 0x0002 + co);
	b67_radio_clear(wl, 0x0002 + co, 0x0001);
	b67_radio_ax_mod(wl, 0x0094 + co, up & 0x0018, 0x0010);
	b67_radio_ax_mod(wl, 0x0094 + co,
			 up & ((t->is_5g ? 0x2c00 : 0x3400) |
			       (t->wide & 0x3c00)),
			 b67_phy_ax_bw(t, t->is_5g ? 0x3000 : 0x2800, 0x1800,
				       0x1000));
	b67_radio_ax_mod(wl, 0x0093 + co, up & 0x0018, 0x0010);
	b67_radio_ax_mod(wl, 0x0093 + co, up & 0x7c00,
			 b67_phy_ax_bw(t, 0x6000, 0x3000, 0x2000));
	b67_radio_write(wl, 0x0088 + co, 0x0078);
	b67_radio_write(wl, 0x0002 + co, 0x0001);
}

/*
 * Unknown: the radio's transmit set-up. But for one step, only the first one
 * after a reset (up) changes anything.
 */
void __b67_radio_20704_txset(struct b67_wl *wl,
			     const struct b67_phy_ax_tune *t, u16 co,
			     u16 up, const struct b67_phy_ax_gap *gaps)
{
	static const struct {
		u16 reg;
		u16 mask;
		u16 val;
	} steps[] = {
		{ 0x0063, 0x0001, 0x0001 }, { 0x005a, 0x0090, 0x0010 },
		{ 0x005a, 0x0004, 0x0004 }, { 0x005a, 0x0000, 0x0000 },
		{ 0x0060, 0x0000, 0x0000 }, { 0x005a, 0x0000, 0x0000 },
		{ 0x0060, 0x0002, 0x0000 }, { 0x0060, 0x0001, 0x0001 },
		{ 0x0052, 0x0002, 0x0002 }, { 0x0051, 0x0020, 0x0020 },
		{ 0x0052, 0x0001, 0x0001 }, { 0x0051, 0x0001, 0x0001 },
		{ 0x0050, 0x0002, 0x0002 }, { 0x004e, 0x0001, 0x0001 },
		{ 0x0050, 0x0000, 0x0000 }, { 0x004e, 0x0300, 0x0300 },
		{ 0x0050, 0x0000, 0x0000 }, { 0x004f, 0xffff, 0x0000 },
		{ 0x0050, 0x0008, 0x0008 }, { 0x004e, 0x0004, 0x0004 },
		{ 0x005a, 0x0000, 0x0000 }, { 0x005b, 0x0002, 0x0002 },
		{ 0x005d, 0x0007, 0x0007 }, { 0x0061, 0x0000, 0x0000 },
		{ 0x0063, 0x0002, 0x0002 }, { 0x0061, 0x0004, 0x0004 },
		{ 0x0061, 0x0000, 0x0000 }, { 0x0061, 0x0000, 0x0000 },
		{ 0x0062, 0x0d00, 0x0500 }, { 0x0062, 0x0000, 0x0000 },
		{ 0x0044, 0x0000, 0x0000 },
	};
	unsigned int i;
	u16 mask;

	for (i = 0; i < ARRAY_SIZE(steps); i++) {
		gaps = b67_phy_ax_gap_at(gaps, i);
		mask = steps[i].mask;
		if (i == 1 && !t->is_5g)
			mask |= 0x0020;
		if (mask == 0xffff)
			b67_radio_write(wl, steps[i].reg + co, steps[i].val);
		else
			b67_radio_ax_mod(wl, steps[i].reg + co,
					 i == 15 ? mask : up & mask,
					 steps[i].val);
	}
}

void b67_radio_20704_txset(struct b67_wl *wl,
			   const struct b67_phy_ax_tune *t, u16 co)
{
	__b67_radio_20704_txset(wl, t, co, 0, NULL);
}

/* Before the TX RF sequences of the core at @co */
void b67_radio_20704_txseq_begin(struct b67_wl *wl, u16 co)
{
	b67_radio_set(wl, 0x01f5 + co, 0x0800);
	b67_radio_set(wl, 0x0088 + co, 0x0100);
}

/* After them, with the pause @us before the last write */
void b67_radio_20704_txseq_end(struct b67_wl *wl, u16 co,
			       unsigned int us)
{
	b67_radio_ax_rewrite(wl, 0x01f5 + co);
	b67_radio_set(wl, 0x0088 + co, 0x0400);
	b67_radio_set(wl, 0x01f5 + co, 0x2000);
	b67_phy_ax_pause(us);
	b67_radio_set(wl, 0x0088 + co, 0x0002);
}
