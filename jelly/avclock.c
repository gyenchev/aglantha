/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Playback clock/PTS/pacing/seek policy.  Moved from port/psp_port.c so the
 * ports only make the hardware calls and the host tests pin the arithmetic. */
#include "jelly/avclock.h"

void pf_avclock_init(PfAvClock *c, int rate, int frame_samples)
{
    if (!c) return;
    memset(c, 0, sizeof(*c));
    c->rate = rate > 0 ? rate : 44100;
    c->frame_samples = frame_samples > 0 ? frame_samples : 1024;
}

void pf_avclock_anchor(PfAvClock *c, uint32_t now_ms)
{
    if (c) c->wall_last = now_ms;
}

void pf_avclock_audio_frame(PfAvClock *c, uint32_t now_ms,
                            int remaining_samples)
{
    uint64_t end_ms;
    uint32_t remaining_ms;
    if (!c) return;

    /* sceAudioOutputBlocking only guarantees that the block was accepted, not
     * that it is the one being heard.  RestLength says how much is still
     * queued, so end minus remaining is the position actually reaching the
     * speaker.  A failed query falls back to "the block just started". */
    if (remaining_samples < 0) remaining_samples = c->frame_samples;
    if (remaining_samples > c->frame_samples * 4)
        remaining_samples = c->frame_samples * 4;

    c->audio_played += (uint32_t)c->frame_samples;
    end_ms = c->audio_played * 1000u / (uint64_t)c->rate;
    remaining_ms = (uint32_t)((uint64_t)remaining_samples * 1000u /
                              (uint64_t)c->rate);
    if ((uint64_t)remaining_ms > end_ms) remaining_ms = (uint32_t)end_ms;

    c->audio_ms = (uint32_t)(end_ms - remaining_ms);
    c->audio_wall_ms = now_ms;
    c->audio_remaining_ms = remaining_ms;
    c->audio_clock = 1;
}

void pf_avclock_audio_end(PfAvClock *c, uint32_t now_ms)
{
    int32_t elapsed;
    uint32_t wall, anchor, remaining;
    if (!c) return;
    /* The audio is done; let the picture tail continue from the last heard
     * position against wall time.  Include whatever part of the final block
     * has already played. */
    anchor = c->audio_ms;
    remaining = c->audio_remaining_ms;
    elapsed = (int32_t)(now_ms - c->audio_wall_ms);
    if (elapsed < 0) elapsed = 0;
    if ((uint32_t)elapsed > remaining) elapsed = (int32_t)remaining;
    wall = anchor + (uint32_t)elapsed;
    c->wall_ms = wall;
    c->wall_last = now_ms;
    c->audio_remaining_ms = 0;
    c->audio_clock = 0;
}

uint32_t pf_avclock_master_ms(PfAvClock *c, int paused, uint32_t now_ms)
{
    uint32_t now;
    if (!c) return 0;
    if (c->audio_clock) {
        /* Interpolate between audio submissions.  The audio thread only
         * updates once per output block (~23 ms); returning that value
         * unchanged makes every video frame wait on a staircase.  Advance
         * with wall time but never past the audio already queued. */
        uint32_t anchor = c->audio_ms;
        uint32_t remaining = c->audio_remaining_ms;
        int32_t elapsed = (int32_t)(now_ms - c->audio_wall_ms);
        if (elapsed < 0) elapsed = 0;
        if ((uint32_t)elapsed > remaining) elapsed = (int32_t)remaining;
        c->wall_ms = anchor + (uint32_t)elapsed;
        c->wall_last = now_ms;
        return c->wall_ms;
    }
    now = now_ms;
    if (c->wall_last && !paused) c->wall_ms += now - c->wall_last;
    c->wall_last = now;
    return c->wall_ms;
}

uint32_t pf_avclock_position_ms(const PfAvClock *c)
{
    if (!c) return 0;
    /* The OSD and the seek target follow the master clock, not the ring
     * cursor: the clock is what the picture is scheduled against. */
    return c->audio_clock ? c->audio_ms : c->wall_ms;
}

int pf_avclock_seek_pending(uint32_t target_ms, uint32_t read_ms)
{
    return target_ms > 0 && (int)read_ms < (int)target_ms;
}

int pf_avclock_seek_reached(uint32_t target_ms, uint32_t read_ms)
{
    return target_ms > 0 && (int)read_ms >= (int)target_ms;
}

void pf_avclock_seek_done(PfAvClock *c, uint32_t pts_ms, uint32_t now_ms)
{
    if (!c) return;
    c->wall_ms = pts_ms;
    c->wall_last = now_ms;
}

void pf_avclock_plan(PfAvClock *c, int paused, int seek_ms, uint32_t read_ms,
                     uint32_t pts_ms, uint32_t now_ms, PfAvPace *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->seeking = seek_ms > 0 && (int)read_ms < seek_ms;
    if (seek_ms != 0) return;

    /* Present at the sample's media time, measured against the master clock.
     * When late (a stall or a slow decode), skip the wait and keep decoding;
     * the next iteration re-checks and the picture converges back to the
     * audio instead of drifting away for good.  During an in-ring seek the
     * audio thread is parked until the fast-forward ends, so it must not be
     * waited on. */
    out->paced = 1;
    out->master_ms = pf_avclock_master_ms(c, paused, now_ms);
    out->delta_ms = (int32_t)(pts_ms - out->master_ms);
    if (out->delta_ms > PF_AV_LEAD_MS) {
        int wait = out->delta_ms - PF_AV_LEAD_MS;
        out->wait_ms = wait > 20 ? 20 : wait;
    }
}
