// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * The BCM4366c0's MAC, 802.11 core rev 65, from its reset to the PHY's
 * init, in the firmware's steps (test/b67_phy_ac, macup): the DMA engines
 * stopped, the clocks, the microcode on both PSMs, the tables cleared,
 * initvals, the core's init with its queue tables and DMA rings,
 * bsinitvals. Rev 65's queue tables are rev 130's
 * (b67_queue_tables()) at other registers.
 *
 * Not here: the firmware writes in shared memory 0x1824 to 0x190e its own
 * state (addresses in its RAM, "wl0:aqm"), which no host has.
 */

#include <linux/bitfield.h>
#include <linux/etherdevice.h>
#include <linux/firmware.h>
#include <linux/unaligned.h>

#include "b67.h"
#include "main.h"
#include "mac_ac.h"
#include "rx.h"

#define B67_AC_AMT_ENTRIES		128	/* Two words each */
#define B67_AC_PMQ_STA_WORDS		128

#define B67_AC_UNK_158			0x158
#define B67_AC_MACHWCAP			0x15C
#define B67_AC_PHY_UNK_3E6		0x3E6
#define B67_AC_UNK_B48			0xB48
#define B67_AC_UNK_B4A			0xB4A
#define B67_AC_RX_STATUS		0x230
#define B67_AC_INDQ_TX_STATUS		0x0B0
#define B67_AC_EXTRES_POLLS		1000
#define B67_AC_EXTRES_REQ		0x0300
#define  B67_AC_IFSCTL_UNK_4		0x0004
#define B67_AC_UNK_42C			0x42C
#define B67_AC_UNK_42E			0x42E
#define B67_AC_UNK_43A			0x43A
#define B67_AC_UNK_43C			0x43C
#define B67_AC_UNK_406			0x406

/* The queue tables, as rev 130's B67_MMIO_QT_* */
#define B67_AC_QT_UNK_542		0x542
#define B67_AC_QT_READY			0x540
#define  B67_AC_QT_READY_START		0x0005
#define  B67_AC_QT_READY_DONE		0x0004
#define B67_AC_QT_UNK_B00		0xB00
#define B67_AC_QT_SEL			0x54A
#define B67_AC_QT_COMMIT		0x548
#define  B67_AC_QT_COMMIT_SEL		0x0010
#define B67_AC_QT_UNK_54C		0x54C
#define B67_AC_QT_UNK_520		0x520
#define B67_AC_QT_UNK_54E		0x54E
#define B67_AC_QT_UNK_B04		0xB04
#define B67_AC_QT_UNK_550		0x550
#define B67_AC_QT_UNK_B30		0xB30
#define B67_AC_QT_CMD			0x530
#define  B67_AC_QT_CMD_BUSY		0x8000
#define  B67_AC_QT_CMD_ENTRY		0x0FF0
#define  B67_AC_QT_CMD_GO		0x0007
#define B67_AC_QT_CMD_COUNT		0x532
#define B67_AC_QT_CMD_FIRST		0x534
#define B67_AC_QT_CMD_LAST		0x536
#define B67_AC_QT_ENTRIES		0x2A
#define B67_AC_QT_POLLS			1000

#define B67_AC_INTRCVLAZY		0x100
#define  B67_AC_INTRCVLAZY_FC1		0x01000000
#define B67_AC_UNK_108			0x108
#define B67_AC_GEN_IRQ_TIMER1		0x00004000
#define B67_AC_CFP_REP			0x80000000
#define B67_AC_CFP_START		0x02000000
#define B67_AC_FIFO_UNK_060		0x060	/* One a FIFO, 4 bytes apart */
#define B67_AC_INDQ_UNK_0BC		0x0BC
#define B67_AC_IRQ_FIFOS		6
#define B67_AC_DMAIRQ_RX_DONE		0x00010000
#define B67_AC_PWRUP_DLY		0x6A8
#define B67_AC_UNK_69C			0x69C
#define B67_AC_UNK_800			0x800
#define B67_AC_UNK_62E			0x62E
#define B67_AC_UNK_630			0x630

