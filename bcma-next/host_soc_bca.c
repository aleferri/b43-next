// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Broadcom BCA SoC integrated WLAN backplane host driver
 *
 * Each WLAN slice of these SoCs is a little-endian AXI backplane of its
 * own, with ChipCommon, an EROM and DMP wrappers as on a PCIe chip, seen
 * through a window of the CPU's address space. The EROM gives backplane
 * addresses, which the scan moves into the window.
 */

#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/slab.h>

#include <bcma-next/bcmn.h>

#include "bcmn_private.h"

struct bcmn_host_soc_bca_data {
	/* Backplane address at the start of a slice's window */
	u32 window_bp;
	/* What ChipCommon reports */
	u16 chip_id;
};

struct bcmn_host_soc_bca {
	struct bcmn_bus		bus;
	struct dev_pm_domain_list *pd_list;
	int			irq_d11;
	int			irq_m2m;
};

static u8 bcmn_host_soc_bca_read8(struct bcmn_device *core, u16 offset)
{
	return readb(core->io_addr + offset);
}

static u16 bcmn_host_soc_bca_read16(struct bcmn_device *core, u16 offset)
{
	return readw(core->io_addr + offset);
}

static u32 bcmn_host_soc_bca_read32(struct bcmn_device *core, u16 offset)
{
	return readl(core->io_addr + offset);
}

static void bcmn_host_soc_bca_write8(struct bcmn_device *core, u16 offset,
				     u8 value)
{
	writeb(value, core->io_addr + offset);
}

static void bcmn_host_soc_bca_write16(struct bcmn_device *core, u16 offset,
				      u16 value)
{
	writew(value, core->io_addr + offset);
}

static void bcmn_host_soc_bca_write32(struct bcmn_device *core, u16 offset,
				      u32 value)
{
	writel(value, core->io_addr + offset);
}

#ifdef CONFIG_BCMN_BLOCKIO
static void bcmn_host_soc_bca_block_read(struct bcmn_device *core,
					 void *buffer, size_t count,
					 u16 offset, u8 reg_width)
{
	void __iomem *addr = core->io_addr + offset;

	switch (reg_width) {
	case sizeof(u8): {
		u8 *buf = buffer;

		while (count) {
			*buf = __raw_readb(addr);
			buf++;
			count--;
		}
		break;
	}
	case sizeof(u16): {
		__le16 *buf = buffer;

		WARN_ON(count & 1);
		while (count) {
			*buf = (__force __le16)__raw_readw(addr);
			buf++;
			count -= 2;
		}
		break;
	}
	case sizeof(u32): {
		__le32 *buf = buffer;

		WARN_ON(count & 3);
		while (count) {
			*buf = (__force __le32)__raw_readl(addr);
			buf++;
			count -= 4;
		}
		break;
	}
	default:
		WARN_ON(1);
	}
}

static void bcmn_host_soc_bca_block_write(struct bcmn_device *core,
					  const void *buffer, size_t count,
					  u16 offset, u8 reg_width)
{
	void __iomem *addr = core->io_addr + offset;

	switch (reg_width) {
	case sizeof(u8): {
		const u8 *buf = buffer;

		while (count) {
			__raw_writeb(*buf, addr);
			buf++;
			count--;
		}
		break;
	}
	case sizeof(u16): {
		const __le16 *buf = buffer;

		WARN_ON(count & 1);
		while (count) {
			__raw_writew((__force u16)*buf, addr);
			buf++;
			count -= 2;
		}
		break;
	}
	case sizeof(u32): {
		const __le32 *buf = buffer;

		WARN_ON(count & 3);
		while (count) {
			__raw_writel((__force u32)*buf, addr);
			buf++;
			count -= 4;
		}
		break;
	}
	default:
		WARN_ON(1);
	}
}
#endif /* CONFIG_BCMN_BLOCKIO */

static u32 bcmn_host_soc_bca_aread32(struct bcmn_device *core, u16 offset)
{
	if (!core->io_wrap) {
		dev_warn_once(core->bus->dev,
			      "core 0x%03x: agent read at 0x%03x without a wrapper\n",
			      core->id.id, offset);
		return ~0;
	}
	return readl(core->io_wrap + offset);
}

static void bcmn_host_soc_bca_awrite32(struct bcmn_device *core, u16 offset,
				       u32 value)
{
	if (!core->io_wrap) {
		dev_warn_once(core->bus->dev,
			      "core 0x%03x: agent write 0x%08x at 0x%03x without a wrapper\n",
			      core->id.id, value, offset);
		return;
	}
	writel(value, core->io_wrap + offset);
}

static u32 bcmn_host_soc_bca_aread32_wrap2(struct bcmn_device *core,
					   u16 offset)
{
	if (!core->io_wrap2) {
		dev_warn_once(core->bus->dev,
			      "core 0x%03x: agent read at 0x%03x without a second wrapper\n",
			      core->id.id, offset);
		return ~0;
	}
	return readl(core->io_wrap2 + offset);
}

static void bcmn_host_soc_bca_awrite32_wrap2(struct bcmn_device *core,
					     u16 offset, u32 value)
{
	if (!core->io_wrap2) {
		dev_warn_once(core->bus->dev,
			      "core 0x%03x: agent write 0x%08x at 0x%03x without a second wrapper\n",
			      core->id.id, value, offset);
		return;
	}
	writel(value, core->io_wrap2 + offset);
}

