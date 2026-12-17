// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * The microcode's load, the PSMs' start and the initvals, which the 802.11
 * cores of every chip of b67 share.
 */

#include <linux/firmware.h>
#include <linux/iopoll.h>
#include <linux/unaligned.h>

#include "b67.h"
#include "main.h"

#define B67_PSM_TIMEOUT_US		20000
#define B67_SUSPEND_TIMEOUT_US		83000	/* Outlasts a frame at 1 Mbit/s */

/* @count records of an initvals file from @iv (b67_iv_ok()), each to its MMIO offset */
void b67_write_initvals(struct b67_wl *wl, const struct b67_iv *iv,
			u32 count)
{
	u16 offset;

	BUILD_BUG_ON(sizeof(struct b67_iv) != 6);
	for (; count; count--) {
		offset = be16_to_cpu(iv->offset_size);
		if (offset & B67_IV_32BIT) {
			b67_write32(wl, offset & B67_IV_OFFSET_MASK,
				    get_unaligned_be32(&iv->data.d32));
			iv = (const void *)((const u8 *)iv + sizeof(__be16) +
					    sizeof(__be32));
		} else {
			b67_write16(wl, offset & B67_IV_OFFSET_MASK,
				    be16_to_cpu(iv->data.d16));
			iv = (const void *)((const u8 *)iv + sizeof(__be16) +
					    sizeof(__be16));
		}
	}
}

/*
 * Shared memory access, by the words that will hold the microcode revision.
 * They keep what an earlier run left there: clear them, as b43 clears the
 * shared memory before an upload, so that what is read later comes from
 * this microcode.
 */
int b67_shm_test(struct b67_wl *wl)
{
	static const u16 pattern[][2] = { { 0x55AA, 0xAA55 }, { 0xAA55, 0x55AA } };
	u16 rev, patch, lo, hi;
	unsigned int i;

	rev = b67_shm_read16(wl, B67_SHM_SHARED, B67_SHM_SH_UCODEREV);
	patch = b67_shm_read16(wl, B67_SHM_SHARED, B67_SHM_SH_UCODEPATCH);
	for (i = 0; i < ARRAY_SIZE(pattern); i++) {
		b67_shm_write16(wl, B67_SHM_SHARED, B67_SHM_SH_UCODEREV,
				pattern[i][0]);
		b67_shm_write16(wl, B67_SHM_SHARED, B67_SHM_SH_UCODEPATCH,
				pattern[i][1]);
		lo = b67_shm_read16(wl, B67_SHM_SHARED, B67_SHM_SH_UCODEREV);
		hi = b67_shm_read16(wl, B67_SHM_SHARED, B67_SHM_SH_UCODEPATCH);
		if (lo != pattern[i][0] || hi != pattern[i][1]) {
			dev_err(&wl->core->dev, "SHM wrote 0x%04x/0x%04x, read 0x%04x/0x%04x\n",
				pattern[i][0], pattern[i][1], lo, hi);
			return -EIO;
		}
	}
	b67_shm_write16(wl, B67_SHM_SHARED, B67_SHM_SH_UCODEREV, 0);
	b67_shm_write16(wl, B67_SHM_SHARED, B67_SHM_SH_UCODEPATCH, 0);
	dev_info(&wl->core->dev, "SHM access good; it held microcode %u.%u\n",
		 rev, patch);
	return 0;
}

/* A microcode image, through the object window in one auto-increment run. */
int b67_upload_ucode(struct b67_wl *wl, u16 routing,
		     const struct firmware *fw)
{
	const __be32 *data;
	u32 control, tmp;
	size_t i, len;

	data = (const __be32 *)(fw->data + sizeof(struct b67_fw_header));
	len = (fw->size - sizeof(struct b67_fw_header)) / sizeof(__be32);
	control = (u32)(routing | B67_SHM_AUTOINC_RW) << 16;

	b67_write32(wl, B67_MMIO_SHM_CONTROL, control);
	tmp = b67_read32(wl, B67_MMIO_SHM_CONTROL);
	if (tmp != control) {
		dev_err(&wl->core->dev, "object window control 0x%08x reads 0x%08x\n",
			control, tmp);
		return -EIO;
	}
	for (i = 0; i < len; i++)
		b67_write32(wl, B67_MMIO_SHM_DATA, be32_to_cpu(data[i]));
	return 0;
}

int b67_wait_suspended(struct b67_wl *wl, u16 reason, const char *psm)
{
	u32 tmp;
	int err;

	err = read_poll_timeout(b67_read32, tmp, tmp & B67_IRQ_MAC_SUSPENDED,
				10, B67_SUSPEND_TIMEOUT_US, false,
				wl, reason);
	if (err)
		dev_err(&wl->core->dev, "%s not suspended: status 0x%08x\n",
			psm, tmp);
	return err;
}

