/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef B43_NEXT_BCM47XX_SPROM_H_
#define B43_NEXT_BCM47XX_SPROM_H_

#include <linux/errno.h>
#include <linux/types.h>

struct bcmn_bus;
struct ssbn_bus;
struct ssbn_sprom;

/* Without the platform's NVRAM, bcma builds have this file for the text one */
#if IS_ENABLED(CONFIG_BCM47XX_NVRAM) || defined(CONFIG_B43_NEXT_BCMA)
/* The SPROM of the board's variables under prefix */
void bcm47xx_fill_sprom(struct ssbn_sprom *sprom, const char *prefix,
			bool fallback);

/* The SPROM from the board's NVRAM, for a bus whose device has none. */
int bcm47xx_get_sprom_ssb(struct ssbn_bus *bus, struct ssbn_sprom *out);
int bcm47xx_get_sprom_bcma(struct bcmn_bus *bus, struct ssbn_sprom *out);

/*
 * The NVRAM-only variables of a bus whose SPROM was read from the device:
 * what bcm47xx_fill_sprom() would read for it that the SPROM has no word
 * for.
 */
int bcm47xx_sprom_fill_bcma_nvram(struct bcmn_bus *bus, struct ssbn_sprom *out);

/*
 * The SPROM from a board's NVRAM text (brcmfmac's file): the variables of
 * the bus's device, -ENOENT if it has none
 */
int bcm47xx_get_sprom_bcma_text(struct bcmn_bus *bus, struct ssbn_sprom *out,
				const char *text, size_t len);
#else
static inline int bcm47xx_get_sprom_ssb(struct ssbn_bus *bus,
					struct ssbn_sprom *out)
{
	return -ENOENT;
}

static inline int bcm47xx_get_sprom_bcma(struct bcmn_bus *bus,
					 struct ssbn_sprom *out)
{
	return -ENOENT;
}

static inline int bcm47xx_sprom_fill_bcma_nvram(struct bcmn_bus *bus,
						struct ssbn_sprom *out)
{
	return -ENOTSUPP;
}

static inline int bcm47xx_get_sprom_bcma_text(struct bcmn_bus *bus,
					      struct ssbn_sprom *out,
					      const char *text, size_t len)
{
	return -ENOENT;
}
#endif

#endif /* B43_NEXT_BCM47XX_SPROM_H_ */
