/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/time.h"

#include <stdio.h>
#include <string.h>

uint32_t pf_elapsed_us(uint32_t start, uint32_t now)
{
    return (uint32_t)(now - start);
}

uint32_t pf_elapsed_ms(uint32_t start, uint32_t now)
{
    return (uint32_t)(now - start);
}

int pf_elapsed_ms_at_least(uint32_t start, uint32_t now, uint32_t ms)
{
    return pf_elapsed_ms(start, now) >= ms;
}

int pf_deadline_reached(uint32_t start, uint32_t now, uint32_t timeout_ms)
{
    return pf_elapsed_ms_at_least(start, now, timeout_ms);
}

uint32_t pf_iso8601_to_unix(const char *iso)
{
    int y = 0, mo = 1, d = 1, h = 0, mi = 0, se = 0;
    int64_t days, era, yoe, doy, doe;
    if (!iso) return 0;
    if (sscanf(iso, "%4d-%2d-%2dT%2d:%2d:%2d", &y, &mo, &d, &h, &mi, &se) < 3)
        return 0;
    if (mo < 1 || mo > 12 || d < 1 || d > 31) return 0;
    /* days from civil (valid for Gregorian dates) */
    y -= mo <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    days = era * 146097 + doe - 719468;
    if (days < 0) return 0;
    return (uint32_t)(days * 86400 + h * 3600 + mi * 60 + se);
}

int pf_extinf_ms(const char *line, long long *out)
{
    const char *v;
    long long intpart = 0;
    int frac = 0, fraclen = 0;
    if (out) *out = 0;
    if (!line) return 0;
    if (!strncmp(line, "#EXTINF:", 8)) line += 8;
    v = line;
    while (*v == ' ' || *v == '\t') v++;
    if (*v < '0' || *v > '9') return 0;
    while (*v >= '0' && *v <= '9') intpart = intpart * 10 + (*v++ - '0');
    if (*v == '.' || *v == ',') {
        v++;
        while (*v >= '0' && *v <= '9' && fraclen < 3) {
            frac = frac * 10 + (*v++ - '0');
            fraclen++;
        }
    }
    while (fraclen < 3) {
        frac *= 10;
        fraclen++;
    }
    if (out) *out = intpart * 1000 + frac;
    return 1;
}

int pf_parse_hms_ms(const char *s, long long *out)
{
    long long parts[3];
    int n = 0;
    const char *p;
    int frac = 0, fraclen = 0;
    long long total;
    if (out) *out = 0;
    if (!s) return 0;
    p = s;
    while (*p == ' ' || *p == '\t') p++;
    for (;;) {
        long long v = 0;
        int digits = 0;
        while (*p >= '0' && *p <= '9') {
            v = v * 10 + (*p++ - '0');
            digits++;
        }
        if (!digits) break;
        if (n >= 3) return 0;
        parts[n++] = v;
        if (*p != ':') break;
        p++;
    }
    if (n == 0) return 0;
    if (*p == '.' || *p == ',') {
        p++;
        while (*p >= '0' && *p <= '9' && fraclen < 3) {
            frac = frac * 10 + (*p++ - '0');
            fraclen++;
        }
    }
    while (fraclen < 3) {
        frac *= 10;
        fraclen++;
    }
    if (n == 3)
        total = parts[0] * 3600 + parts[1] * 60 + parts[2];
    else if (n == 2)
        total = parts[0] * 60 + parts[1];
    else
        total = parts[0];
    if (out) *out = total * 1000 + frac;
    return 1;
}