/* The DMA engine of the queue B67_MMIO_INDQSEL selects */
#define B67_AC_INDQ_TX_CTL		0x080
#define B67_AC_INDQ_TX_ADDR_LO		0x088
#define B67_AC_INDQ_TX_ADDR_HI		0x08C
#define B67_AC_INDQ_AQM_CTL		0x0A0
#define B67_AC_INDQ_AQM_PTR		0x0A4
#define B67_AC_INDQ_AQM_ADDR_LO		0x0A8
#define B67_AC_INDQ_AQM_ADDR_HI		0x0AC
#define B67_AC_INDQ_AQM_STATUS		0x0B4
#define  B67_AC_DMA_CTL			0x07740300
#define  B67_AC_DMA_CTL_ON		0x00000801

/* The receive FIFOs' engines, 0x40 apart */
#define B67_AC_RX_CTL			0x220
#define B67_AC_RX_PTR			0x224
#define B67_AC_RX_ADDR_LO		0x228
#define B67_AC_RX_ADDR_HI		0x22C
#define B67_AC_RX_STRIDE		0x40

/* Shared memory */
#define B67_AC_SH_MACHWCAP		0x00C0	/* Two halfwords */
#define B67_AC_SH_UNK_092		0x0092
#define B67_AC_SH_UNK_036		0x0036
#define B67_AC_SH_UNK_038		0x0038
#define B67_AC_SH_UNK_107C		0x107C
#define B67_AC_SH_UNK_107E		0x107E
#define B67_AC_SHX_UNK_016		0x0016

/*
 * The queue table entries before the commands: the selector, then the
 * values of 0x054c, 0x0520, 0x054e and 0x0b00 (0: not written). Inference:
 * 0x054a, whose value the captures lack, is the selector, as rev 130 writes
 * B67_MMIO_QT_SEL first.
 */
static const struct b67_ac_qt_entry {
	u8 sel;
	u16 unk_54c, unk_520, unk_54e, unk_b00;
} b67_ac_qt_entries[] = {
	{ 0x7, 0x002a, 0x002a, 0x302a, 0 },
	{ 0x0, 0x0020, 0x0001, 0x1002, 0 },
	{ 0x1, 0x0020, 0x0001, 0x1002, 0 },
	{ 0x2, 0x0020, 0x0001, 0x1002, 0 },
	{ 0x3, 0x0020, 0x0001, 0x1002, 0 },
	{ 0x4, 0x0020, 0x0001, 0x1002, 0 },
	{ 0x5, 0x0000, 0x0001, 0x1002, 0 },
	{ 0x6, 0x0043, 0x0001, 0x1002, 0x0040 },
	{ 0x8, 0x0023, 0x0001, 0x1002, 0x0020 },
};

/* The FIFOs with a transmit engine and an AQM one */
static const u8 b67_ac_tx_fifos[B67_AC_TX_FIFOS] = {
	0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19,
};

/* The control of each receive FIFO's engine: FIFO 0 also bit 9 */
static const u32 b67_ac_rx_ctl[B67_AC_RX_FIFOS] = {
	0x076c0a61, 0x076c0861, 0x076c0861,
};

/* Every FIFO's engines stopped: transmit, AQM and receive 0 */
static void b67_ac_dma_reset(struct b67_wl *wl)
{
	unsigned int i;

	for (i = 0; i < B67_AC_TX_FIFOS; i++) {
		b67_write32(wl, B67_MMIO_INDQSEL, b67_ac_tx_fifos[i]);
		b67_write32(wl, B67_AC_INDQ_TX_CTL, 0);
		b67_write32(wl, B67_MMIO_INDQSEL, b67_ac_tx_fifos[i]);
		b67_write32(wl, B67_AC_INDQ_AQM_CTL, 0);
		b67_read32(wl, B67_AC_INDQ_TX_STATUS);
	}
	b67_write32(wl, B67_AC_RX_CTL, 0);
	b67_read32(wl, B67_AC_RX_STATUS);
}

