// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Broadcom 802.11ax wireless driver
 * The M2M DMA core of the 802.11ax SoCs
 *
 * Its channel 2 copies from system memory into the second slave port of the
 * 802.11 core it belongs to. It is a dma64 engine of which no ring is used: the
 * driver writes both addresses and starts each copy by hand.
 */

#include <linux/iopoll.h>
#include <linux/kernel.h>

#include "b67.h"
#include "dma.h"
#include "m2m.h"

/* In the transmit index of channel 2, with the length */
#define B67_M2M_COPY_BUSY		0x80000000
#define B67_M2M_COPY_UNK_4000		0x00004000	/* Set for every copy */

#define B67_M2M_COPY_TIMEOUT_US		1000

static int b67_m2m_wait(struct bcmn_device *m2m)
{
	u32 val;
	int err;

	err = read_poll_timeout_atomic(bcmn_read32, val,
				       !(val & B67_M2M_COPY_BUSY), 1,
				       B67_M2M_COPY_TIMEOUT_US, false, m2m,
				       B67_M2M_CH2 + B67_DMA64_TXINDEX);
	if (err)
		dev_err(&m2m->dev, "M2M copy not done: 0x%08x\n", val);
	return err;
}

/* To offset sp1_offset of the second slave port; has ended on return */
int b67_m2m_copy(struct bcmn_device *m2m, u32 sp1_offset, dma_addr_t src,
		 u32 len)
{
	int err;

	err = b67_m2m_wait(m2m);
	if (err)
		return err;
	bcmn_write32(m2m, B67_M2M_CH2 + B67_DMA64_RXRINGLO,
		     B67_M2M_D11_SP1 + sp1_offset);
	bcmn_write32(m2m, B67_M2M_CH2 + B67_DMA64_TXRINGLO,
		     lower_32_bits(src));
	bcmn_write32(m2m, B67_M2M_CH2 + B67_DMA64_TXINDEX,
		     B67_M2M_COPY_BUSY | B67_M2M_COPY_UNK_4000 | len);
	return b67_m2m_wait(m2m);
}
