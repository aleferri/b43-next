// SPDX-License-Identifier: GPL-2.0
/*
 * Broadcom specific AMBA
 * SDIO host: what the board's SPROM would say
 *
 * These modules have no SPROM. The chip's OTP has the card's CIS, with the
 * MAC address and the board's type; the rest, the PHY's calibration values
 * first of all, is in a text file made for the module: the one that brcmfmac
 * sends to the chip with its firmware, under the names it has there.
 */

#include "bcmn_private.h"

#include <linux/etherdevice.h>
#include <linux/firmware.h>
#include <linux/hex.h>
#include <linux/mmc/sdio_func.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <linux/string.h>

/* Broadcom's tuples in the CIS: code 0x80, the first byte is the kind */
#define BCMN_CIS_VENDOR		0x80
#define  BCMN_CIS_SROMREV	0x00
#define  BCMN_CIS_BOARDREV	0x02
#define  BCMN_CIS_MACADDR	0x19
#define  BCMN_CIS_BOARDTYPE	0x1b

struct bcmn_nvram_var {
	const char *name;
	u16 offset;
	u8 size;		/* of one value, in bytes */
	u8 count;		/* of values, separated by commas */
};

#define NVRAM_VARS(_name, _field, _count)				\
	{								\
		.name = _name,						\
		.offset = offsetof(struct ssbn_sprom, _field),		\
		.size = sizeof_field(struct ssbn_sprom, _field) / (_count), \
		.count = _count,					\
	}
#define NVRAM_VAR(_name, _field)	NVRAM_VARS(_name, _field, 1)

static const struct bcmn_nvram_var bcmn_nvram_vars[] = {
	NVRAM_VAR("sromrev", revision),
	NVRAM_VAR("boardrev", board_rev),
	NVRAM_VAR("boardnum", board_num),
	NVRAM_VAR("boardtype", board_type),
	NVRAM_VAR("boardflags", boardflags),
	NVRAM_VAR("boardflags2", boardflags2),
	NVRAM_VAR("aa2g", ant_available_bg),
	NVRAM_VAR("aa5g", ant_available_a),
	NVRAM_VAR("ag0", antenna_gain.a0),
	NVRAM_VAR("ag1", antenna_gain.a1),
	NVRAM_VAR("pa0itssit", itssi_bg),
	NVRAM_VAR("pa0b0", pa0b0),
	NVRAM_VAR("pa0b1", pa0b1),
	NVRAM_VAR("pa0b2", pa0b2),
	NVRAM_VAR("pa1b0", pa1b0),
	NVRAM_VAR("pa1b1", pa1b1),
	NVRAM_VAR("pa1b2", pa1b2),
	NVRAM_VAR("pa1lob0", pa1lob0),
	NVRAM_VAR("pa1lob1", pa1lob1),
	NVRAM_VAR("pa1lob2", pa1lob2),
	NVRAM_VAR("pa1hib0", pa1hib0),
	NVRAM_VAR("pa1hib1", pa1hib1),
	NVRAM_VAR("pa1hib2", pa1hib2),
	NVRAM_VAR("maxp2ga0", maxpwr_bg),
	NVRAM_VAR("maxp5ga0", maxpwr_a),
	NVRAM_VAR("maxp5gla0", maxpwr_al),
	NVRAM_VAR("maxp5gha0", maxpwr_ah),
	NVRAM_VAR("rssismf2g", rssismf2g),
	NVRAM_VAR("rssismc2g", rssismc2g),
	NVRAM_VAR("rssisav2g", rssisav2g),
	NVRAM_VAR("bxa2g", bxa2g),
	NVRAM_VAR("rssismf5g", rssismf5g),
	NVRAM_VAR("rssismc5g", rssismc5g),
	NVRAM_VAR("rssisav5g", rssisav5g),
	NVRAM_VAR("bxa5g", bxa5g),
	NVRAM_VAR("rxpo2g", rxpo2g),
	NVRAM_VAR("rxpo5g", rxpo5g),
	NVRAM_VAR("tri2g", tri2g),
	NVRAM_VAR("tri5g", tri5g),
	NVRAM_VAR("tri5gl", tri5gl),
	NVRAM_VAR("tri5gh", tri5gh),
	NVRAM_VAR("opo", opo),
	NVRAM_VAR("cck2gpo", cck2gpo),
	NVRAM_VAR("ofdm2gpo", ofdm2gpo),
	NVRAM_VAR("ofdm5gpo", ofdm5gpo),
	NVRAM_VAR("ofdm5glpo", ofdm5glpo),
	NVRAM_VAR("ofdm5ghpo", ofdm5ghpo),
	NVRAM_VAR("mcs2gpo0", mcs2gpo[0]),
	NVRAM_VAR("mcs2gpo1", mcs2gpo[1]),
	NVRAM_VAR("mcs5gpo0", mcs5gpo[0]),
	NVRAM_VAR("mcs5gpo1", mcs5gpo[1]),
	NVRAM_VAR("mcs5glpo0", mcs5glpo[0]),
	NVRAM_VAR("mcs5glpo1", mcs5glpo[1]),
	NVRAM_VAR("mcs5ghpo0", mcs5ghpo[0]),
	NVRAM_VAR("mcs5ghpo1", mcs5ghpo[1]),
	NVRAM_VARS("swctrlmap_2g", swctrlmap_2g, 5),
	NVRAM_VARS("swctrlmap_5g", sdio.swctrlmap_5g, 5),
	NVRAM_VAR("cckPwrOffset", cckpwroffset),
	NVRAM_VAR("cckPwrIdxCorr", sdio.cck_pwr_idx_corr),
	NVRAM_VAR("rfreg033", sdio.rfreg033),
	NVRAM_VAR("pacalidx2g", sdio.pacalidx2g),
	NVRAM_VAR("bphyscale", sdio.bphyscale),
};