static const struct bcmn_host_ops bcmn_host_soc_bca_ops = {
	.read8		= bcmn_host_soc_bca_read8,
	.read16		= bcmn_host_soc_bca_read16,
	.read32		= bcmn_host_soc_bca_read32,
	.write8		= bcmn_host_soc_bca_write8,
	.write16	= bcmn_host_soc_bca_write16,
	.write32	= bcmn_host_soc_bca_write32,
#ifdef CONFIG_BCMN_BLOCKIO
	.block_read	= bcmn_host_soc_bca_block_read,
	.block_write	= bcmn_host_soc_bca_block_write,
#endif
	.aread32	= bcmn_host_soc_bca_aread32,
	.awrite32	= bcmn_host_soc_bca_awrite32,
	.aread32_wrap2	= bcmn_host_soc_bca_aread32_wrap2,
	.awrite32_wrap2	= bcmn_host_soc_bca_awrite32_wrap2,
};

/*
 * A single power domain is attached and powered on by the driver core.
 * Several (one per PMB device of the slice) are attached here, on until
 * the driver is unbound.
 */
static const struct dev_pm_domain_attach_data bcmn_host_soc_bca_pd_data = {
	.pd_flags = PD_FLAG_DEV_LINK_ON,
};

static int bcmn_host_soc_bca_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	const struct bcmn_host_soc_bca_data *data;
	struct bcmn_host_soc_bca *host;
	struct bcmn_device *core;
	struct bcmn_bus *bus;
	struct resource *res;
	int err;

	data = of_device_get_match_data(dev);
	if (!data)
		return -ENODEV;

	host = devm_kzalloc(dev, sizeof(*host), GFP_KERNEL);
	if (!host)
		return -ENOMEM;

	bus = &host->bus;
	bus->dev = dev;

	/*
	 * The window is the slice's, but only ChipCommon, at its start, is
	 * mapped here: the scan maps the cores.
	 */
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res)
		return -EINVAL;
	if (!devm_request_mem_region(dev, res->start, resource_size(res),
				     dev_name(dev)))
		return -EBUSY;
	bus->mmio = devm_ioremap(dev, res->start, BCMN_CORE_SIZE);
	if (!bus->mmio)
		return -ENOMEM;

	host->irq_d11 = platform_get_irq_byname(pdev, "d11mac");
	if (host->irq_d11 < 0)
		return host->irq_d11;
	host->irq_m2m = platform_get_irq_byname(pdev, "m2mdma");
	if (host->irq_m2m < 0)
		return host->irq_m2m;

	if (!dev->pm_domain) {
		err = devm_pm_domain_attach_list(dev, &bcmn_host_soc_bca_pd_data,
						 &host->pd_list);
		if (err < 0)
			return dev_err_probe(dev, err,
					     "failed to attach power domains\n");
	}

	bus->hosttype = BCMN_HOSTTYPE_SOC;
	bus->ops = &bcmn_host_soc_bca_ops;
	bus->window_bp = data->window_bp;
	bus->window_phys = res->start;
	bus->window_size = resource_size(res);

	bcmn_init_bus(bus);
	if (bus->chipinfo.id != data->chip_id) {
		dev_err(dev, "unexpected chip id 0x%04x\n", bus->chipinfo.id);
		return -ENODEV;
	}

	/* Scanned first for the interrupts of the 802.11 and M2M DMA cores */
	err = bcmn_bus_scan(bus);
	if (err) {
		bcmn_err(bus, "Failed to scan: %d\n", err);
		goto err_unregister_cores;
	}

	list_for_each_entry(core, &bus->cores, list) {
		if (core->id.id == BCMN_CORE_80211)
			core->irq = host->irq_d11;
		else if (core->id.id == BCMN_CORE_M2MDMA)
			core->irq = host->irq_m2m;
	}

	err = bcmn_bus_register(bus);
	if (err)
		goto err_unregister_cores;

	platform_set_drvdata(pdev, host);

	return 0;

err_unregister_cores:
	bcmn_unregister_cores(bus);
	return err;
}

static void bcmn_host_soc_bca_remove(struct platform_device *pdev)
{
	struct bcmn_host_soc_bca *host = platform_get_drvdata(pdev);

	bcmn_bus_unregister(&host->bus);
}

static const struct bcmn_host_soc_bca_data bcmn_host_soc_bca_bcm47622 = {
	.window_bp	= 0x84000000,
	.chip_id	= BCMN_CHIP_ID_BCM63178,
};

static const struct of_device_id bcmn_host_soc_bca_of_match[] = {
	{
		.compatible = "brcm,bcm6755-wlan-bus-axi",
		.data = &bcmn_host_soc_bca_bcm47622,
	},
	{ }
};
MODULE_DEVICE_TABLE(of, bcmn_host_soc_bca_of_match);

static struct platform_driver bcmn_host_soc_bca_driver = {
	.driver = {
		.name = "bcma-next-host-soc-bca",
		.of_match_table = bcmn_host_soc_bca_of_match,
	},
	.probe		= bcmn_host_soc_bca_probe,
	.remove		= bcmn_host_soc_bca_remove,
};

int __init bcmn_host_soc_bca_register_driver(void)
{
	return platform_driver_register(&bcmn_host_soc_bca_driver);
}

void bcmn_host_soc_bca_unregister_driver(void)
{
	platform_driver_unregister(&bcmn_host_soc_bca_driver);
}
