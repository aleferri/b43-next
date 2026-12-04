// SPDX-License-Identifier: GPL-2.0
/*
 * User side of the LCN-PHY harness and of ../phy_lcn40's, ../phy_n/trace.cpp
 * on their table port. It turns the driver's MMIO, agent and ChipCommon
 * accesses into the ops mmio2ops.py prints, serves every read from the
 * capture's own reads, and compares the flow's ops with the capture's, op by
 * op.
 *
 *   lcn-trace FLOW OPS FIRST LAST [-v]
 *   lcn-trace FLOW OPS FIRST LAST -o TRACE
 *
 * OPS is mmio2ops.py output, FIRST and LAST the #numbers of the window.
 * LCN_PRIME=FLOW:FIRST:LAST runs that flow on its own window first and
 * discards its ops, so that the flow starts from the driver's state after it.
 * With -o the flow's ops go to TRACE, for ../unit/cmp_skip.py --bus, and
 * the reads it took from the window are summed up on stderr.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <regex.h>
#include <string>
#include <unordered_map>
#include <vector>
#include "lcn_trace.h"

#define PHY_CTL		0x3fc
#define PHY_DATA	0x3fe
#define RADIO_CTL	0x3d8
#define RADIO_DATA	0x3da

#define MAX_OPS		65536
#define LINE		256
#define MAX_KEYS	16384

struct op {
	char text[LINE];
};

static struct op ref[MAX_OPS], out[MAX_OPS];
static int nref, nout, nlog;

/* One queue of read values per register, in the capture's order. */
struct queue {
	std::vector<unsigned int> vals;
	size_t pos = 0;
};
/* Per register, and per table cell: thousands */
static std::unordered_map<std::string, queue> queues;
static int exhausted;

/* Last value written per register, for a read the capture does not have. */
static std::unordered_map<std::string, unsigned int> cells;

static unsigned int phy_addr, radio_addr;

/*
 * The PHY table port: 0x455 = table id << 10 | offset, 0x457 the high half
 * of a 32-bit cell, 0x456 the low half (or a 16-bit cell), and the offset
 * advances on every 0x456 access. Table reads are served per cell, keyed by
 * (id, offset, half), from wl's reads of that cell, not per data register:
 * a per-register queue hands b43 wl's table reads in wl's order, whatever
 * cell b43 reads.
 */
struct tbl_port {
	unsigned int id, off;
};
static struct tbl_port b43_tbl;

/* The key of a table data access at PHY address a; 0 if a is not one */
static int tbl_key(struct tbl_port *t, unsigned int a, char *key, size_t n)
{
	if (a != 0x456 && a != 0x457)
		return 0;
	snprintf(key, n, "TBL %02x %03x %c", t->id, t->off, a == 0x457 ? 'H' : 'L');
	return 1;
}

static void tbl_after(struct tbl_port *t, unsigned int a, unsigned int v,
		      int write)
{
	if (a == 0x455 && write) {
		t->id = v >> 10;
		t->off = v & 0x3ff;
	} else if (a == 0x456) {
		t->off++;
	}
}

static char phy_last;

static void push(const char *key, unsigned int v)
{
	auto [entry, inserted] = queues.try_emplace(key);

	if (inserted && queues.size() > MAX_KEYS) {
		fprintf(stderr, "too many read queues\n");
		exit(2);
	}
	entry->second.vals.push_back(v);
}

static void store(const char *key, unsigned int val)
{
	if (cells.insert_or_assign(key, val).second &&
	    cells.size() > MAX_KEYS) {
		fprintf(stderr, "too many cells\n");
		exit(2);
	}
}

static unsigned int serve(const char *key)
{
	auto entry = queues.find(key);

	if (entry != queues.end()) {
		auto &q = entry->second;
		if (q.pos < q.vals.size())
			return q.vals[q.pos++];
	}
	exhausted++;
	if (getenv("LCN_DEBUG"))
		fprintf(stderr, "read past the window: %s (op %d)\n", key, nout + 1);

	auto cell = cells.find(key);
	return cell == cells.end() ? 0 : cell->second;
}

static void emit(const char *fmt, const char *cls, unsigned int a,
		 unsigned int v)
{
	if (nout < MAX_OPS)
		snprintf(out[nout++].text, LINE, fmt, cls, a, v);
}

/*
 * A data access with no select of its own, but a write after a read (the
 * maskset's), is printed as mmio2ops prints wl's wide accesses.
 */
