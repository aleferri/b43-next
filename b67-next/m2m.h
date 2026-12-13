/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef B67_M2M_H_
#define B67_M2M_H_

#include <linux/types.h>

/* The registers of the M2M DMA core */
#define B67_M2M_CAPS			0x004
#define  B67_M2M_CAPS_BCM6755		0x000008C3
#define B67_M2M_INTMASK			0x008
#define B67_M2M_INTSTATUS		0x020
#define  B67_M2M_INT_RXS		0x80000000	/* RX-status engine */
#define B67_M2M_CH2_INTMASK		0x044
#define B67_M2M_CH2			0x280		/* dma64 TX and RX */
#define B67_M2M_CH3			0x2C0		/* dma64 TX and RX */
#define  B67_M2M_BURST_64		0x00080000	/* TX and RX control */

/* The second slave port of the 802.11 core in the addresses of its engines */
#define B67_M2M_D11_SP1			0x84800000

struct bcmn_device;

int b67_m2m_copy(struct bcmn_device *m2m, u32 sp1_offset, dma_addr_t src,
		 u32 len);

#endif /* B67_M2M_H_ */
