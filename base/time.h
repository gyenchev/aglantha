/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Wrap-safe millisecond clocks and small timestamp parsers. */
#ifndef PF_TIME_H
#define PF_TIME_H

#include <stddef.h>
#include <stdint.h>

/* Wrap-safe 32-bit clock helpers.  The `_ms` variants take millisecond ticks
 * from port_now_ms(); pf_elapsed_us() is for microsecond clocks and returns
 * the raw tick delta. */
uint32_t pf_elapsed_us(uint32_t start, uint32_t now);
uint32_t pf_elapsed_ms(uint32_t start, uint32_t now);
int      pf_elapsed_ms_at_least(uint32_t start, uint32_t now, uint32_t ms);
int      pf_deadline_reached(uint32_t start, uint32_t now, uint32_t timeout_ms);

/* Parses "YYYY-MM-DDTHH:MM:SS" (date-only accepted) into Unix seconds.  Same
 * lenient parser the Jellyfin item mapper used; returns 0 on bad input. */
uint32_t pf_iso8601_to_unix(const char *iso);

/* Parses "#EXTINF:<seconds>" (prefix optional) into milliseconds, truncating
 * to three fractional digits like the HLS readers did.  Returns 1 on a parsed
 * number, 0 otherwise. */
int pf_extinf_ms(const char *line, long long *out);

/* Parses "HH:MM:SS,mmm", "HH:MM:SS.mmm", "MM:SS.mmm" or "SS.mmm" into
 * milliseconds.  Returns 1 on success, 0 when there is no leading number. */
int pf_parse_hms_ms(const char *s, long long *out);

#endif