static void phy_data(const char *cls, int wide, unsigned int v)
{
	if (nout >= MAX_OPS)
		return;
	if (wide)
		snprintf(out[nout++].text, LINE, "%sW val=0x%04x", cls, v);
	else
		snprintf(out[nout++].text, LINE, "%s addr=0x%04x val=0x%04x",
			 cls, phy_addr, v);
}

unsigned short lcn_mmio_read16(unsigned short offset)
{
	char key[24];
	unsigned int v;

	switch (offset) {
	case PHY_DATA:
		if (!tbl_key(&b43_tbl, phy_addr, key, sizeof(key)))
			snprintf(key, sizeof(key), "PHY %04x", phy_addr);
		v = serve(key);
		tbl_after(&b43_tbl, phy_addr, v, 0);
		phy_data("PHY.RD", phy_last != 0, v);
		phy_last = 'R';
		return v;
	case RADIO_DATA:
		snprintf(key, sizeof(key), "RAD %04x", radio_addr);
		v = serve(key);
		emit("%s addr=0x%04x val=0x%04x", "RAD.RD", radio_addr, v);
		return v;
	default:
		snprintf(key, sizeof(key), "REG %04x", offset);
		v = serve(key);
		emit("%s off=0x%04x val=0x%04x", "REG.RD", offset, v);
		return v;
	}
}

static void phy_write(unsigned short value)
{
	char key[24];

	phy_data("PHY.WR", phy_last == 'W', value);
	phy_last = 'W';
	if (!tbl_key(&b43_tbl, phy_addr, key, sizeof(key)))
		snprintf(key, sizeof(key), "PHY %04x", phy_addr);
	store(key, value);
	tbl_after(&b43_tbl, phy_addr, value, 1);
}

void lcn_mmio_write16(unsigned short offset, unsigned short value)
{
	char key[24];

	switch (offset) {
	case PHY_CTL:
		phy_addr = value;
		phy_last = 0;
		return;
	case PHY_DATA:
		phy_write(value);
		return;
	case RADIO_CTL:
		radio_addr = value;
		return;
	case RADIO_DATA:
		emit("%s addr=0x%04x val=0x%04x", "RAD.WR", radio_addr, value);
		/* The read address of a radio register is its write one | 0x200. */
		snprintf(key, sizeof(key), "RAD %04x", radio_addr | 0x200);
		store(key, value);
		return;
	default:
		emit("%s off=0x%04x val=0x%04x", "REG.WR", offset, value);
		snprintf(key, sizeof(key), "REG %04x", offset);
		store(key, value);
	}
}

unsigned int lcn_mmio_read32(unsigned short offset)
{
	char key[24];
	unsigned int v;

	snprintf(key, sizeof(key), "REG %04x", offset);
	v = serve(key);
	emit("%s off=0x%04x val=0x%08x", "REG.RD", offset, v);
	return v;
}

void lcn_mmio_write32(unsigned short offset, unsigned int value)
{
	char key[24];

	/* The LCN40-PHY's write: the address and the data in one access */
	if (offset == PHY_CTL) {
		phy_addr = value & 0xffff;
		phy_last = 0;
		phy_write(value >> 16);
		return;
	}
	if (offset == 0x120 && nout < MAX_OPS)
		snprintf(out[nout++].text, LINE, "MAC.MCTRL val=0x%08x", value);
	else if (offset != 0x120)
		emit("%s off=0x%04x val=0x%08x", "REG.WR", offset, value);
	snprintf(key, sizeof(key), "REG %04x", offset);
	store(key, value);
}

unsigned int lcn_wrap_read32(unsigned short offset)
{
	char key[24];
	unsigned int v;

	snprintf(key, sizeof(key), "WRAP %04x", offset);
	v = serve(key);
	emit("%s off=0x%04x val=0x%08x", "WRAP.RD", offset, v);
	return v;
}

void lcn_wrap_write32(unsigned short offset, unsigned int value)
{
	char key[24];

	emit("%s off=0x%04x val=0x%08x", "WRAP.WR", offset, value);
	snprintf(key, sizeof(key), "WRAP %04x", offset);
	store(key, value);
}

unsigned int lcn_cc_read32(unsigned short offset)
{
	char key[24];
	unsigned int v;

	snprintf(key, sizeof(key), "CC %04x", offset);
	v = serve(key);
	emit("%s off=0x%04x val=0x%08x", "CC.RD", offset, v);
	return v;
}

void lcn_cc_write32(unsigned short offset, unsigned int value)
{
	char key[24];

	emit("%s off=0x%04x val=0x%08x", "CC.WR", offset, value);
	snprintf(key, sizeof(key), "CC %04x", offset);
	store(key, value);
}

