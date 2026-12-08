/* SPDX-License-Identifier: GPL-3.0-or-later */
/* System volume, so the top hardware step can be extended with the PCM boost. */
#ifndef PORT_VOLUME_H
#define PORT_VOLUME_H

/* 0..30 when the firmware volume is readable, -1 otherwise. */
int port_volume_get(void);

/* 0 on success, -1 when the volume cannot be changed. */
int port_volume_set(int value);

#endif
