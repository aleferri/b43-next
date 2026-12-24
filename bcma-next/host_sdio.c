// SPDX-License-Identifier: GPL-2.0
/*
 * Broadcom specific AMBA
 * SDIO host
 *
 * The backplane of a chip behind SDIO function 1, for a driver on the host
 * that runs the cores itself: the chip's own ARM is kept in reset.
 *
 * Function 1 shows 32 KiB of the backplane at a time, at the address in
 * three of its own registers. Everything here may sleep.
 */

#include "bcmn_private.h"

#include <linux/bitfield.h>
#include <linux/iopoll.h>
#include <linux/mmc/sdio_func.h>
#include <linux/sizes.h>
#include <linux/slab.h>

/* Function 1's own registers, above the backplane window */
#define BCMN_SDIO_SBADDRLOW		0x1000a	/* window address, bit 15 */
#define BCMN_SDIO_SBADDRMID		0x1000b	/* bits 23:16 */
#define BCMN_SDIO_SBADDRHIGH		0x1000c	/* bits 31:24 */
#define BCMN_SDIO_CHIPCLKCSR		0x1000e
#define  BCMN_SDIO_CSR_FORCE_ALP	0x01
#define  BCMN_SDIO_CSR_ALP_AVAIL_REQ	0x08
#define  BCMN_SDIO_CSR_FORCE_HWCRQ_OFF	0x20
#define  BCMN_SDIO_CSR_ALP_AVAIL	0x40
#define  BCMN_SDIO_CSR_HT_AVAIL		0x80
#define BCMN_SDIO_PULLUP		0x1000f

#define BCMN_SDIO_WIN_MASK		0xffff8000
#define BCMN_SDIO_WIN_OFFSET		0x00007fff
/* In the function's address: 32-bit backplane accesses, else 16-bit ones */
#define BCMN_SDIO_ACCESS_32BIT		0x8000
#define BCMN_SDIO_WIN_NONE		0xffffffff

/* Registers of the SDIO device core */
#define BCMN_SDIOD_HOSTINTMASK		0x024
#define  BCMN_SDIOD_INT_SBINT		0x10000000	/* see SBINTSTATUS */
#define BCMN_SDIOD_SBINTSTATUS		0x02c
#define BCMN_SDIOD_SBINTMASK		0x030	/* one bit per interrupt line */

/* The interrupt line of a core, in a register of its wrapper */
#define BCMN_OOB_SEL_OUT_A_LINE		0x1f	/* of BCMN_OOB_SEL_OUT_A30 */

#define BCMN_SDIO_BLOCK_SIZE		64
#define BCMN_SDIO_BUF_SIZE		2048

/*
 * Host claimed. Of the window's address, only the bytes that change are
 * written, a request each.
 */
static int bcmn_sdio_set_window(struct bcmn_bus *bus, u32 addr)
{
	static const u32 reg[] = {
		BCMN_SDIO_SBADDRLOW, BCMN_SDIO_SBADDRMID, BCMN_SDIO_SBADDRHIGH,
	};
	struct sdio_func *func = bus->host_sdio;
	u32 win = addr & BCMN_SDIO_WIN_MASK;
	u32 old = bus->sdio_window;
	int err = 0, i;

	if (likely(win == old))
		return 0;

	bus->sdio_window = BCMN_SDIO_WIN_NONE;
	for (i = 0; i < ARRAY_SIZE(reg) && !err; i++) {
		unsigned int shift = 8 * (i + 1);

		if (old != BCMN_SDIO_WIN_NONE &&
		    ((old ^ win) >> shift & 0xff) == 0)
			continue;
		sdio_writeb(func, (win >> shift) & 0xff, reg[i], &err);
	}
	if (!err)
		bus->sdio_window = win;
	return err;
}

static void bcmn_sdio_error(struct bcmn_bus *bus, const char *what, u32 addr,
			    int err)
{
	dev_err_ratelimited(bus->dev, "bus%d: %s of 0x%08x failed: %d\n",
			    bus->num, what, addr, err);
}

