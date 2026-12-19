// SPDX-License-Identifier: GPL-2.0
/*
 * The user side of the harness: logs every access of the 802.11 core's
 * window as efw-monitor-dbg's lines, which trace.py decodes as it decodes the
 * capture, and answers each read from the oracle: the values the capture
 * read at the same PHY or radio register, object word or MMIO offset, in
 * their order. A read the oracle has no more values for returns the last
 * value written there, or 0.
 *
 *   b67-phy-ac ORACLE init|switch|cal CHANSPEC PREV > out.txt
 *
 * PREV is the chanspec programmed before, 0 for none; a calibration is of
 * CHANSPEC, programmed.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "harness.h"

#define NKEYS 65536

struct slot {
	char key[24];
	unsigned int *vals;
	unsigned int n, cap, pos;
	int written;
	unsigned int last;
};

static struct slot slots[NKEYS];
static unsigned long seq;
static unsigned int phy_addr, radio_addr, obj_ctl;

static unsigned int hash(const char *s)
{
	unsigned int h = 2166136261u;

	while (*s)
		h = (h ^ (unsigned char)*s++) * 16777619u;
	return h;
}

static struct slot *slot(const char *key)
{
	unsigned int i = hash(key) % NKEYS;

	while (slots[i].key[0] && strcmp(slots[i].key, key))
		i = (i + 1) % NKEYS;
	if (!slots[i].key[0])
		snprintf(slots[i].key, sizeof(slots[i].key), "%s", key);
	return &slots[i];
}

static void load(const char *path)
{
	char key[24];
	unsigned int v;
	FILE *f = fopen(path, "r");

	if (!f) {
		perror(path);
		exit(2);
	}
	while (fscanf(f, "%23s %x", key, &v) == 2) {
		struct slot *s = slot(key);

		if (s->n == s->cap) {
			s->cap = s->cap ? s->cap * 2 : 8;
			s->vals = realloc(s->vals, s->cap * sizeof(*s->vals));
		}
		s->vals[s->n++] = v;
	}
	fclose(f);
}

/* The key of the access at offset, as trace.py's oracle names it */
static int key_of(char *key, size_t len, unsigned short off, unsigned int w)
{
	if (off == 0x3fe)
		return snprintf(key, len, "P:%04x", phy_addr);
	if (off == 0x3da)
		return snprintf(key, len, "R:%04x", radio_addr);
	if (off == 0x164 || off == 0x166)
		return snprintf(key, len, "O:%u:%04x:%u", (obj_ctl >> 16) & 0xff,
				(obj_ctl & 0xffff) * 4 + (off == 0x166 ? 2 : 0),
				w);
	return snprintf(key, len, "M:%03x:%u", off, w);
}

static void obj_step(unsigned short off, unsigned int w, unsigned int bit)
{
	if ((obj_ctl & bit) && (w == 4 || off == 0x166))
		obj_ctl = (obj_ctl & ~0xffffu) | ((obj_ctl + 1) & 0xffff);
}

static void log_access(char rw, unsigned short off, unsigned int w,
		       unsigned int v)
{
	printf("%08lx 00000000 T d11+%03x  %c%u %08x\n", seq++, off, rw, w, v);
}

unsigned int h_read(unsigned short off, unsigned int w)
{
	char key[24];
	struct slot *s;
	unsigned int v;

	key_of(key, sizeof(key), off, w);
	s = slot(key);
	if (s->pos < s->n)
		v = s->vals[s->pos++];
	else if (s->written)
		v = s->last;
	else if (s->n)
		v = s->vals[s->n - 1];
	else
		v = 0;
	log_access('R', off, w, v);
	if (off == 0x164 || off == 0x166)
		obj_step(off, w, 0x02000000);
	return v;
}

