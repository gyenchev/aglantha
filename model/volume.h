/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Volume keys above the hardware ceiling.  The top volume step is kept free
 * so a "+" press is visible as a change, then spent on the PCM boost. */
#ifndef MODEL_VOLUME_H
#define MODEL_VOLUME_H

#include <stdint.h>

#define PF_VOLUME_TOP       30
#define PF_VOLUME_ANCHOR    29
#define PF_VOLUME_STEP_DB   3
#define PF_VOLUME_SETTLE_MS 150u
#define PF_VOLUME_RETRIES   2

typedef struct PfVolumeRatchet {
    int boost_db;
    int last;        /* volume last seen; -1 when the hardware is unavailable */
    int ok;          /* 0 when the volume cannot be read or driven */
    int pending;     /* 1 while our write waits to be seen */
    int target;
    int retries;
    int setter_ok;   /* a write has already read back successfully */
    uint32_t deadline;
} PfVolumeRatchet;

/* Applies the startup rule: the saved boost survives only at 29/30.  Returns
 * the boost to use; *set_volume is 29 when the top step must be armed. */
int pf_volume_start(PfVolumeRatchet *r, int saved_boost, int volume,
                    uint32_t now, int *set_volume);

/* Feeds one reading.  Returns the new boost; *set_volume is the value to write
 * (or -1) and *boost_changed is set when the boost moved. */
int pf_volume_poll(PfVolumeRatchet *r, int volume, uint32_t now,
                   int *set_volume, int *boost_changed);

/* An in-app volume key (player Up/Down) acting on the same control.  dir is
 * +1 or -1.  Returns the new boost. */
int pf_volume_key(PfVolumeRatchet *r, int dir, uint32_t now,
                  int *set_volume, int *boost_changed);

#endif
