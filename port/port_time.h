/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Monotonic/wall time, entropy and short sleeps. */
#ifndef PORT_TIME_H
#define PORT_TIME_H

#include "base/base.h"

/* Wrapping 32-bit microsecond clock (about 71 minutes).  Compare with the
 * base/time.h helpers, never with < or >. */
uint32_t port_now_us(void);
uint32_t port_now_ms(void);
uint32_t port_random(void);
void     port_random_bytes(void *buf, size_t len);
uint64_t port_wall_seconds(void);
void     port_sleep_ms(int ms);

#endif
