/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Link-speed result helpers for the Settings -> Network bandwidth test. */
#ifndef MODEL_BANDWIDTH_H
#define MODEL_BANDWIDTH_H

#include <stdint.h>

enum {
    PF_BW_POOR = 0,
    PF_BW_FAIR,
    PF_BW_GOOD,
    PF_BW_EXCELLENT,
    PF_BW_QUALITY_COUNT
};

/* Measured throughput in kbps, rounded down.  A zero duration counts as 1 ms
 * so a burst on loopback cannot divide by zero. */
int pf_bandwidth_kbps(uint32_t bytes, uint32_t ms);

/* Coarse link quality for the UI: Poor, Fair, Good, Excellent. */
int pf_bandwidth_quality(int kbps);
const char *pf_bandwidth_quality_name(int quality);

/* Suggest a Jellyfin transcode bitrate from the measured rate.  The result is
 * one of the values in settings_bitrates and leaves headroom for protocol
 * overhead; the smallest option is returned when the link is slower than it. */
int pf_bandwidth_suggest_kbps(int kbps);

#endif