/* The PSMs held, with the IHR on */
static void b67_ac_mac_hold(struct b67_wl *wl)
{
	b67_write32(wl, B67_MMIO_MACCTL, B67_MACCTL_IHR_ENABLED);
	b67_write16(wl, B67_AC_UNK_B48, 0x0002);
	b67_write16(wl, B67_AC_UNK_B4A, 0x4000);
	b67_write32(wl, B67_MMIO_MACCTL,
		    B67_MACCTL_AWAKE | B67_MACCTL_IHR_ENABLED);
}

/*
 * The main PSM suspended and enabled again around a calibration or a
 * switch, as the firmware: MACCTL's AWAKE stays on (rev 130's
 * b67_mac_resume() clears it without frames to send)
 */
int b67_ac_mac_suspend(struct b67_wl *wl)
{
	B67_PHY_AC_REQUIRE_RET(wl, B67_PHY_AC_STATE_MAC_EN, 0, -EIO);
	b67_maskset32(wl, B67_MMIO_MACCTL, ~B67_MACCTL_ENABLED, 0);
	wl->ac.status &= ~B67_PHY_AC_STATE_MAC_EN;
	return b67_wait_suspended(wl, B67_MMIO_GEN_IRQ_REASON, "PSM");
}

void b67_ac_mac_resume(struct b67_wl *wl)
{
	B67_PHY_AC_REQUIRE(wl, B67_PHY_AC_STATE_RUNNING,
			   B67_PHY_AC_STATE_MAC_EN);
	b67_maskset32(wl, B67_MMIO_MACCTL, ~0, B67_MACCTL_ENABLED);
	wl->ac.status |= B67_PHY_AC_STATE_MAC_EN;
	b67_write32(wl, B67_MMIO_GEN_IRQ_REASON, B67_IRQ_MAC_SUSPENDED);
	b67_read32(wl, B67_MMIO_MACCTL);
	b67_read32(wl, B67_MMIO_GEN_IRQ_REASON);
}

/* For the down: the DMA engines stopped and the PSMs held, as at the up */
void b67_ac_mac_stop(struct b67_wl *wl)
{
	wl->ac.status &= ~(B67_PHY_AC_STATE_RUNNING | B67_PHY_AC_STATE_MAC_EN);
	b67_ac_dma_reset(wl);
	b67_ac_mac_hold(wl);
	b67_write32(wl, B67_MMIO_PSMX_MACCTL, B67_MACCTL_IHR_ENABLED);
}

/*
 * The HT clock forced and the core's external resources requested, until
 * they are all up: the clock control and status, read once more
 */
static int b67_ac_extres(struct b67_wl *wl, u32 *clk)
{
	unsigned int i;
	u32 v;

	b67_ac_mac_hold(wl);
	b67_write32(wl, B67_MMIO_PSMX_MACCTL, B67_MACCTL_IHR_ENABLED);
	v = bcmn_read32(wl->core, BCMN_CLKCTLST);
	bcmn_write32(wl->core, BCMN_CLKCTLST, v | BCMN_CLKCTLST_FORCEHT);
	bcmn_read32(wl->core, BCMN_CLKCTLST);
	b67_write16(wl, B67_AC_PHY_UNK_3E6, 0);
	v = bcmn_read32(wl->core, BCMN_CLKCTLST);
	bcmn_write32(wl->core, BCMN_CLKCTLST, v | B67_AC_EXTRES_REQ);
	bcmn_read32(wl->core, BCMN_CLKCTLST);
	for (i = 0; i < B67_AC_EXTRES_POLLS; i++) {
		v = bcmn_read32(wl->core, BCMN_CLKCTLST);
		if ((v & BCMN_CLKCTLST_EXTRESST) == BCMN_CLKCTLST_EXTRESST) {
			*clk = bcmn_read32(wl->core, BCMN_CLKCTLST);
			return 0;
		}
	}
	dev_err(&wl->core->dev, "external resources not up: 0x%08x\n", v);
	return -ETIMEDOUT;
}