unsigned short lcn_shm_read16(unsigned short offset)
{
	char key[24];

	snprintf(key, sizeof(key), "OBJ %04x", offset);
	return serve(key);
}

void lcn_log(const char *what)
{
	nlog++;
	fprintf(stderr, "b43: %s%s", what,
		what[strlen(what) - 1] == '\n' ? "" : "\n");
}

static const char *nvram_path;

long lcn_env(const char *name, long dflt)
{
	const char *v = getenv(name);

	return v ? strtol(v, NULL, 0) : dflt;
}

/* Calls into b43's core, by name, for the summary of a trace run. */
static struct {
	const char *fn;
	int n;
} core_calls[32];
static int ncore;

void lcn_core(const char *fn)
{
	int i;

	for (i = 0; i < ncore; i++)
		if (core_calls[i].fn == fn)
			break;
	if (i == ncore && ncore < 32)
		core_calls[ncore++].fn = fn;
	if (i < 32)
		core_calls[i].n++;
}

long lcn_nvram_at(const char *name, int i, long dflt)
{
	char line[256];
	size_t n = strlen(name);
	long v = dflt;
	FILE *f = nvram_path ? fopen(nvram_path, "r") : NULL;

	while (f && fgets(line, sizeof(line), f)) {
		char *p = strrchr(line, '/');

		/* router-data's "pci/1/1/name" and the CFE's "0:name" */
		if (!p)
			p = strchr(line, ':');
		p = p ? p + 1 : line;
		if (!strncmp(p, name, n) && p[n] == '=') {
			for (p += n + 1; p && i; i--)
				p = strchr(p, ',') ? strchr(p, ',') + 1 : NULL;
			if (p)
				v = strtol(p, NULL, 0);
			break;
		}
	}
	if (f)
		fclose(f);
	return v;
}

long lcn_nvram(const char *name, long dflt)
{
	return lcn_nvram_at(name, 0, dflt);
}

void lcn_nvram_str(const char *name, char *buf, unsigned long n)
{
	char line[256];
	size_t len = strlen(name);
	FILE *f = nvram_path ? fopen(nvram_path, "r") : NULL;

	memset(buf, 0, n);
	while (f && fgets(line, sizeof(line), f)) {
		char *p = strrchr(line, '/');

		if (!p)
			p = strchr(line, ':');
		p = p ? p + 1 : line;
		if (!strncmp(p, name, len) && p[len] == '=') {
			p += len + 1;
			p[strcspn(p, "\r\n")] = 0;
			strncpy(buf, p, n);
			break;
		}
	}
	if (f)
		fclose(f);
}

/*
 * Ops whose value b43 sets by design otherwise than wl: compared by class
 * and address only. None yet for the LCN-PHY; see README.md.
 */
static const char *const value_free[] = {
	NULL,
};

static int same(const char *a, const char *b)
{
	size_t i;

	if (!strcmp(a, b))
		return 1;
	for (i = 0; value_free[i]; i++) {
		size_t n = strlen(value_free[i]);

		if (!strncmp(a, value_free[i], n) && !strncmp(b, value_free[i], n))
			return 2;
	}
	return 0;
}

/* The window of the capture, without timestamps, numbers and reg names. */
static int load(const char *path, long first, long last)
{
	struct tbl_port wl_tbl = { 0, 0 };
	regex_t re;
	regmatch_t m[4];
	char line[512], key[24];
	FILE *f = fopen(path, "r");

	if (!f) {
		perror(path);
		return -1;
	}
	regcomp(&re, "#([0-9]+) +cpu[0-9]+ +([A-Z0-9.]+) +(.*)$", REG_EXTENDED);
	while (fgets(line, sizeof(line), f)) {
		char cls[24], args[200], *r;
		unsigned int a, v;
		long n;

		r = strchr(line, '#');
		if (!r)
			continue;
		n = strtol(r + 1, NULL, 10);
		if ((n < first || n > last) && !strchr(r + 1, '#'))
			continue;
		line[strcspn(line, "\n")] = 0;
		if (regexec(&re, line, 4, m, 0))
			continue;
		n = strtol(line + m[1].rm_so, NULL, 10);
		if (n < first || n > last)
			continue;
		snprintf(cls, sizeof(cls), "%.*s", (int)(m[2].rm_eo - m[2].rm_so),
			 line + m[2].rm_so);
		if (!strcmp(cls, "MARK"))
			continue;
		snprintf(args, sizeof(args), "%s", line + m[3].rm_so);
		r = strstr(args, " reg=");
		if (r)
			*r = 0;
		if (nref < MAX_OPS)
			snprintf(ref[nref++].text, LINE, "%s %s", cls, args);

		if (!strncmp(cls, "PHY.", 4) &&
		    sscanf(args, "addr=0x%x val=0x%x", &a, &v) == 2) {
			int rd = !strcmp(cls, "PHY.RD");

			if (rd && tbl_key(&wl_tbl, a, key, sizeof(key))) {
				push(key, v);
				tbl_after(&wl_tbl, a, v, 0);
				continue;
			}
			tbl_after(&wl_tbl, a, v, !rd);
		}
		if (strcmp(cls + strlen(cls) - 3, ".RD"))
			continue;
		if (sscanf(args, "addr=0x%x val=0x%x", &a, &v) == 2)
			snprintf(key, sizeof(key), "%.3s %04x", cls, a);
		else if (sscanf(args, "off=0x%x val=0x%x", &a, &v) == 2)
			/* the window the op is in: REG, WRAP, CC, PCIE */
			snprintf(key, sizeof(key), "%.*s %04x",
				 (int)(strchr(cls, '.') - cls), cls, a);
		else
			continue;
		push(key, v);
	}
	fclose(f);
	regfree(&re);
	return 0;
}

