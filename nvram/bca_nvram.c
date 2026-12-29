// SPDX-License-Identifier: GPL-2.0
/*
 * The NVRAM of a Broadcom BCA SoC's board: the stock firmware's file of its
 * WLAN slices' data (the RAX50v2's /etc/wlan/nvram/RAX50v2.nvm), key=value
 * entries one a line or NUL-terminated. The kernel's bcm47xx_nvram reads the
 * flash partition of BCM47XX and BCM5301X; a BCA SoC keeps this file in its
 * root file system. It is the firmware-name of the node "brcm,bca-nvram":
 *
 *	nvram {
 *		compatible = "brcm,bca-nvram";
 *		firmware-name = "brcm/netgear,rax50-v2.nvm";
 *	};
 */

#include <linux/device.h>
#include <linux/firmware.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/string.h>

#include <bca_nvram.h>

static DEFINE_MUTEX(bca_nvram_lock);
static const struct firmware *bca_nvram_fw;

/*
 * @name's value into @val, as bcm47xx_nvram_getenv(): its length, -ENOENT
 * without the key, -ENODEV without the NVRAM
 */
int bca_nvram_getenv(const char *name, char *val, size_t val_len)
{
	size_t n = strlen(name);
	const char *p, *e, *end;
	int ret = -ENODEV;

	mutex_lock(&bca_nvram_lock);
	if (!bca_nvram_fw)
		goto out;
	ret = -ENOENT;
	p = (const char *)bca_nvram_fw->data;
	end = p + bca_nvram_fw->size;
	for (; p < end; p = e + 1) {
		e = p;
		while (e < end && *e != '\n' && *e)
			e++;
		if ((size_t)(e - p) <= n || memcmp(p, name, n) || p[n] != '=')
			continue;
		p += n + 1;
		ret = snprintf(val, val_len, "%.*s",
			       (int)(e - p - (e > p && e[-1] == '\r')), p);
		break;
	}
out:
	mutex_unlock(&bca_nvram_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(bca_nvram_getenv);

static int bca_nvram_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	const struct firmware *fw;
	const char *name;
	int err;

	err = of_property_read_string(dev->of_node, "firmware-name", &name);
	if (err)
		return dev_err_probe(dev, err, "no firmware-name\n");
	err = request_firmware(&fw, name, dev);
	if (err)
		return dev_err_probe(dev, err, "%s\n", name);
	mutex_lock(&bca_nvram_lock);
	if (bca_nvram_fw)
		err = -EBUSY;
	else
		bca_nvram_fw = fw;
	mutex_unlock(&bca_nvram_lock);
	if (err) {
		release_firmware(fw);
		return dev_err_probe(dev, err, "an NVRAM is there already\n");
	}
	dev_info(dev, "%s, %zu bytes\n", name, fw->size);
	return 0;
}

static void bca_nvram_remove(struct platform_device *pdev)
{
	mutex_lock(&bca_nvram_lock);
	release_firmware(bca_nvram_fw);
	bca_nvram_fw = NULL;
	mutex_unlock(&bca_nvram_lock);
}

static const struct of_device_id bca_nvram_of_match[] = {
	{ .compatible = "brcm,bca-nvram" },
	{ }
};
MODULE_DEVICE_TABLE(of, bca_nvram_of_match);

static struct platform_driver bca_nvram_driver = {
	.probe = bca_nvram_probe,
	.remove = bca_nvram_remove,
	.driver = {
		.name = "bca-nvram",
		.of_match_table = bca_nvram_of_match,
	},
};

#ifdef CONFIG_B43_NEXT_BCA_NVRAM_MODULE
module_platform_driver(bca_nvram_driver);

MODULE_DESCRIPTION("Broadcom BCA board NVRAM");
MODULE_LICENSE("GPL");
#else
int __init bca_nvram_register_driver(void)
{
	return platform_driver_register(&bca_nvram_driver);
}

void bca_nvram_unregister_driver(void)
{
	platform_driver_unregister(&bca_nvram_driver);
}
#endif