/*
 * The core's reset before the microcode's upload, as the firmware's: the
 * DMA engines stopped twice, each time with the clocks and the external
 * resources up, then the request dropped and the main PSM to jump to 0
 */
int b67_ac_mac_reset(struct b67_wl *wl)
{
	u32 clk;
	int err;

	B67_PHY_AC_REQUIRE_RET(wl, B67_PHY_AC_STATE_CLOCKED,
			       B67_PHY_AC_STATE_MAC_EN, -EIO);
	wl->ac.status &= ~B67_PHY_AC_STATE_RUNNING;
	b67_write16(wl, B67_AC_PHY_UNK_3E6, 0x00f4);
	clk = bcmn_read32(wl->core, BCMN_CLKCTLST);
	bcmn_write32(wl->core, BCMN_CLKCTLST, clk | BCMN_CLKCTLST_FORCEHT);
	bcmn_read32(wl->core, BCMN_CLKCTLST);
	b67_ac_mac_hold(wl);
	b67_read32(wl, B67_AC_UNK_158);
	b67_ac_dma_reset(wl);
	err = b67_ac_extres(wl, &clk);
	if (err)
		return err;
	b67_read32(wl, B67_MMIO_MACCTL);
	b67_ac_dma_reset(wl);
	err = b67_ac_extres(wl, &clk);
	if (err)
		return err;
	bcmn_write32(wl->core, BCMN_CLKCTLST, clk & ~B67_AC_EXTRES_REQ);
	bcmn_read32(wl->core, BCMN_CLKCTLST);
	b67_write32(wl, B67_MMIO_GEN_IRQ_MASK, 0);
	b67_read32(wl, B67_MMIO_GEN_IRQ_MASK);
	b67_write32(wl, B67_MMIO_MACCTL, B67_MACCTL_AWAKE |
		    B67_MACCTL_IHR_ENABLED | B67_MACCTL_PSM_JMP0);
	return 0;
}

/*
 * Both PSMs from where the upload left them, the main one first, each
 * ready when it reports itself suspended, which is read once more: rev
 * 130's b67_psm_start() without the jump to 0
 */
static int b67_ac_psm_start(struct b67_wl *wl)
{
	int err;

	b67_write32(wl, B67_MMIO_GEN_IRQ_REASON, ~0);
	b67_write32(wl, B67_MMIO_MACCTL, B67_MACCTL_AWAKE | B67_MACCTL_INFRA |
		    B67_MACCTL_IHR_ENABLED | B67_MACCTL_PSM_RUN);
	err = b67_wait_suspended(wl, B67_MMIO_GEN_IRQ_REASON, "PSM");
	if (err)
		return err;
	b67_read32(wl, B67_MMIO_GEN_IRQ_REASON);

	b67_write32(wl, B67_MMIO_PSMX_IRQ_REASON, ~0);
	b67_write32(wl, B67_MMIO_PSMX_MACCTL,
		    B67_MACCTL_IHR_ENABLED | B67_MACCTL_PSM_RUN);
	err = b67_wait_suspended(wl, B67_MMIO_PSMX_IRQ_REASON, "PSM-X");
	if (!err)
		b67_read32(wl, B67_MMIO_PSMX_IRQ_REASON);
	return err;
}

static void b67_ac_clear_tables(struct b67_wl *wl)
{
	unsigned int i;

	for (i = 0; i < B67_AC_AMT_ENTRIES; i++) {
		b67_shm_read32(wl, B67_SHM_RCMTA, i * 2);
		b67_shm_read32(wl, B67_SHM_RCMTA, i * 2 + 1);
		b67_shm_write32(wl, B67_SHM_RCMTA, i * 2, 0);
		b67_shm_write32(wl, B67_SHM_RCMTA, i * 2 + 1, 0);
	}
	b67_shm_control_word(wl, B67_SHM_PMQ_STA | B67_SHM_AUTOINC_RW, 0);
	b67_read32(wl, B67_MMIO_SHM_CONTROL);
	for (i = 0; i < B67_AC_PMQ_STA_WORDS; i++)
		b67_write32(wl, B67_MMIO_SHM_DATA, 0);
}

