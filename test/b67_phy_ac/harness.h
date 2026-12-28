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
/* @prev: the chanspec programmed before, 0 for none */
int h_init(unsigned short chanspec, unsigned short prev, int radar);
int h_switch(unsigned short chanspec, unsigned short prev);
/* The calibration of the chanspec programmed, with the MAC suspended */
int h_cal(unsigned short chanspec, unsigned short prev);
int h_temp(unsigned short chanspec);
int h_macup(void *const *fw, const unsigned long *len);
int h_macen(void);
int h_guard(void);

#endif
