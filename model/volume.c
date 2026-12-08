/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "model/volume.h"

#include <string.h>

#define PF_BOOST_MAX 18

int pf_volume_start(PfVolumeRatchet *r, int saved_boost, int volume,
                    uint32_t now, int *set_volume)
{
    if (!r) return saved_boost;
    memset(r, 0, sizeof(*r));
    if (set_volume) *set_volume = -1;
    r->boost_db = saved_boost;
    r->last = volume;
    if (volume < 0) {
        r->ok = 0;
        return saved_boost;
    }
    if (volume > PF_VOLUME_TOP) volume = PF_VOLUME_TOP;
    r->ok = 1;
    /* The boost is the "above maximum" part of the volume control, so it is
     * stale whenever the console starts below the top. */
    if (volume < PF_VOLUME_ANCHOR) r->boost_db = 0;
    if (volume > PF_VOLUME_ANCHOR) {
        if (set_volume) *set_volume = PF_VOLUME_ANCHOR;
        r->target = PF_VOLUME_ANCHOR;
        r->pending = 1;
        r->deadline = now + PF_VOLUME_SETTLE_MS;
        r->last = PF_VOLUME_ANCHOR;
    }
    return r->boost_db;
}

int pf_volume_poll(PfVolumeRatchet *r, int volume, uint32_t now,
                   int *set_volume, int *boost_changed)
{
    if (set_volume) *set_volume = -1;
    if (boost_changed) *boost_changed = 0;
    if (!r || !r->ok || volume < 0) return r ? r->boost_db : 0;
    if (volume > PF_VOLUME_TOP) volume = PF_VOLUME_TOP;

    /* Our own write has not been read back yet.  Seeing the target confirms
     * the write and re-arms.  A 30 is either the firmware refusing the write
     * or a new press that arrived before the next poll; once a write has read
     * back successfully it is safe to spend one press on it, which also keeps
     * fast repeats responsive. */
    if (r->pending) {
        if (volume == r->target) {
            r->pending = 0;
            r->retries = 0;
            r->setter_ok = 1;
            r->last = volume;
            return r->boost_db;
        }
        if (volume != PF_VOLUME_TOP) {
            /* The write landed and the user has moved past it (a "-" press). */
            r->pending = 0;
            r->setter_ok = 1;
            r->last = r->target;
        } else if (r->setter_ok) {
            if (r->boost_db < PF_BOOST_MAX) {
                r->boost_db += PF_VOLUME_STEP_DB;
                if (r->boost_db > PF_BOOST_MAX) r->boost_db = PF_BOOST_MAX;
                if (boost_changed) *boost_changed = 1;
            }
            if (set_volume) *set_volume = PF_VOLUME_ANCHOR;
            r->target = PF_VOLUME_ANCHOR;
            r->pending = 1;
            r->retries = 0;
            r->setter_ok = 0;   /* one free pass, then require a read-back */
            r->deadline = now + PF_VOLUME_SETTLE_MS;
            r->last = PF_VOLUME_ANCHOR;
            return r->boost_db;
        } else if ((int32_t)(now - r->deadline) >= 0) {
            if (r->retries < PF_VOLUME_RETRIES) {
                r->retries++;
                if (set_volume) *set_volume = r->target;
                r->deadline = now + PF_VOLUME_SETTLE_MS;
                return r->boost_db;
            }
            r->ok = 0;
            r->pending = 0;
            return r->boost_db;
        } else {
            return r->boost_db;
        }
    }

    /* Reaching the top spends the press on a boost step and drops back to the
     * anchor, so the next press is visible again. */
    if (volume == PF_VOLUME_TOP && r->last != PF_VOLUME_TOP) {
        if (r->boost_db < PF_BOOST_MAX) {
            r->boost_db += PF_VOLUME_STEP_DB;
            if (r->boost_db > PF_BOOST_MAX) r->boost_db = PF_BOOST_MAX;
            if (boost_changed) *boost_changed = 1;
        }
        if (set_volume) *set_volume = PF_VOLUME_ANCHOR;
        r->target = PF_VOLUME_ANCHOR;
        r->pending = 1;
        r->retries = 0;
        r->deadline = now + PF_VOLUME_SETTLE_MS;
        r->last = PF_VOLUME_ANCHOR;
        return r->boost_db;
    }

    /* Coming down from the anchor, each step first takes back one boost step;
     * only the leftover lowers the real volume.  A boost set by hand at a
     * lower volume is a normal pre-amp and is left alone. */
    if (r->boost_db > 0 && r->last == PF_VOLUME_ANCHOR &&
        volume < PF_VOLUME_ANCHOR) {
        int steps = PF_VOLUME_ANCHOR - volume;
        int take = r->boost_db / PF_VOLUME_STEP_DB;
        if (take > steps) take = steps;
        r->boost_db -= take * PF_VOLUME_STEP_DB;
        if (boost_changed) *boost_changed = 1;
        if (set_volume) *set_volume = PF_VOLUME_ANCHOR - (steps - take);
        r->target = set_volume ? *set_volume : PF_VOLUME_ANCHOR;
        r->pending = 1;
        r->retries = 0;
        r->deadline = now + PF_VOLUME_SETTLE_MS;
        r->last = r->target;
        return r->boost_db;
    }

    r->last = volume;
    return r->boost_db;
}

int pf_volume_key(PfVolumeRatchet *r, int dir, uint32_t now,
                  int *set_volume, int *boost_changed)
{
    if (set_volume) *set_volume = -1;
    if (boost_changed) *boost_changed = 0;
    if (!r || !r->ok || dir == 0) return r ? r->boost_db : 0;

    if (dir > 0) {
        if (r->last < PF_VOLUME_ANCHOR) {
            r->target = r->last + 1;
        } else {
            if (r->boost_db < PF_BOOST_MAX) {
                r->boost_db += PF_VOLUME_STEP_DB;
                if (r->boost_db > PF_BOOST_MAX) r->boost_db = PF_BOOST_MAX;
                if (boost_changed) *boost_changed = 1;
            }
            r->target = PF_VOLUME_ANCHOR;
        }
    } else if (r->boost_db > 0 && r->last >= PF_VOLUME_ANCHOR) {
        r->boost_db -= PF_VOLUME_STEP_DB;
        if (r->boost_db < 0) r->boost_db = 0;
        if (boost_changed) *boost_changed = 1;
        r->target = PF_VOLUME_ANCHOR;
    } else if (r->last > 0) {
        r->target = r->last - 1;
    } else {
        return r->boost_db;
    }

    if (set_volume) *set_volume = r->target;
    r->pending = 1;
    r->retries = 0;
    r->deadline = now + PF_VOLUME_SETTLE_MS;
    r->last = r->target;
    return r->boost_db;
}
