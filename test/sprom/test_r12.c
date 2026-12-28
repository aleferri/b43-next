// SPDX-License-Identifier: GPL-2.0
#include "kernel_shim.h"
#include "ssbn_sprom.h"
#include <ssb-next/ssbn_regs.h>
#include <assert.h>

#include "extract_r11_gen.c"

int main(void)
{
	/* Word indices from bcmsrom_fmt.h, independent of driver offsets.
	 * Feed the extractor directly, bypassing the transport and CRC.
	 */
	u16 image[512] = {
		[64] = 0x8888, [65] = 0x1234,
		[72] = 0x0211, [73] = 0x2233, [74] = 0x4455,
		[75] = 0x5553, [81] = 0x0142, [82] = 0x8304, [83] = 0x45c6,
		[95] = 0x123, [100] = 0x8123, [101] = 0x456, [104] = 0x789,
		[107] = 5, [483] = 0x9a13, [484] = 0x9b14, [485] = 0x9c15,
		[511] = 12,
	};
	struct bcmn_bus bus = { .sprom.revision = 12 };
	struct ssbn_sprom *s = &bus.sprom;
	int i, j;

	for (i = 0; i < 3; i++) {
		u16 *path = image + 256 + 72 * i;

		path[0] = 0x5030 + i * 0x101;
		path[5] = 0x8a01 + i * 0x101;
		path[6] = 0x4140 + i * 0x101;
		path[7] = 0x4342 + i * 0x101;
		for (j = 1; j < 5; j++)
			path[j] = 0x1000 * (i + 1) + j;
		for (j = 8; j < 72; j++)
			path[j] = 0x1000 * (i + 1) + j;
	}

	bcmn_sprom_extract_r11(&bus, image);
	assert(!memcmp(s->il0mac, "\x02\x11\x22\x33\x44\x55", 6));
	assert(s->board_rev == 0x1234 && !memcmp(s->alpha2, "US", 2));
	assert(s->subband5gver == 5);
	assert(s->tssifloor2g == 0x123 && s->pdoffset2g40mvalid == 1);
	assert(s->pdoffset40ma[0] == 0x456 && s->pdoffset80ma[0] == 0x789);
	assert(s->antenna_gain_qdb[0] == 4 && s->antenna_gain_qdb[1] == 16);
	for (i = 0; i < 3; i++) {
		struct ssbn_sprom_core_pwr_info *p = &s->core_pwr_info[i];
		int tag = 0x1000 * (i + 1);

		assert(p->maxp2ga == 0x30 + i);
		assert(p->maxp5ga[4] == 0x50 + i);
		for (j = 0; j < 4; j++)
			assert(p->maxp5ga[j] == 0x40 + i + j);
		for (j = 0; j < 4; j++) {
			assert(p->pa2ga[j] == tag + 1 + j);
			assert(p->pa2g40a[j] == tag + 28 + j);
		}
		for (j = 0; j < 20; j++) {
			assert(p->pa5ga[j] == tag + 8 + j);
			assert(p->pa5g40a[j] == tag + 32 + j);
			assert(p->pa5g80a[j] == tag + 52 + j);
		}
		assert(s->rxgains_2g.elnagain[i] == 1 + i);
		assert(s->rxgains_5gl.elnagain[i] == 2 + i);
		assert(s->rxgains_5gl.trelnabyp[i] == 1);
		assert(s->rxgains_5gm.elnagain[i] == 3 + i);
		assert(s->rxgains_5gm.triso[i] == 2);
		assert(s->rxgains_5gh.elnagain[i] == 2 + i);
		assert(s->rxgains_5gh.trelnabyp[i] == 1);
	}
	/* Rev 12 has three chains */
	assert(!s->core_pwr_info[3].maxp2ga && !s->core_pwr_info[3].pa5ga[0]);
	assert(!s->rxgains_2g.elnagain[3] && !s->rxgains_5gm.elnagain[3]);
	return 0;
}