/* All of the variable's values, or none if one does not parse or fit */
static bool bcmn_nvram_store(struct ssbn_sprom *sprom,
			     const struct bcmn_nvram_var *var, char *value)
{
	void *field = (void *)sprom + var->offset;
	unsigned int bits = var->size * BITS_PER_BYTE;
	s64 val[8];
	char *tok;
	int i;

	if (WARN_ON(var->count > ARRAY_SIZE(val)))
		return false;

	for (i = 0; i < var->count; i++) {
		tok = strsep(&value, ",");
		if (!tok || kstrtos64(strim(tok), 0, &val[i]))
			return false;
		if (val[i] >= (s64)BIT_ULL(bits) ||
		    val[i] < -(s64)BIT_ULL(bits - 1))
			return false;
	}
	if (value)
		return false;

	for (i = 0; i < var->count; i++) {
		switch (var->size) {
		case sizeof(u8):
			((u8 *)field)[i] = val[i];
			break;
		case sizeof(u16):
			((u16 *)field)[i] = val[i];
			break;
		case sizeof(u32):
			((u32 *)field)[i] = val[i];
			break;
		}
	}
	return true;
}

static void bcmn_nvram_set(struct bcmn_bus *bus, struct ssbn_sprom *sprom,
			   const char *name, char *value)
{
	u8 mac[ETH_ALEN];
	int i;

	if (!strcmp(name, "xtalfreq")) {
		if (kstrtou32(value, 0, &bus->xtalfreq))
			bcmn_warn(bus, "NVRAM: %s=%s not understood\n", name,
				  value);
		return;
	}
	if (!strcmp(name, "macaddr")) {
		if (mac_pton(value, mac) && is_valid_ether_addr(mac))
			ether_addr_copy(sprom->il0mac, mac);
		return;
	}
	if (!strcmp(name, "ccode")) {
		if (strlen(value) == 2)
			memcpy(sprom->alpha2, value, 2);
		return;
	}

	for (i = 0; i < ARRAY_SIZE(bcmn_nvram_vars); i++) {
		if (strcmp(name, bcmn_nvram_vars[i].name))
			continue;
		if (!bcmn_nvram_store(sprom, &bcmn_nvram_vars[i], value))
			bcmn_warn(bus, "NVRAM: %s=%s not understood\n", name,
				  value);
		return;
	}
}