u32 bcmn_sdio_bp_read32(struct bcmn_bus *bus, u32 addr)
{
	struct sdio_func *func = bus->host_sdio;
	u32 val = 0xffffffff;
	int err;

	sdio_claim_host(func);
	err = bcmn_sdio_set_window(bus, addr);
	if (!err)
		val = sdio_readl(func, (addr & BCMN_SDIO_WIN_OFFSET) |
				       BCMN_SDIO_ACCESS_32BIT, &err);
	sdio_release_host(func);
	if (unlikely(err)) {
		bcmn_sdio_error(bus, "32-bit read", addr, err);
		return 0xffffffff;
	}
	return val;
}

static void bcmn_sdio_bp_write32(struct bcmn_bus *bus, u32 addr, u32 val)
{
	struct sdio_func *func = bus->host_sdio;
	int err;

	sdio_claim_host(func);
	err = bcmn_sdio_set_window(bus, addr);
	if (!err)
		sdio_writel(func, val, (addr & BCMN_SDIO_WIN_OFFSET) |
				       BCMN_SDIO_ACCESS_32BIT, &err);
	sdio_release_host(func);
	if (unlikely(err))
		bcmn_sdio_error(bus, "32-bit write", addr, err);
}

/*
 * The FIFO register at offset, for a whole number of words: through the
 * bus's own buffer, as the caller's may be unaligned or not fit for DMA.
 */
static void bcmn_host_sdio_block_read(struct bcmn_device *core, void *buffer,
				      size_t count, u16 offset, u8 reg_width)
{
	struct bcmn_bus *bus = core->bus;
	struct sdio_func *func = bus->host_sdio;
	u32 addr = core->addr + offset;
	u32 reg = addr & BCMN_SDIO_WIN_OFFSET;
	int err;

	/* What is not read is as from a core that does not answer */
	if (WARN_ON(reg_width < sizeof(u16) || count % sizeof(u32))) {
		memset(buffer, 0xff, count);
		return;
	}
	if (reg_width == sizeof(u32))
		reg |= BCMN_SDIO_ACCESS_32BIT;

	sdio_claim_host(func);
	err = bcmn_sdio_set_window(bus, addr);
	while (!err && count) {
		size_t len = min_t(size_t, count, BCMN_SDIO_BUF_SIZE);

		err = sdio_readsb(func, bus->sdio_buf, reg, len);
		if (err)
			break;
		memcpy(buffer, bus->sdio_buf, len);
		buffer += len;
		count -= len;
	}
	sdio_release_host(func);
	if (unlikely(err)) {
		bcmn_sdio_error(bus, "block read", addr, err);
		memset(buffer, 0xff, count);
	}
}

static void bcmn_host_sdio_block_write(struct bcmn_device *core,
				       const void *buffer, size_t count,
				       u16 offset, u8 reg_width)
{
	struct bcmn_bus *bus = core->bus;
	struct sdio_func *func = bus->host_sdio;
	u32 addr = core->addr + offset;
	u32 reg = addr & BCMN_SDIO_WIN_OFFSET;
	int err;

	if (WARN_ON(reg_width < sizeof(u16) || count % sizeof(u32)))
		return;
	if (reg_width == sizeof(u32))
		reg |= BCMN_SDIO_ACCESS_32BIT;

	sdio_claim_host(func);
	err = bcmn_sdio_set_window(bus, addr);
	while (!err && count) {
		size_t len = min_t(size_t, count, BCMN_SDIO_BUF_SIZE);

		memcpy(bus->sdio_buf, buffer, len);
		err = sdio_writesb(func, reg, bus->sdio_buf, len);
		buffer += len;
		count -= len;
	}
	sdio_release_host(func);
	if (unlikely(err))
		bcmn_sdio_error(bus, "block write", addr, err);
}

