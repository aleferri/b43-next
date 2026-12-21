// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Broadcom B43 wireless driver
 *
 * SDIO glue for b43: chips on the Sonics Silicon Backplane and on AMBA.
 *
 * Copyright (C) 2009 Albert Herranz
 * Copyright (C) 2009 Michael Buesch <m@bues.ch>
 */

#include <linux/kernel.h>
#include <linux/mmc/card.h>
#include <linux/mmc/sdio_func.h>
#include <linux/mmc/sdio_ids.h>
#include <linux/slab.h>
#include <bcma-next/bcmn.h>
#include <ssb-next/ssbn.h>

#include "sdio.h"
#include "b43.h"


#ifdef CONFIG_SSBN_SDIOHOST
#define HNBU_CHIPID		0x01	/* vendor & device id */

#define B43_SDIO_BLOCK_SIZE	64	/* rx fifo max size in bytes */


static const struct b43_sdio_quirk {
	u16 vendor;
	u16 device;
	unsigned int quirks;
} b43_sdio_quirks[] = {
	{ 0x14E4, 0x4318, SSBN_QUIRK_SDIO_READ_AFTER_WRITE32, },
	{ },
};


static unsigned int b43_sdio_get_quirks(u16 vendor, u16 device)
{
	const struct b43_sdio_quirk *q;

	for (q = b43_sdio_quirks; q->quirks; q++) {
		if (vendor == q->vendor && device == q->device)
			return q->quirks;
	}

	return 0;
}
#endif /* CONFIG_SSBN_SDIOHOST */

static struct sdio_func *b43_sdio_func(struct b43_wldev *dev)
{
#ifdef CONFIG_BCMN_HOST_SDIO
	if (b43_bus_is_bcma(dev->dev))
		return dev->dev->bdev->bus->host_sdio;
#endif
#ifdef CONFIG_SSBN_SDIOHOST
	return dev->dev->sdev->bus->host_sdio;
#else
	return NULL;
#endif
}

/* The way of the 802.11 core's interrupt to the card's, on AMBA */
static int b43_sdio_irq_route(struct b43_wldev *dev, bool enable)
{
#ifdef CONFIG_BCMN_HOST_SDIO
	if (b43_bus_is_bcma(dev->dev))
		return bcmn_host_sdio_irq_ctl(dev->dev->bdev->bus,
					      dev->dev->bdev, enable);
#endif
	return 0;
}

static void b43_sdio_interrupt_dispatcher(struct sdio_func *func)
{
	struct b43_sdio *sdio = sdio_get_drvdata(func);
	void (*handler)(struct b43_wldev *dev) = sdio->irq_handler;
	struct b43_wldev *dev = sdio->irq_handler_opaque;

	if (unlikely(!handler || b43_status(dev) < B43_STAT_STARTED))
		return;

	WRITE_ONCE(sdio->irq_running, true);
	sdio_release_host(func);
	handler(dev);
	sdio_claim_host(func);
	WRITE_ONCE(sdio->irq_running, false);
	wake_up(&sdio->irq_wait);
}

int b43_sdio_request_irq(struct b43_wldev *dev,
			 void (*handler)(struct b43_wldev *dev))
{
	struct sdio_func *func = b43_sdio_func(dev);
	struct b43_sdio *sdio = sdio_get_drvdata(func);
	int err;

	sdio->irq_handler_opaque = dev;
	sdio->irq_handler = handler;
	sdio_claim_host(func);
	err = sdio_claim_irq(func, b43_sdio_interrupt_dispatcher);
	if (!err) {
		err = b43_sdio_irq_route(dev, true);
		if (err)
			sdio_release_irq(func);
	}
	sdio_release_host(func);

	return err;
}

void b43_sdio_free_irq(struct b43_wldev *dev)
{
	struct sdio_func *func = b43_sdio_func(dev);
	struct b43_sdio *sdio = sdio_get_drvdata(func);

	/*
	 * sdio_release_irq() waits for the interrupt's thread with the host
	 * claimed, and a handler still running claims it for its accesses:
	 * let that one end first, and no other start.
	 */
	sdio_claim_host(func);
	sdio->irq_handler = NULL;
	b43_sdio_irq_route(dev, false);
	sdio_release_host(func);
	wait_event(sdio->irq_wait, !READ_ONCE(sdio->irq_running));

	sdio_claim_host(func);
	sdio_release_irq(func);
	sdio_release_host(func);
	sdio->irq_handler_opaque = NULL;
}