/* Until @val, then once more */
static int b67_ac_poll16(struct b67_wl *wl, u16 reg, u16 mask, u16 val)
{
	unsigned int i;

	for (i = 0; i < B67_AC_QT_POLLS; i++) {
		if ((b67_read16(wl, reg) & mask) == val) {
			b67_read16(wl, reg);
			return 0;
		}
	}
	dev_err(&wl->core->dev, "0x%03x not 0x%04x\n", reg, val);
	return -ETIMEDOUT;
}

static int b67_ac_queue_tables(struct b67_wl *wl)
{
	unsigned int i;
	int err;

	b67_write16(wl, B67_AC_QT_UNK_542, 0x0300);
	b67_write16(wl, B67_AC_QT_READY, B67_AC_QT_READY_START);
	err = b67_ac_poll16(wl, B67_AC_QT_READY, 0xFFFF,
			    B67_AC_QT_READY_DONE);
	if (err)
		return err;

	for (i = 0; i < ARRAY_SIZE(b67_ac_qt_entries); i++) {
		const struct b67_ac_qt_entry *e = &b67_ac_qt_entries[i];

		if (e->unk_b00)
			b67_write16(wl, B67_AC_QT_UNK_B00, e->unk_b00);
		b67_write16(wl, B67_AC_QT_SEL, e->sel);
		b67_write16(wl, B67_AC_QT_UNK_54C, e->unk_54c);
		b67_write16(wl, B67_AC_QT_UNK_520, e->unk_520);
		b67_write16(wl, B67_AC_QT_UNK_54E, e->unk_54e);
		b67_write16(wl, B67_AC_QT_UNK_B04, 8);
		b67_write16(wl, B67_AC_QT_UNK_550, 0x740c);
		b67_write16(wl, B67_AC_QT_COMMIT,
			    B67_AC_QT_COMMIT_SEL | e->sel);
		if (!i) {
			b67_read16(wl, B67_AC_QT_UNK_B30);
			b67_read16(wl, B67_AC_QT_UNK_B30);
		}
	}

	for (i = 0; i < B67_AC_QT_ENTRIES; i++) {
		b67_write16(wl, B67_AC_QT_CMD_FIRST, i);
		b67_write16(wl, B67_AC_QT_CMD_LAST,
			    min_t(unsigned int, i + 2, B67_AC_QT_ENTRIES - 1));
		b67_write16(wl, B67_AC_QT_CMD_COUNT,
			    min_t(unsigned int, 3, B67_AC_QT_ENTRIES - i));
		b67_write16(wl, B67_AC_QT_CMD, B67_AC_QT_CMD_BUSY |
			    FIELD_PREP(B67_AC_QT_CMD_ENTRY, i) |
			    B67_AC_QT_CMD_GO);
		err = b67_ac_poll16(wl, B67_AC_QT_CMD, B67_AC_QT_CMD_BUSY, 0);
		if (err)
			return err;
	}
	return 0;
}

static void b67_ac_dma_on(struct b67_wl *wl, u16 ctl)
{
	b67_write32(wl, ctl, b67_read32(wl, ctl) | B67_AC_DMA_CTL_ON);
}

