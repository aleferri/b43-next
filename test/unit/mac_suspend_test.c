// SPDX-License-Identifier: GPL-2.0
/* Exercise the main.c suspend/enable code against a write-one-to-clear
 * interrupt register. Advance the two polling windows deterministically.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

typedef uint32_t u32;

struct b43_wldev {
	int mac_suspended;
};

static u32 macctl = B43_MACCTL_ENABLED, irq;
static bool awake, acknowledge, ack_on_cancel;
static unsigned int errors, polls;

#define might_sleep() ((void)0)
#define B43_WARN_ON(x) assert(!(x))
#define b43_debug(...) false
#define b43_shm_read16(...) 0
#define B43_SHM_SH_UCODESTAT_SUSP 3
#define B43_SHM_SH_UCODESTAT_SLEEP 4
#define b43err(...) (++errors)
#define b43_psm_state_print(...) ((void)0)
#define B43_PS_AWAKE 1
typedef uint16_t u16;

static void b43_power_saving_ctl_bits(struct b43_wldev *dev, int flags)
{
	awake = !!flags;
}

static void b43_macctl_maskset(struct b43_wldev *dev, u32 mask, u32 set)
{
	if (ack_on_cancel && set == B43_MACCTL_ENABLED)
		irq |= B43_IRQ_MAC_SUSPENDED;
	macctl = (macctl & mask) | set;
	if (acknowledge && !(macctl & B43_MACCTL_ENABLED))
		irq |= B43_IRQ_MAC_SUSPENDED;
}

static u32 b43_read32(struct b43_wldev *dev, unsigned int reg)
{
	if (reg == B43_MMIO_MACCTL)
		return macctl;
	assert(reg == B43_MMIO_GEN_IRQ_REASON);
	return irq;
}

static void b43_write32(struct b43_wldev *dev, unsigned int reg, u32 val)
{
	assert(reg == B43_MMIO_GEN_IRQ_REASON);
	irq &= ~val;
}

#define read_poll_timeout(op, val, cond, delay, limit, first, ...) \
	(polls++, (val) = op(__VA_ARGS__), (cond) ? 0 : -1)
#define read_poll_timeout_atomic read_poll_timeout

#include "mac_suspend.inc"

int main(void)
{
	struct b43_wldev dev = {0};
	const u32 other_irq = 0x2000;

	irq = other_irq;
	ack_on_cancel = true;
	assert(!b43_mac_try_suspend(&dev));
	assert(!dev.mac_suspended && !awake && (macctl & B43_MACCTL_ENABLED));
	assert(irq == other_irq && errors == 1 && polls == 2);

	/* No stale acknowledgement can satisfy a second suspend. */
	ack_on_cancel = false;
	assert(!b43_mac_try_suspend(&dev));
	assert(errors == 2 && polls == 4 && !dev.mac_suspended);

	acknowledge = true;
	assert(b43_mac_try_suspend(&dev));
	assert(dev.mac_suspended == 1 && awake && !(macctl & B43_MACCTL_ENABLED));
	assert(b43_mac_try_suspend(&dev));
	assert(dev.mac_suspended == 2 && polls == 5);
	b43_mac_enable(&dev);
	assert(dev.mac_suspended == 1 && !(macctl & B43_MACCTL_ENABLED));
	b43_mac_enable(&dev);
	assert(!dev.mac_suspended && !awake && (macctl & B43_MACCTL_ENABLED));
	assert(irq == other_irq && errors == 2);
	return 0;
}
