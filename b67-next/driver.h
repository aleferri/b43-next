/* SPDX-License-Identifier: GPL-2.0 */
#ifndef B67_DRIVER_H_
#define B67_DRIVER_H_

/* The b67 driver on bcma-next, registered and unregistered by the module */
int b67_driver_init(void);
void b67_driver_exit(void);

#endif /* B67_DRIVER_H_ */