/*
 * Two bytes are a transfer that not every MMC host can make: those whose DMA
 * takes whole words, as sunxi-mmc, refuse it, and a byte at a time (CMD52)
 * does not reach the 802.11 core's registers. So 16-bit accesses are four
 * bytes at a fixed address, which is the same register read or written twice
 * with the same value. What steps on an access has to be accessed with
 * 32 bits, or with the step off.
 */
static u16 bcmn_host_sdio_read16(struct bcmn_device *core, u16 offset)
{
	__le16 buf[2];

	bcmn_host_sdio_block_read(core, buf, sizeof(buf), offset, sizeof(u16));
	return le16_to_cpu(buf[0]);
}

static void bcmn_host_sdio_write16(struct bcmn_device *core, u16 offset,
				   u16 value)
{
	const __le16 buf[2] = { cpu_to_le16(value), cpu_to_le16(value) };

	bcmn_host_sdio_block_write(core, buf, sizeof(buf), offset, sizeof(u16));
}

static u8 bcmn_host_sdio_read8(struct bcmn_device *core, u16 offset)
{
	struct bcmn_bus *bus = core->bus;
	struct sdio_func *func = bus->host_sdio;
	u32 addr = core->addr + offset;
	u8 val = 0xff;
	int err;

	sdio_claim_host(func);
	err = bcmn_sdio_set_window(bus, addr);
	if (!err)
		val = sdio_readb(func, addr & BCMN_SDIO_WIN_OFFSET, &err);
	sdio_release_host(func);
	if (unlikely(err))
		bcmn_sdio_error(bus, "8-bit read", addr, err);
	return val;
}

static void bcmn_host_sdio_write8(struct bcmn_device *core, u16 offset,
				  u8 value)
{
	struct bcmn_bus *bus = core->bus;
	struct sdio_func *func = bus->host_sdio;
	u32 addr = core->addr + offset;
	int err;

	sdio_claim_host(func);
	err = bcmn_sdio_set_window(bus, addr);
	if (!err)
		sdio_writeb(func, value, addr & BCMN_SDIO_WIN_OFFSET, &err);
	sdio_release_host(func);
	if (unlikely(err))
		bcmn_sdio_error(bus, "8-bit write", addr, err);
}

static u32 bcmn_host_sdio_read32(struct bcmn_device *core, u16 offset)
{
	return bcmn_sdio_bp_read32(core->bus, core->addr + offset);
}

static void bcmn_host_sdio_write32(struct bcmn_device *core, u16 offset,
				   u32 value)
{
	bcmn_sdio_bp_write32(core->bus, core->addr + offset, value);
}

static u32 bcmn_host_sdio_aread32(struct bcmn_device *core, u16 offset)
{
	return bcmn_sdio_bp_read32(core->bus, core->wrap + offset);
}

static void bcmn_host_sdio_awrite32(struct bcmn_device *core, u16 offset,
				    u32 value)
{
	bcmn_sdio_bp_write32(core->bus, core->wrap + offset, value);
}

static const struct bcmn_host_ops bcmn_host_sdio_ops = {
	.read8		= bcmn_host_sdio_read8,
	.read16		= bcmn_host_sdio_read16,
	.read32		= bcmn_host_sdio_read32,
	.write8		= bcmn_host_sdio_write8,
	.write16	= bcmn_host_sdio_write16,
	.write32	= bcmn_host_sdio_write32,
#ifdef CONFIG_BCMN_BLOCKIO
	.block_read	= bcmn_host_sdio_block_read,
	.block_write	= bcmn_host_sdio_block_write,
#endif
	.aread32	= bcmn_host_sdio_aread32,
	.awrite32	= bcmn_host_sdio_awrite32,
};

/* The SoC RAM core's registers, from rev 8 on but 12 */
#define BCMN_SOCRAM_COREINFO		0x00
#define  BCMN_SOCRAM_COREINFO_NBANKS	0x000000f0
#define BCMN_SOCRAM_BANKIDX		0x10
#define BCMN_SOCRAM_BANKINFO		0x40
#define  BCMN_SOCRAM_BANKINFO_SIZE	0x0000007f	/* 8 KiB units, less 1 */