/* LCN_PRIME's run: what it leaves is the driver's state and the cells */
static int prime(const char *path)
{
	const char *spec = getenv("LCN_PRIME");
	char flow[32];
	long first, last;

	if (!spec)
		return 0;
	if (sscanf(spec, "%31[^:]:%ld:%ld", flow, &first, &last) != 3) {
		fprintf(stderr, "LCN_PRIME: FLOW:FIRST:LAST\n");
		return -1;
	}
	if (load(path, first, last))
		return -1;
	if (lcn_run_flow(flow)) {
		fprintf(stderr, "unknown flow %s\n", flow);
		return -1;
	}
	queues.clear();
	memset(core_calls, 0, sizeof(core_calls));
	nref = nout = nlog = exhausted = ncore = 0;
	return 0;
}

int main(int argc, char **argv)
{
	int i, verbose = argc > 5 && !strcmp(argv[5], "-v");
	const char *trace = argc > 6 && !strcmp(argv[5], "-o") ? argv[6] : NULL;
	size_t unread = 0;
	int excepted = 0, r = 1;

	if (argc < 5) {
		fprintf(stderr, "usage: %s FLOW OPS FIRST LAST [-v]\n", argv[0]);
		return 2;
	}
	nvram_path = getenv("LCN_NVRAM");
	if (prime(argv[2]))
		return 2;
	if (load(argv[2], atol(argv[3]), atol(argv[4])))
		return 2;
	if (lcn_run_flow(argv[1])) {
		fprintf(stderr, "unknown flow %s\n", argv[1]);
		return 2;
	}
	for (const auto &entry : queues)
		unread += entry.second.vals.size() - entry.second.pos;

	if (verbose)
		for (i = 0; i < nout; i++)
			printf("%s\n", out[i].text);
	if (trace) {
		FILE *f = fopen(trace, "w");

		if (!f) {
			perror(trace);
			return 2;
		}
		for (i = 0; i < nout; i++)
			fprintf(f, "cpu0 %s\n", out[i].text);
		fclose(f);
		fprintf(stderr, "%d ops; reads past the window %d, window reads "
			"not taken %zu, b43 messages %d\n", nout, exhausted,
			unread, nlog);
		for (i = 0; i < ncore; i++)
			fprintf(stderr, "core, no ops: %s x%d\n",
				core_calls[i].fn, core_calls[i].n);
		return 0;
	}

	for (i = 0; i < nout && i < nref; i++) {
		r = same(out[i].text, ref[i].text);
		if (!r)
			break;
		excepted += r == 2;
	}
	if (i == nout && i == nref && !exhausted && !unread && !nlog) {
		printf("PASS %-12s %d ops", argv[1], nref);
		if (excepted)
			printf(", %d by address only", excepted);
		printf("\n");
		return 0;
	}
	printf("FAIL %-12s ops %d/%d, first difference at op %d of the window\n",
	       argv[1], nout, nref, i + 1);
	if (i < nref || i < nout)
		printf("     wl: %s\n     b43: %s\n", i < nref ? ref[i].text : "(end)",
		       i < nout ? out[i].text : "(end)");
	printf("     reads past the capture %d, capture reads not taken %zu, "
	       "b43 messages %d\n", exhausted, unread, nlog);
	return 1;
}