#ifdef CONFIG_SSBN_SDIOHOST
static int b43_sdio_probe_ssb(struct sdio_func *func, struct b43_sdio *sdio)
{
	struct sdio_func_tuple *tuple;
	u16 vendor = 0, device = 0;
	int error;

	/* Look for the card chip identifier. */
	tuple = func->tuples;
	while (tuple) {
		switch (tuple->code) {
		case 0x80:
			switch (tuple->data[0]) {
			case HNBU_CHIPID:
				if (tuple->size != 5)
					break;
				vendor = tuple->data[1] | (tuple->data[2]<<8);
				device = tuple->data[3] | (tuple->data[4]<<8);
				dev_info(&func->dev, "Chip ID %04x:%04x\n",
					 vendor, device);
				break;
			default:
				break;
			}
			break;
		default:
			break;
		}
		tuple = tuple->next;
	}
	if (!vendor || !device) {
		error = -ENODEV;
		goto out;
	}

	sdio_claim_host(func);
	error = sdio_set_block_size(func, B43_SDIO_BLOCK_SIZE);
	if (error) {
		dev_err(&func->dev, "failed to set block size to %u bytes,"
			" error %d\n", B43_SDIO_BLOCK_SIZE, error);
		goto err_release_host;
	}
	error = sdio_enable_func(func);
	if (error) {
		dev_err(&func->dev, "failed to enable func, error %d\n", error);
		goto err_release_host;
	}
	sdio_release_host(func);

	error = ssbn_bus_sdiobus_register(&sdio->ssb, func,
					 b43_sdio_get_quirks(vendor, device));
	if (error) {
		dev_err(&func->dev, "failed to register ssb sdio bus,"
			" error %d\n", error);
		goto err_disable_func;
	}

	return 0;

err_disable_func:
	sdio_claim_host(func);
	sdio_disable_func(func);
err_release_host:
	sdio_release_host(func);
out:
	return error;
}

static void b43_sdio_remove_ssb(struct sdio_func *func, struct b43_sdio *sdio)
{
	ssbn_bus_unregister(&sdio->ssb);
	sdio_claim_host(func);
	sdio_disable_func(func);
	sdio_release_host(func);
}
#endif /* CONFIG_SSBN_SDIOHOST */

/* In the id table: which of the two backplanes the chip has */
enum b43_sdio_bus {
	B43_SDIO_SSB,
	B43_SDIO_BCMA,
};

static int b43_sdio_probe(struct sdio_func *func,
			  const struct sdio_device_id *id)
{
	struct b43_sdio *sdio;
	int err = -ENODEV;

	/*
	 * Function 1 has the backplane; 2 is for frames to a firmware. That one
	 * is only held: brcmfmac binds to it, and then drives both.
	 */
	if (id->driver_data == B43_SDIO_BCMA && func->num != 1)
		return func->num == 2 ? 0 : -ENODEV;

	sdio = devm_kzalloc(&func->dev, sizeof(*sdio), GFP_KERNEL);
	if (!sdio)
		return -ENOMEM;
	sdio->is_bcma = id->driver_data == B43_SDIO_BCMA;
	/* Before the bus: its 802.11 core is probed as it is registered */
	init_waitqueue_head(&sdio->irq_wait);
	sdio_set_drvdata(func, sdio);

#ifdef CONFIG_BCMN_HOST_SDIO
	if (sdio->is_bcma)
		err = bcmn_host_sdio_register(&sdio->bcma, func);
#endif
#ifdef CONFIG_SSBN_SDIOHOST
	if (!sdio->is_bcma)
		err = b43_sdio_probe_ssb(func, sdio);
#endif
	if (err)
		sdio_set_drvdata(func, NULL);
	return err;
}

static void b43_sdio_remove(struct sdio_func *func)
{
	struct b43_sdio *sdio = sdio_get_drvdata(func);

	if (!sdio)
		return;
#ifdef CONFIG_BCMN_HOST_SDIO
	if (sdio->is_bcma)
		bcmn_host_sdio_unregister(&sdio->bcma);
#endif
#ifdef CONFIG_SSBN_SDIOHOST
	if (!sdio->is_bcma)
		b43_sdio_remove_ssb(func, sdio);
#endif
	sdio_set_drvdata(func, NULL);
}

static const struct sdio_device_id b43_sdio_ids[] = {
#ifdef CONFIG_SSBN_SDIOHOST
	{ SDIO_DEVICE(SDIO_VENDOR_ID_BROADCOM, SDIO_DEVICE_ID_BROADCOM_NINTENDO_WII),
	  .driver_data = B43_SDIO_SSB },
	{ SDIO_DEVICE(SDIO_VENDOR_ID_CGUYS, SDIO_DEVICE_ID_CGUYS_EW_CG1102GC),
	  .driver_data = B43_SDIO_SSB },
#endif
#ifdef CONFIG_BCMN_HOST_SDIO
	{ SDIO_DEVICE(SDIO_VENDOR_ID_BROADCOM, SDIO_DEVICE_ID_BROADCOM_4330),
	  .driver_data = B43_SDIO_BCMA },
#endif
	{ },
};

static struct sdio_driver b43_sdio_driver = {
	.name		= "b43-next-sdio",
	.id_table	= b43_sdio_ids,
	.probe		= b43_sdio_probe,
	.remove		= b43_sdio_remove,
};

int b43_sdio_init(void)
{
	return sdio_register_driver(&b43_sdio_driver);
}

void b43_sdio_exit(void)
{
	sdio_unregister_driver(&b43_sdio_driver);
}