/*
 * The chip's RAM, for a driver that keeps its DMA rings there: the core
 * enabled if the boot ROM left it off, and its size, from the banks as
 * brcmfmac's brcmf_chip_socram_ramsize() counts them. Its first byte is at
 * backplane address 0 on the chips with an ARM Cortex-M3, the one kept in
 * reset by bcmn_host_sdio_register(); on others there is no RAM here.
 */
int bcmn_host_sdio_ram_init(struct bcmn_bus *bus, u32 *size)
{
	struct bcmn_device *ram = bcmn_find_core(bus, BCMN_CORE_INTERNAL_MEM);
	u32 banks, i;

	*size = 0;
	if (!ram || !bcmn_find_core(bus, BCMN_CORE_ARM_CM3) ||
	    ram->id.rev < 8 || ram->id.rev == 12)
		return -ENODEV;
	if (!bcmn_core_is_enabled(ram))
		bcmn_core_enable(ram, 0);

	banks = FIELD_GET(BCMN_SOCRAM_COREINFO_NBANKS,
			  bcmn_read32(ram, BCMN_SOCRAM_COREINFO));
	for (i = 0; i < banks; i++) {
		bcmn_write32(ram, BCMN_SOCRAM_BANKIDX, i);
		*size += (FIELD_GET(BCMN_SOCRAM_BANKINFO_SIZE,
				    bcmn_read32(ram, BCMN_SOCRAM_BANKINFO)) + 1) *
			 SZ_8K;
	}
	return *size ? 0 : -ENODEV;
}

/*
 * @len bytes of the chip's RAM at backplane address @addr, both whole words,
 * read into or written from @buf, which the MMC host must be able to DMA:
 * one request per window, which the MMC core sends as blocks and a rest.
 */
int bcmn_host_sdio_ram_rw(struct bcmn_bus *bus, u32 addr, void *buf,
			  size_t len, bool write)
{
	struct sdio_func *func = bus->host_sdio;
	int err = 0;

	if (WARN_ON_ONCE((addr | len) & 3))
		return -EINVAL;

	sdio_claim_host(func);
	while (len) {
		u32 off = addr & BCMN_SDIO_WIN_OFFSET;
		size_t n = min_t(size_t, len, BCMN_SDIO_WIN_OFFSET + 1 - off);

		err = bcmn_sdio_set_window(bus, addr);
		if (err)
			break;
		off |= BCMN_SDIO_ACCESS_32BIT;
		if (write)
			err = sdio_memcpy_toio(func, off, buf, n);
		else
			err = sdio_memcpy_fromio(func, buf, off, n);
		if (err)
			break;
		addr += n;
		buf += n;
		len -= n;
	}
	sdio_release_host(func);
	if (unlikely(err))
		bcmn_sdio_error(bus, write ? "RAM write" : "RAM read", addr,
				err);
	return err;
}

/*
 * Let the interrupt of a core through to the host, or not. The status bits
 * on the way follow the core's: there is nothing to acknowledge but the core.
 */
int bcmn_host_sdio_irq_ctl(struct bcmn_bus *bus, struct bcmn_device *core,
			   bool enable)
{
	struct bcmn_device *sdiod = bcmn_find_core(bus, BCMN_CORE_SDIO_DEV);
	u32 line;

	if (!sdiod)
		return -ENODEV;

	line = FIELD_GET(BCMN_OOB_SEL_OUT_A_LINE,
			 bcmn_aread32(core, BCMN_OOB_SEL_OUT_A30));
	if (enable) {
		bcmn_set32(sdiod, BCMN_SDIOD_SBINTMASK, BIT(line));
		bcmn_write32(sdiod, BCMN_SDIOD_HOSTINTMASK,
			     BCMN_SDIOD_INT_SBINT);
	} else {
		bcmn_write32(sdiod, BCMN_SDIOD_HOSTINTMASK, 0);
		bcmn_mask32(sdiod, BCMN_SDIOD_SBINTMASK, ~BIT(line));
	}
	return 0;
}

