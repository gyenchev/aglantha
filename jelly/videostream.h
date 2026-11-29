/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Streaming hand-off between the network worker and the video thread.
 *
 * One producer (the worker) appends raw H.264 access units; one consumer
 * (the Media Engine thread) takes them in order.  The byte ring and the
 * sample ring are bounded, so the producer naturally stops at the lookahead
 * limit and resumes as playback advances. */
#ifndef JELLY_VIDEOSTREAM_H
#define JELLY_VIDEOSTREAM_H

#include "base/base.h"
#include "jelly/mp4.h"

#define PF_VSTREAM_MAGIC   0x52545650u     /* "PVTR" */
#define PF_VSTREAM_SAMPLES 2048

typedef struct PfVideoStreamSample {
    uint32_t offset;        /* absolute byte position in the ring */
    uint32_t size;
    uint32_t ms;            /* display duration in milliseconds */
    uint32_t pts_ms;        /* exact media time from the start of the ring */
    uint32_t keyframe;
} PfVideoStreamSample;

typedef struct PfVideoStream {
    uint32_t magic;
    uint32_t cap;
    uint32_t table_off;
    uint32_t table_cap;
    uint32_t data_off;
    uint32_t data_cap;

    /* Written by the producer, read by the consumer. */
    volatile uint32_t write_bytes;
    volatile uint32_t write_samples;
    volatile uint32_t write_ms;
    volatile int end;
    volatile int abort;
    volatile int failed;

    /* Producer-side exact media time, so per-sample rounding never
     * accumulates into a clock error. */
    uint64_t pts_ticks;

    /* Written by the consumer. */
    volatile uint32_t read_bytes;
    volatile uint32_t read_samples;
    volatile uint32_t read_ms;

    int width, height, timescale, nal_len;
    int sps_len, pps_len;
    uint8_t sps[PF_MP4_MAX_SPS];
    uint8_t pps[PF_MP4_MAX_PPS];
} PfVideoStream;

/* Places the stream header, table and data ring in caller-owned memory. */
PfVideoStream *pf_vstream_init(void *buf, size_t cap, const PfMp4Track *video);

/* Appends one AVCC sample.  Returns PF_E_BUSY when the ring or table is full;
 * the producer retries after the consumer advances. */
PfResult pf_vstream_add(PfVideoStream *s, const PfMp4Sample *sample);

/* Takes the next sample into `scratch` (contiguous).  Returns 1 for a sample,
 * 0 when none is ready yet, -1 at the end, -2 on an oversized sample, -3 when
 * the producer stopped because of an error (network lost, bad stream). */
int pf_vstream_take(PfVideoStream *s, uint8_t *scratch, size_t scratch_cap,
                    const uint8_t **out, size_t *out_len,
                    PfVideoStreamSample *meta);

/* The stream reached its real end. */
void pf_vstream_end(PfVideoStream *s);
/* The user left or seeked away; not a playback result. */
void pf_vstream_abort(PfVideoStream *s);
/* The network/decoder failed; this must not look like a normal end. */
void pf_vstream_fail(PfVideoStream *s);
uint32_t pf_vstream_buffered_ms(const PfVideoStream *s);
size_t pf_vstream_room(const PfVideoStream *s);

#endif
