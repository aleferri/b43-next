/* SPDX-License-Identifier: GPL-2.0 */
/* Between the kernel side (bus.c) and the user side (user.c) */
#ifndef B67_PHY_AC_HARNESS_H_
#define B67_PHY_AC_HARNESS_H_

unsigned int h_read(unsigned short offset, unsigned int width);
void h_write(unsigned short offset, unsigned int width, unsigned int value);
void *h_zalloc(unsigned long size);
/* A kernel message: ap is a va_list * */
void h_vlog(const char *fmt, void *ap);

void h_setup(void);
int h_init(unsigned short chanspec);
int h_switch(unsigned short chanspec);

#endif