/*
 * The crystal's clock (ALP) for the backplane, requested by the host from
 * here on: function 1 does not reach the backplane without it.
 */
static int bcmn_host_sdio_clock_up(struct bcmn_bus *bus)
{
	const u8 avail = BCMN_SDIO_CSR_ALP_AVAIL | BCMN_SDIO_CSR_HT_AVAIL;
	struct sdio_func *func = bus->host_sdio;
	int err = 0, ret;
	u8 csr;

	sdio_writeb(func, BCMN_SDIO_CSR_FORCE_HWCRQ_OFF |
			  BCMN_SDIO_CSR_ALP_AVAIL_REQ,
		    BCMN_SDIO_CHIPCLKCSR, &err);
	if (err)
		return err;

	ret = read_poll_timeout(sdio_readb, csr, err || (csr & avail),
				100, 100000, false,
				func, BCMN_SDIO_CHIPCLKCSR, &err);
	if (err)
		return err;
	if (ret) {
		dev_err(&func->dev, "no ALP clock, CHIPCLKCSR 0x%02x\n", csr);
		return ret;
	}

	sdio_writeb(func, BCMN_SDIO_CSR_FORCE_HWCRQ_OFF |
			  BCMN_SDIO_CSR_FORCE_ALP,
		    BCMN_SDIO_CHIPCLKCSR, &err);
	if (err)
		return err;
	fsleep(65);

	/* The card's own pull-ups are for a host without */
	sdio_writeb(func, 0, BCMN_SDIO_PULLUP, &err);
	return err;
}

static void bcmn_host_sdio_func_disable(struct sdio_func *func)
{
	int err;

	sdio_claim_host(func);
	sdio_writeb(func, 0, BCMN_SDIO_CHIPCLKCSR, &err);
	sdio_disable_func(func);
	sdio_release_host(func);
}

/*
 * The bus of the chip behind function 1. The cores are registered, and so
 * probed by their drivers, before this returns.
 */
int bcmn_host_sdio_register(struct bcmn_bus *bus, struct sdio_func *func)
{
	struct bcmn_device *arm;
	int err;

	bus->sdio_buf = devm_kmalloc(&func->dev, BCMN_SDIO_BUF_SIZE,
				     GFP_KERNEL);
	if (!bus->sdio_buf)
		return -ENOMEM;

	bus->dev = &func->dev;
	bus->hosttype = BCMN_HOSTTYPE_SDIO;
	bus->host_sdio = func;
	bus->sdio_window = BCMN_SDIO_WIN_NONE;
	bus->ops = &bcmn_host_sdio_ops;

	sdio_claim_host(func);
	err = sdio_set_block_size(func, BCMN_SDIO_BLOCK_SIZE);
	if (!err)
		err = sdio_enable_func(func);
	if (err) {
		sdio_release_host(func);
		dev_err(&func->dev, "function not enabled: %d\n", err);
		return err;
	}
	err = bcmn_host_sdio_clock_up(bus);
	sdio_release_host(func);
	if (err)
		goto err_disable;

	bcmn_init_bus(bus);
	err = bcmn_bus_scan(bus);
	if (err) {
		bcmn_err(bus, "Failed to scan: %d\n", err);
		goto err_unregister;
	}

	/* Its boot ROM, or another driver's firmware, must not run */
	arm = bcmn_find_core(bus, BCMN_CORE_ARM_CM3);
	if (arm)
		bcmn_core_disable(arm, 0);

	err = bcmn_bus_register(bus);
	if (err)
		goto err_unregister;
	return 0;

err_unregister:
	bcmn_unregister_cores(bus);
err_disable:
	bcmn_host_sdio_func_disable(func);
	return err;
}

void bcmn_host_sdio_unregister(struct bcmn_bus *bus)
{
	bcmn_bus_unregister(bus);
	bcmn_host_sdio_func_disable(bus->host_sdio);
}