/* name=value lines; # starts a comment line */
static int bcmn_nvram_parse(struct bcmn_bus *bus, struct ssbn_sprom *sprom,
			    const struct firmware *fw)
{
	char *text __free(kfree) = kmemdup_nul(fw->data, fw->size, GFP_KERNEL);
	char *next, *line, *value;

	if (!text)
		return -ENOMEM;

	next = text;
	while ((line = strsep(&next, "\r\n")) != NULL) {
		line = strim(line);
		if (*line == '#')
			continue;
		value = strchr(line, '=');
		if (!value)
			continue;
		*value++ = '\0';
		bcmn_nvram_set(bus, sprom, strim(line), strim(value));
	}
	return 0;
}

/* The file for this board if there is one, else the one for the chip */
static int bcmn_nvram_request(struct bcmn_bus *bus, const struct firmware **fw)
{
	const char *compat;
	char name[96];
	int err;

	if (of_root &&
	    !of_property_read_string_index(of_root, "compatible", 0, &compat)) {
		snprintf(name, sizeof(name), "brcm/brcmfmac%04x-sdio.%s.txt",
			 bus->chipinfo.id, compat);
		strreplace(name + strlen("brcm/"), '/', '-');
		err = firmware_request_nowarn(fw, name, bus->dev);
		if (!err)
			goto found;
	}

	snprintf(name, sizeof(name), "brcm/brcmfmac%04x-sdio.txt",
		 bus->chipinfo.id);
	err = request_firmware(fw, name, bus->dev);
	if (err)
		return err;
found:
	bcmn_info(bus, "Board data from %s\n", name);
	return 0;
}

static void bcmn_sdio_read_cis(struct bcmn_bus *bus, struct ssbn_sprom *sprom)
{
	const struct sdio_func_tuple *t;

	for (t = bus->host_sdio->tuples; t; t = t->next) {
		if (t->code != BCMN_CIS_VENDOR || t->size < 2)
			continue;
		switch (t->data[0]) {
		case BCMN_CIS_SROMREV:
			sprom->revision = t->data[1];
			break;
		case BCMN_CIS_BOARDREV:
			sprom->board_rev = t->data[1];
			if (t->size > 2)
				sprom->board_rev |= t->data[2] << 8;
			break;
		case BCMN_CIS_BOARDTYPE:
			if (t->size > 2)
				sprom->board_type = t->data[1] |
						    t->data[2] << 8;
			break;
		case BCMN_CIS_MACADDR:
			if (t->size > ETH_ALEN &&
			    is_valid_ether_addr(t->data + 1))
				ether_addr_copy(sprom->il0mac, t->data + 1);
			break;
		}
	}
}

int bcmn_host_sdio_get_sprom(struct bcmn_bus *bus)
{
	struct ssbn_sprom *sprom = &bus->sprom;
	const struct firmware *fw;
	int err;

	err = bcmn_nvram_request(bus, &fw);
	if (err) {
		bcmn_err(bus, "No board data (NVRAM file): %d\n", err);
	} else {
		err = bcmn_nvram_parse(bus, sprom, fw);
		release_firmware(fw);
	}

	/* The OTP is this module's, the file is for all of its kind */
	bcmn_sdio_read_cis(bus, sprom);

	sprom->boardflags_lo = sprom->boardflags & 0xffff;
	sprom->boardflags_hi = sprom->boardflags >> 16;
	sprom->boardflags2_lo = sprom->boardflags2 & 0xffff;
	sprom->boardflags2_hi = sprom->boardflags2 >> 16;
	ether_addr_copy(sprom->et1mac, sprom->il0mac);

	bus->boardinfo.vendor = SSBN_BOARDVENDOR_BCM;
	bus->boardinfo.type = sprom->board_type;
	return err;
}
