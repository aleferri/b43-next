/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef B67_QMATH_H_
#define B67_QMATH_H_

#include <linux/types.h>

void b67_cordic_rotate(s32 theta, s32 *cos_out, s32 *sin_out);
s32 b67_cordic_vector(s32 y, s32 x);
u32 b67_sqrt_near(u64 v);
s32 b67_div_near(s64 num, s64 den);
void b67_iq_mismatch(s32 iq, u32 ii, u32 qq, s32 *angle_out, u32 *mag_out);
void b67_rx_iq_comp_mismatch(s32 angle, u32 mag, s16 *a_out, s16 *b_out);

#endif /* B67_QMATH_H_ */