/* Each FIFO's transmit ring, then its AQM ring, empty, then receive's */
static void b67_ac_dma_rings(struct b67_wl *wl,
			     const struct b67_ac_rings *rings)
{
	unsigned int i;

	for (i = 0; i < B67_AC_TX_FIFOS; i++) {
		b67_write32(wl, B67_MMIO_INDQSEL, b67_ac_tx_fifos[i]);
		b67_read32(wl, B67_AC_INDQ_TX_CTL);
		b67_write32(wl, B67_AC_INDQ_TX_CTL, B67_AC_DMA_CTL);
		b67_write32(wl, B67_AC_INDQ_TX_ADDR_LO,
			    lower_32_bits(rings->tx[i]));
		b67_write32(wl, B67_AC_INDQ_TX_ADDR_HI,
			    upper_32_bits(rings->tx[i]));
		b67_ac_dma_on(wl, B67_AC_INDQ_TX_CTL);
	}
	b67_write16(wl, B67_AC_UNK_800, 1);

	for (i = 0; i < B67_AC_TX_FIFOS; i++) {
		b67_write32(wl, B67_MMIO_INDQSEL, b67_ac_tx_fifos[i]);
		b67_read32(wl, B67_AC_INDQ_AQM_CTL);
		b67_write32(wl, B67_AC_INDQ_AQM_CTL, B67_AC_DMA_CTL);
		b67_write32(wl, B67_AC_INDQ_AQM_ADDR_LO,
			    lower_32_bits(rings->aqm[i]));
		b67_write32(wl, B67_AC_INDQ_AQM_ADDR_HI,
			    upper_32_bits(rings->aqm[i]));
		b67_write32(wl, B67_AC_INDQ_AQM_PTR,
			    b67_read32(wl, B67_AC_INDQ_AQM_ADDR_LO) & 0xFFFF);
		b67_read32(wl, B67_AC_INDQ_AQM_STATUS);
		b67_ac_dma_on(wl, B67_AC_INDQ_AQM_CTL);
	}

	for (i = 0; i < B67_AC_RX_FIFOS; i++) {
		u16 base = i * B67_AC_RX_STRIDE;

		b67_write32(wl, B67_MMIO_INDQSEL, i);
		b67_write32(wl, B67_AC_RX_ADDR_LO + base,
			    lower_32_bits(rings->rx[i]));
		b67_write32(wl, B67_AC_RX_ADDR_HI + base,
			    upper_32_bits(rings->rx[i]));
		b67_read32(wl, B67_AC_RX_CTL + base);
		b67_write32(wl, B67_AC_RX_CTL + base, b67_ac_rx_ctl[i]);
		b67_write32(wl, B67_AC_RX_PTR + base,
			    lower_32_bits(rings->rx_last[i]));
	}
}

