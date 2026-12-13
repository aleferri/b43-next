/* SPDX-License-Identifier: GPL-2.0 */
#ifndef B67_COMPAT_H_
#define B67_COMPAT_H_

#include <linux/version.h>

#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 18, 0)
#error "b67 follows the kernel's API from Linux 6.18"
#endif

#endif /* B67_COMPAT_H_ */
