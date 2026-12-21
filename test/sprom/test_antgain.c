// SPDX-License-Identifier: GPL-2.0
#include "kernel_shim.h"
#include "ssbn_sprom.h"
#include <ssb-next/ssbn_regs.h>
#include <stdio.h>

#include "extract_r11_gen.c"

/*
 * SROM words 81 to 83 of real rev 11 boards, and the gains wl gives for
 * them: the 5 GHz one is wl curpower's on the DSL-3580L, whose words are the
 * D6220's, and the NVRAM's on the others
 */
static const struct {
	const char *board;
	u16 words[3];
	s8 qdb[2];
} boards[] = {
	{ "d6220, dsl3580l", { 0x4747, 0x4785, 0x8585 }, { 29, 22 } },
	{ "tg789vac-v2",     { 0x0000, 0x0044, 0x4443 }, { 0, 17 } },
};

int main(void)
{
	int i, fail = 0;

	for (i = 0; i < ARRAY_SIZE(boards); i++) {
		struct bcmn_bus bus = { .sprom.revision = 11 };
		const s8 *got = bus.sprom.antenna_gain_qdb;
		const s8 *want = boards[i].qdb;
		u16 image[234] = { 0 };

		memcpy(&image[81], boards[i].words, sizeof(boards[i].words));
		bcmn_sprom_extract_r11(&bus, image);
		if (!memcmp(got, want, sizeof(boards[i].qdb)))
			continue;
		printf("FAIL %s: %d and %d qdB, want %d and %d\n",
		       boards[i].board, got[0], got[1], want[0], want[1]);
		fail = 1;
	}
	return fail;
}
