// SPDX-License-Identifier: GPL-2.0
/* The kernel functions the driver's files call, for the harness */
#include <linux/device.h>
#include <linux/delay.h>
#include <linux/math.h>
#include <linux/printk.h>

#include "harness.h"

void __const_udelay(unsigned long xloops)
{
}

void __udelay(unsigned long usecs)
{
}

void usleep_range_state(unsigned long min, unsigned long max,
			unsigned int state)
{
}

void msleep(unsigned int msecs)
{
}

void _dev_err(const struct device *dev, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	h_vlog(fmt, &ap);
	va_end(ap);
}

void _dev_info(const struct device *dev, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	h_vlog(fmt, &ap);
	va_end(ap);
}

void _dev_warn(const struct device *dev, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	h_vlog(fmt, &ap);
	va_end(ap);
}

void __warn_printk(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	h_vlog(fmt, &ap);
	va_end(ap);
}

unsigned long int_sqrt(unsigned long x)
{
	unsigned long r = 0, b = 1UL << (BITS_PER_LONG - 2);

	while (b > x)
		b >>= 2;
	while (b) {
		if (x >= r + b) {
			x -= r + b;
			r = (r >> 1) + b;
		} else {
			r >>= 1;
		}
		b >>= 2;
	}
	return r;
}