void h_write(unsigned short off, unsigned int w, unsigned int v)
{
	char key[24];
	struct slot *s;

	log_access('W', off, w, v);
	switch (off) {
	case 0x3fc:
		phy_addr = w == 4 ? v & 0xffff : v;
		if (w == 4) {
			s = slot((snprintf(key, sizeof(key), "P:%04x",
					   phy_addr), key));
			s->written = 1;
			s->last = v >> 16;
		}
		return;
	case 0x3d8:
		radio_addr = v;
		return;
	case 0x160:
		obj_ctl = v;
		return;
	}
	key_of(key, sizeof(key), off, w);
	s = slot(key);
	s->written = 1;
	s->last = v;
	if (off == 0x164 || off == 0x166)
		obj_step(off, w, 0x01000000);
}

void h_vlog(const char *fmt, void *ap)
{
	vfprintf(stderr, fmt, *(va_list *)ap);
}

void *h_zalloc(unsigned long size)
{
	return calloc(1, size);
}

/*
 * The clock of read_poll_timeout() (fw.c): a microsecond each read, so that
 * a poll the oracle never ends times out
 */
long long ktime_get(void)
{
	static long long ns;

	return ns += 1000;
}

int __SCT__might_resched(void)
{
	return 0;
}

/* rev 65's firmware files, from B67_FW_DIR, in enum b67_fw_file's order */
static int macup(void)
{
	static const char *const names[] = {
		"ucode65.fw", "ucodex65.fw", "ac33initvals65.fw",
		"ac33initvalsx65.fw", "ac33bsinitvals65.fw",
	};
	void *fw[5];
	unsigned long len[5];
	const char *dir = getenv("B67_FW_DIR");
	unsigned int i;

	for (i = 0; i < 5; i++) {
		char path[512];
		FILE *f;

		snprintf(path, sizeof(path), "%s/%s", dir ? dir : ".", names[i]);
		f = fopen(path, "rb");
		if (!f) {
			perror(path);
			exit(2);
		}
		fseek(f, 0, SEEK_END);
		len[i] = ftell(f);
		rewind(f);
		fw[i] = malloc(len[i]);
		if (fread(fw[i], 1, len[i], f) != len[i])
			exit(2);
		fclose(f);
	}
	return h_macup(fw, len);
}

int main(int argc, char **argv)
{
	unsigned int cs, prev;
	int err;

	if (argc != 5 || sscanf(argv[3], "%x", &cs) != 1 ||
	    sscanf(argv[4], "%x", &prev) != 1) {
		fprintf(stderr,
			"usage: %s ORACLE init|init-radar|switch|cal|temp|macup|macen|guard CHANSPEC PREV\n",
			argv[0]);
		return 2;
	}
	load(argv[1]);
	h_setup();
	/* B67_NVRAM=FILE:DOMAIN, a board's brcmfmac NVRAM file for its radio in DOMAIN */
	if (getenv("B67_NVRAM")) {
		static char text[65536];
		char path[512];
		int domain, err;
		size_t n;
		FILE *f;

		if (sscanf(getenv("B67_NVRAM"), "%511[^:]:%d", path, &domain) != 2 ||
		    !(f = fopen(path, "r"))) {
			fprintf(stderr, "bad B67_NVRAM\n");
			return 2;
		}
		n = fread(text, 1, sizeof(text) - 1, f);
		fclose(f);
		err = h_sprom_nvram(text, n, domain);
		if (err) {
			fprintf(stderr, "B67_NVRAM: error %d\n", err);
			return 2;
		}
	}
	if (!strcmp(argv[2], "init"))
		err = h_init(cs, prev, 0);
	else if (!strcmp(argv[2], "init-radar"))
		err = h_init(cs, prev, 1);
	else if (!strcmp(argv[2], "guard"))
		err = h_guard();
	else if (!strcmp(argv[2], "macen"))
		err = h_macen();
	else if (!strcmp(argv[2], "macup"))
		err = macup();
	else if (!strcmp(argv[2], "temp"))
		err = h_temp(cs);
	else if (!strcmp(argv[2], "cal"))
		err = h_cal(cs, prev);
	else
		err = h_switch(cs, prev);
	if (err)
		fprintf(stderr, "%s: %d\n", argv[2], err);
	return err ? 1 : 0;
}

/* strtoll for the kernel side's kstrto*() (kshim.c) */
long long h_strtoll(const char *s, char **end, int base)
{
	return strtoll(s, end, base);
}
