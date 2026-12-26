/* SPDX-License-Identifier: GPL-2.0 */
#ifndef BCA_NVRAM_H_
#define BCA_NVRAM_H_

#include <linux/errno.h>
#include <linux/init.h>
#include <linux/types.h>

#if defined(CONFIG_B43_NEXT_BCA_NVRAM) || defined(CONFIG_B43_NEXT_BCA_NVRAM_MODULE)
int bca_nvram_getenv(const char *name, char *val, size_t val_len);
#else
static inline int bca_nvram_getenv(const char *name, char *val,
				   size_t val_len)
{
	return -ENODEV;
}
#endif

#ifdef CONFIG_B43_NEXT_BCA_NVRAM
int __init bca_nvram_register_driver(void);
void bca_nvram_unregister_driver(void);
#endif

#endif /* BCA_NVRAM_H_ */