static int b67_ac_coreinit(struct b67_wl *wl, u32 keep,
			   const struct b67_ac_rings *rings)
{
	u32 hwcap = b67_read32(wl, B67_AC_MACHWCAP);
	unsigned int i;
	int err;

	b67_write16(wl, B67_AC_UNK_42C, 0x0000);
	b67_write16(wl, B67_AC_UNK_42E, 0x3fff);
	b67_write16(wl, B67_AC_UNK_43A, 0x4000);
	b67_write16(wl, B67_AC_UNK_43C, 0x7fff);
	b67_write16(wl, B67_AC_UNK_406, 0x0101);
	b67_write16(wl, B67_AC_UNK_406, 0x0001);
	err = b67_ac_queue_tables(wl);
	if (err)
		return err;

	b67_shm_write16(wl, B67_SHM_SHARED, B67_SHM_SH_MAXBFRAMES, 8);
	b67_shm_write16(wl, B67_SHM_SHARED, B67_SHM_SH_ANTSWAP, 10);
	b67_write32(wl, B67_AC_INTRCVLAZY, B67_AC_INTRCVLAZY_FC1);
	b67_write32(wl, B67_AC_UNK_108, B67_AC_INTRCVLAZY_FC1);
	b67_write32(wl, B67_MMIO_MACCTL, B67_MACCTL_DISCPMQ | B67_MACCTL_AWAKE |
		    B67_MACCTL_INFRA | B67_MACCTL_IHR_ENABLED | B67_MACCTL_PSM_RUN);
	b67_write32(wl, B67_MMIO_TSF_CFP_REP, B67_AC_CFP_REP);
	b67_write32(wl, B67_MMIO_TSF_CFP_START, B67_AC_CFP_START);
	b67_write32(wl, B67_MMIO_GEN_IRQ_REASON, B67_AC_GEN_IRQ_TIMER1);
	for (i = 0; i < B67_AC_IRQ_FIFOS; i++) {
		b67_write32(wl, B67_MMIO_DMA0_IRQ_MASK + i * 8, 0);
		b67_write32(wl, B67_AC_FIFO_UNK_060 + i * 4, 0);
		b67_write32(wl, B67_MMIO_INDQSEL, i);
		b67_write32(wl, B67_AC_INDQ_UNK_0BC, 0);
	}
	b67_write32(wl, B67_MMIO_DMA0_IRQ_MASK, B67_AC_DMAIRQ_RX_DONE);
	b67_write32(wl, B67_MMIO_DMA0_IRQ_MASK + 2 * 8, B67_AC_DMAIRQ_RX_DONE);
	b67_write16(wl, B67_AC_PWRUP_DLY, 0x00c6);

	b67_shm_write16(wl, B67_SHM_SHARED, B67_SHM_SH_WLCOREREV,
			wl->chip->core_rev | wl->chip->core_minor << 12);
	b67_shm_write16(wl, B67_SHM_SHARED, B67_AC_SH_MACHWCAP,
			lower_16_bits(hwcap));
	b67_shm_write16(wl, B67_SHM_SHARED, B67_AC_SH_MACHWCAP + 2,
			upper_16_bits(hwcap));
	b67_shm_write16(wl, B67_SHM_SCRATCH, B67_SHM_SC_SRLIMIT, 7);
	b67_shm_write16(wl, B67_SHM_SCRATCH, B67_SHM_SC_LRLIMIT, 6);
	b67_shm_write_halves(wl, B67_SHM_SCRATCH, B67_SHM_SC_KEEP, keep);
	b67_shm_write16(wl, B67_SHM_SHARED, B67_SHM_SH_SFFBLIM, 3);
	b67_shm_write16(wl, B67_SHM_SHARED, B67_SHM_SH_LFFBLIM, 2);
	b67_write16(wl, B67_MMIO_IFSCTL, b67_read16(wl, B67_MMIO_IFSCTL));
	b67_write16(wl, B67_AC_UNK_69C, 1);

	b67_ac_dma_rings(wl, rings);
	b67_write16(wl, B67_AC_UNK_62E, 0x5114);
	b67_write16(wl, B67_AC_UNK_630, 0x0005);
	for (i = 0; i < ETH_ALEN / 2; i++)
		b67_shm_write16(wl, B67_SHM_SHARED, B67_SHM_SH_MACADDR + i * 2,
				get_unaligned_le16(wl->addr + i * 2));
	b67_shm_read16(wl, B67_SHM_SHARED, B67_AC_SH_UNK_092);
	b67_shm_read16(wl, B67_SHM_SHARED, B67_AC_SH_UNK_036);
	b67_shm_read16(wl, B67_SHM_SHARED, B67_AC_SH_UNK_038);
	b67_shm_read16(wl, B67_SHM_SHARED, B67_AC_SH_UNK_107E);
	b67_shm_read16(wl, B67_SHM_SHARED, B67_AC_SH_UNK_107C);
	b67_shm_read16(wl, B67_SHM_SHARED, B67_AC_SH_UNK_107E);
	b67_read16(wl, B67_MMIO_PHY_VER);

	b67_shm_write16(wl, B67_SHM_SHARED, B67_SHM_SH_HOSTF1, 0x0100);
	b67_shm_write16(wl, B67_SHM_SHARED, B67_SHM_SH_HOSTF2, 0x2020);
	b67_shm_write16(wl, B67_SHM_SHARED, B67_SHM_SH_HOSTF3, 0x0800);
	b67_shm_write16(wl, B67_SHM_SHARED, B67_SHM_SH_HOSTF4, 0x0060);
	b67_shm_write16(wl, B67_SHM_SHARED, B67_SHM_SH_HOSTF5, 0x8088);
	b67_shmx_write16(wl, B67_AC_SHX_UNK_016, 0);
	return 0;
}

