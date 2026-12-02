/* SPDX-License-Identifier: GPL-3.0-or-later */
/* APCTL profile selection/matching policy shared by the ports and tests.
 * Only the stored profile data is handled here; all sceNetApctl and
 * sceUtility calls stay in the platform port. */
#ifndef BASE_NETPROFILE_H
#define BASE_NETPROFILE_H

#include "base/base.h"

#define PF_NETPROFILE_SLOTS 8
#define PF_NETPROFILE_NAME  64
#define PF_NETPROFILE_SSID  128

typedef struct PfNetProfile {
    int  valid;
    char name[PF_NETPROFILE_NAME];
    char ssid[PF_NETPROFILE_SSID];
    int  ssid_len;                 /* 0 when the slot has no usable SSID */
} PfNetProfile;

/* Returns the 1-based slot matching the active connection: profile name
 * first, then SSID.  Returns 0 when nothing matches. */
int pf_netprofile_match(const PfNetProfile *profiles, int count,
                        const char *active_name,
                        const uint8_t *active_ssid, size_t active_ssid_len);

/* Fills out[] with the slots to try, in order.  A valid preferred slot is
 * tried alone (the user chose it); otherwise all configured slots are
 * candidates.  Returns the number written (at most max). */
int pf_netprofile_candidates(int preferred, int *out, int max);

#endif
