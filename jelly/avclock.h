/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Playback clock and present/seek policy, shared by the ports.
 *
 * The PSP only feeds this struct from sceAudio/sceMpeg; all media-time
 * arithmetic lives here so it can be tested on the host.  The clock follows
 * the audio hardware while it plays and falls back to wall time otherwise. */
#ifndef JELLY_AVCLOCK_H
#define JELLY_AVCLOCK_H

#include "base/base.h"

/* How far ahead of the media clock a picture may be shown: roughly the time
 * the Media Engine needs to turn a sample into a picture. */
#define PF_AV_LEAD_MS 10

typedef struct PfAvClock {
    volatile int      audio_clock;   /* audio is the reference right now */
    volatile uint32_t audio_ms;      /* heard media time when audio_wall_ms was read */
    volatile uint32_t audio_wall_ms; /* wall time audio_ms belongs to */
    volatile uint32_t audio_remaining_ms; /* audio still unplayed after audio_ms */
    uint64_t          audio_played;  /* PCM samples submitted to the mixer */
    uint32_t          wall_ms;       /* fallback media time */
    uint32_t          wall_last;     /* last wall-clock reading (0 = unset) */
    int               rate;          /* output sample rate */
    int               frame_samples; /* PCM samples per decoded AAC frame */
} PfAvClock;

typedef struct PfAvPace {
    int      seeking;    /* an in-ring seek has not reached its target yet */
    int      paced;      /* the sample was measured against the master clock */
    uint32_t master_ms;  /* master clock value used for the measurement */
    int32_t  delta_ms;   /* sample PTS minus master */
    int      wait_ms;    /* sleep before decoding; 0 = decode now */
} PfAvPace;

/* Resets the clock.  rate/frame_samples describe the audio output; they are
 * unused for a stream without audio. */
void pf_avclock_init(PfAvClock *c, int rate, int frame_samples);
/* Marks "now" as the wall-clock baseline without changing media time. */
void pf_avclock_anchor(PfAvClock *c, uint32_t now_ms);

/* Advances media time by one audio frame and anchors the heard position.
 * `now_ms` is the wall clock and `remaining_samples` the unplayed output still
 * on the channel (sceAudioGetChannelRestLength).  Pass 0 when the frame was
 * skipped or could not be decoded; a negative value means the query failed and
 * the whole block is assumed unplayed. */
void pf_avclock_audio_frame(PfAvClock *c, uint32_t now_ms,
                            int remaining_samples);
/* The audio thread finished: continue the tail on wall time from the last
 * heard position. */
void pf_avclock_audio_end(PfAvClock *c, uint32_t now_ms);

/* The media time the picture should be showing.  Audio is the reference while
 * it plays; otherwise wall time advances only while playback does. */
uint32_t pf_avclock_master_ms(PfAvClock *c, int paused, uint32_t now_ms);
/* Position for the OSD and the seek target. */
uint32_t pf_avclock_position_ms(const PfAvClock *c);

/* 1 while an in-ring seek still has to consume samples to reach target_ms. */
int pf_avclock_seek_pending(uint32_t target_ms, uint32_t read_ms);
/* 1 once the ring cursor passed the target (target_ms > 0). */
int pf_avclock_seek_reached(uint32_t target_ms, uint32_t read_ms);
/* The seek target picture arrived: pin the shared clock to its PTS. */
void pf_avclock_seek_done(PfAvClock *c, uint32_t pts_ms, uint32_t now_ms);

/* Decides whether the next video sample should wait for its PTS.  `seek_ms`
 * is the in-ring seek target (0 when none), `read_ms` the ring cursor and
 * `pts_ms` the timestamp of the sample about to decode. */
void pf_avclock_plan(PfAvClock *c, int paused, int seek_ms, uint32_t read_ms,
                     uint32_t pts_ms, uint32_t now_ms, PfAvPace *out);

#endif