/* With the microcode uploaded: both PSMs and the core's init */
int b67_ac_mac_coreinit(struct b67_wl *wl, const struct b67_ac_rings *rings)
{
	u32 keep;
	int err;

	B67_PHY_AC_REQUIRE_RET(wl, B67_PHY_AC_STATE_CLOCKED,
			       B67_PHY_AC_STATE_UCODE | B67_PHY_AC_STATE_MAC_EN,
			       -EIO);
	err = b67_ac_psm_start(wl);
	if (err)
		return err;

	b67_ac_clear_tables(wl);
	keep = b67_shm_read_halves(wl, B67_SHM_SCRATCH, B67_SHM_SC_KEEP);
	b67_write_initvals_rev(wl, wl->fw[B67_FW_INITVALS],
			       B67_SHM_SH_WLCOREREV);
	b67_write_initvals_rev(wl, wl->fw[B67_FW_INITVALSX],
			       B67_SHM_SH_X_WLCOREREV);
	err = b67_ac_coreinit(wl, keep, rings);
	if (err)
		return err;
	b67_write_bsinitvals(wl, wl->fw[B67_FW_BSINITVALS]);
	wl->ac.status |= B67_PHY_AC_STATE_UCODE;
	return 0;
}

/*
 * After the PHY's init: interframe space bit 2 on, then each PSM's MAC
 * enabled and its suspension acknowledged, read back; 0x3dc as rev 130's
 * (b67_mac_enable())
 */
void b67_ac_mac_enable(struct b67_wl *wl)
{
	B67_PHY_AC_REQUIRE(wl, B67_PHY_AC_STATE_RUNNING,
			   B67_PHY_AC_STATE_MAC_EN);
	wl->ac.status |= B67_PHY_AC_STATE_MAC_EN;
	b67_write16(wl, B67_MMIO_IFSCTL,
		    b67_read16(wl, B67_MMIO_IFSCTL) | B67_AC_IFSCTL_UNK_4);
	b67_write32(wl, B67_MMIO_MACCTL,
		    b67_read32(wl, B67_MMIO_MACCTL) | B67_MACCTL_ENABLED);
	b67_write32(wl, B67_MMIO_GEN_IRQ_REASON, B67_IRQ_MAC_SUSPENDED);
	b67_read32(wl, B67_MMIO_MACCTL);
	b67_read32(wl, B67_MMIO_GEN_IRQ_REASON);
	b67_write32(wl, B67_MMIO_PSMX_MACCTL,
		    b67_read32(wl, B67_MMIO_PSMX_MACCTL) | B67_MACCTL_ENABLED);
	b67_write32(wl, B67_MMIO_PSMX_IRQ_REASON, B67_IRQ_MAC_SUSPENDED);
	b67_read32(wl, B67_MMIO_PSMX_MACCTL);
	b67_read32(wl, B67_MMIO_PSMX_IRQ_REASON);
	b67_read32(wl, B67_MMIO_MACCTL);
	b67_write32(wl, B67_MMIO_UNK_3DC, 10000000);
}

/* The core's reset, the microcode on both PSMs and the core's init */
int b67_ac_firmware(struct b67_wl *wl, const struct b67_ac_rings *rings)
{
	int err;

	err = b67_ac_mac_reset(wl);
	if (!err)
		err = b67_upload_ucode(wl, B67_SHM_UCODE,
				       wl->fw[B67_FW_UCODE]);
	if (!err)
		err = b67_upload_ucode(wl, B67_SHM_UCODE_X,
				       wl->fw[B67_FW_UCODEX]);
	return err ? err : b67_ac_mac_coreinit(wl, rings);
}
