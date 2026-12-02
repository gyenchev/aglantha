/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "model/bandwidth.h"
#include "model/settings.h"

/* Headroom used before rounding to the offered bitrate steps.  A 65% target
 * leaves room for TCP/IP, muxing and Wi-Fi retries on an otherwise healthy
 * link. */
#define BW_TARGET_PERCENT 65

#define BW_FAIR_KBPS      1500
#define BW_GOOD_KBPS      3500
#define BW_EXCELLENT_KBPS 6000

int pf_bandwidth_kbps(uint32_t bytes, uint32_t ms)
{
    uint64_t kbps;
    if (bytes == 0) return 0;
    if (ms == 0) ms = 1;
    kbps = (uint64_t)bytes * 8u / (uint64_t)ms;
    if (kbps > 100000000u) kbps = 100000000u;
    return (int)kbps;
}

int pf_bandwidth_quality(int kbps)
{
    if (kbps >= BW_EXCELLENT_KBPS) return PF_BW_EXCELLENT;
    if (kbps >= BW_GOOD_KBPS) return PF_BW_GOOD;
    if (kbps >= BW_FAIR_KBPS) return PF_BW_FAIR;
    return PF_BW_POOR;
}

const char *pf_bandwidth_quality_name(int quality)
{
    switch (quality) {
    case PF_BW_EXCELLENT: return "Excellent";
    case PF_BW_GOOD:      return "Good";
    case PF_BW_FAIR:      return "Fair";
    default:              return "Poor";
    }
}

int pf_bandwidth_suggest_kbps(int kbps)
{
    int target, best, i, count;
    if (kbps <= 0) return settings_option_value(&settings_bitrates, 0);

    target = (int)((int64_t)kbps * BW_TARGET_PERCENT / 100);
    count = settings_option_count(&settings_bitrates);
    best = settings_option_value(&settings_bitrates, 0);
    for (i = 0; i < count; i++) {
        int value = settings_option_value(&settings_bitrates, i);
        if (value <= target) best = value;
    }
    return best;
}
