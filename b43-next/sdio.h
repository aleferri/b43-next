/* SPDX-License-Identifier: GPL-2.0 */
#ifndef B43_SDIO_H_
#define B43_SDIO_H_

#include <linux/wait.h>
#include <bcma-next/bcmn.h>
#include <ssb-next/ssbn.h>

struct b43_wldev;


#ifdef CONFIG_B43_NEXT_SDIO

struct b43_sdio {
	union {
		struct ssbn_bus ssb;
		struct bcmn_bus bcma;
	};
	bool is_bcma;
	void *irq_handler_opaque;
	void (*irq_handler)(struct b43_wldev *dev);
	/* The handler runs, which it does without the host claimed */
	bool irq_running;
	wait_queue_head_t irq_wait;
};

int b43_sdio_request_irq(struct b43_wldev *dev,
			 void (*handler)(struct b43_wldev *dev));
void b43_sdio_free_irq(struct b43_wldev *dev);

int b43_sdio_init(void);
void b43_sdio_exit(void);


#else /* CONFIG_B43_NEXT_SDIO */


static inline int b43_sdio_request_irq(struct b43_wldev *dev,
			 void (*handler)(struct b43_wldev *dev))
{
	return -ENODEV;
}
static inline void b43_sdio_free_irq(struct b43_wldev *dev)
{
}
static inline int b43_sdio_init(void)
{
	return 0;
}
static inline void b43_sdio_exit(void)
{
}

#endif /* CONFIG_B43_NEXT_SDIO */
#endif /* B43_SDIO_H_ */
