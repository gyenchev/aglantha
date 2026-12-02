/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Pure APCTL profile policy; the ports only fill the slots from the firmware. */
#include "base/netprofile.h"

int pf_netprofile_match(const PfNetProfile *profiles, int count,
                        const char *active_name,
                        const uint8_t *active_ssid, size_t active_ssid_len)
{
    int i;

    if (!profiles || count <= 0) return 0;

    /* The active profile name is the strongest match, but it is user-editable
     * on the XMB, so fall back to the SSID the console is connected to. */
    if (active_name && active_name[0]) {
        for (i = 0; i < count; i++) {
            if (!profiles[i].valid || !profiles[i].name[0]) continue;
            if (!strcmp(profiles[i].name, active_name)) return i + 1;
        }
    }

    if (active_ssid && active_ssid_len > 0) {
        for (i = 0; i < count; i++) {
            size_t len;
            if (!profiles[i].valid || profiles[i].ssid_len <= 0) continue;
            len = (size_t)profiles[i].ssid_len;
            if (len == active_ssid_len &&
                !memcmp(profiles[i].ssid, active_ssid, len))
                return i + 1;
        }
    }
    return 0;
}

int pf_netprofile_candidates(int preferred, int *out, int max)
{
    int n = 0;
    int id;

    if (!out || max <= 0) return 0;

    /* A configured preferred slot is authoritative: if it fails to connect,
     * do not silently join a different network. */
    if (preferred > 0 && preferred <= PF_NETPROFILE_SLOTS) {
        out[0] = preferred;
        return 1;
    }

    /* Connection ids are 1-based and the first valid one is not always 1
     * (profiles can be edited on the XMB).  Try the small range. */
    for (id = 1; id <= PF_NETPROFILE_SLOTS && n < max; id++)
        out[n++] = id;
    return n;
}
