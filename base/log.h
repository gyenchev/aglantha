/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Buffered logging.  Disk logging is off by default; a small in-RAM ring is
 * always kept for the diagnostics screen.  Never log credentials or tokens. */
#ifndef PF_LOG_H
#define PF_LOG_H

#include "base/base.h"

void pf_log_init(const char *path, int enabled);
void pf_log_set_enabled(int enabled);
int  pf_log_enabled(void);
void pf_log_flush(void);
void pf_log_close(void);

void pf_logf(const char *fmt, ...);
void pf_log_ring(char *out, size_t cap);
int  pf_log_dropped(void);

#endif