/* After WAKE is set, the microcode may still be leaving its sleep */
int b67_wait_awake(struct b67_wl *wl)
{
	u16 stat;
	int err;

	err = read_poll_timeout(b67_shm_read16, stat,
				stat != B67_SHM_SH_UCODESTAT_SLEEP, 10,
				B67_PSM_TIMEOUT_US, false, wl,
				B67_SHM_SHARED, B67_SHM_SH_UCODESTAT);
	if (err)
		dev_err(&wl->core->dev, "microcode still asleep\n");
	return err;
}

/*
 * Both PSMs from address 0, the main one first. Each is ready when it
 * reports itself suspended; the bit is not acked until the MAC is enabled.
 */
int b67_psm_start(struct b67_wl *wl)
{
	u32 macctl = B67_MACCTL_AWAKE | B67_MACCTL_INFRA |
		     B67_MACCTL_IHR_ENABLED | B67_MACCTL_PSM_RUN;
	int err;

	b67_write32(wl, B67_MMIO_GEN_IRQ_REASON, ~0);
	b67_write32(wl, B67_MMIO_MACCTL, macctl | B67_MACCTL_PSM_JMP0);
	b67_write32(wl, B67_MMIO_MACCTL, macctl);
	err = b67_wait_suspended(wl, B67_MMIO_GEN_IRQ_REASON, "PSM");
	if (err)
		return err;

	b67_write32(wl, B67_MMIO_PSMX_IRQ_REASON, ~0);
	b67_write32(wl, B67_MMIO_PSMX_MACCTL,
		    B67_MACCTL_IHR_ENABLED | B67_MACCTL_PSM_RUN);
	return b67_wait_suspended(wl, B67_MMIO_PSMX_IRQ_REASON, "PSM-X");
}

/* A 32-bit word of a memory other than the shared one, by 16-bit halves */
u32 b67_shm_read_halves(struct b67_wl *wl, u16 routing, u16 index)
{
	u32 val = b67_shm_read16(wl, routing, index);

	b67_shm_control_word(wl, routing, index);
	return val | (u32)b67_read16(wl, B67_MMIO_SHM_DATA_UNALIGNED) << 16;
}

void b67_shm_write_halves(struct b67_wl *wl, u16 routing, u16 index,
			  u32 val)
{
	b67_shm_write16(wl, routing, index, val & 0xFFFF);
	b67_shm_control_word(wl, routing, index);
	b67_write16(wl, B67_MMIO_SHM_DATA_UNALIGNED, val >> 16);
}

/*
 * The first two records of initvals and initvalsx write the shared memory
 * word that holds the core revision halfword, through the object window
 * (b67_iv_rev_check()). The microcode gets that halfword with bit 12 clear;
 * the driver writes it whole after initvals.
 */
void b67_write_initvals_rev(struct b67_wl *wl, const struct firmware *fw,
			    u16 rev_offset)
{
	const size_t hdr_len = sizeof(struct b67_fw_header);
	const size_t rec_len = sizeof(__be16) + sizeof(__be32);
	const struct b67_fw_header *hdr = (const void *)fw->data;
	const struct b67_iv *ctl_iv = (const void *)(fw->data + hdr_len);
	const struct b67_iv *data_iv = (const void *)(fw->data + hdr_len +
						      rec_len);
	u32 control = get_unaligned_be32(&ctl_iv->data.d32);
	u32 value = get_unaligned_be32(&data_iv->data.d32);
	u16 word = (control & 0xFFFF) * 4;
	/* The halfword is the word's low half or its high one */
	u32 clear = rev_offset == word ? BIT(12) : BIT(12 + 16);

	b67_write32(wl, B67_MMIO_SHM_CONTROL, control);
	b67_write32(wl, B67_MMIO_SHM_DATA, value & ~clear);
	b67_write_initvals(wl, (const void *)(fw->data + hdr_len + 2 * rec_len),
			   be32_to_cpu(hdr->size) - 2);
}

void b67_write_bsinitvals(struct b67_wl *wl, const struct firmware *fw)
{
	const struct b67_fw_header *hdr = (const void *)fw->data;
	const size_t hdr_len = sizeof(struct b67_fw_header);

	b67_write_initvals(wl, (const void *)(fw->data + hdr_len),
			   be32_to_cpu(hdr->size));
}

/* A 16-bit word of the second PSM's shared memory, by its byte offset */
void b67_shmx_write16(struct b67_wl *wl, u16 offset, u16 value)
{
	b67_shm_control_word(wl, B67_SHM_SHARED_X, offset >> 2);
	b67_write16(wl, offset & 2 ? B67_MMIO_SHM_DATA_UNALIGNED :
				      B67_MMIO_SHM_DATA, value);
}

u16 b67_shmx_read16(struct b67_wl *wl, u16 offset)
{
	b67_shm_control_word(wl, B67_SHM_SHARED_X, offset >> 2);
	return b67_read16(wl, offset & 2 ? B67_MMIO_SHM_DATA_UNALIGNED :
					    B67_MMIO_SHM_DATA);
}
