/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bounded AAC frame ring between the network worker and the audio thread. */
#ifndef JELLY_AUDIOSTREAM_H
#define JELLY_AUDIOSTREAM_H

#include "base/base.h"
#include "jelly/mp4.h"

#define PF_ASTREAM_MAGIC   0x52534150u     /* "PASR" */
#define PF_ASTREAM_SAMPLES 4096

typedef struct PfAudioStreamSample {
    uint32_t offset;
    uint32_t size;
    uint32_t ms;
} PfAudioStreamSample;

typedef struct PfAudioStream {
    uint32_t magic;
    uint32_t cap;
    uint32_t table_off;
    uint32_t table_cap;
    uint32_t data_off;
    uint32_t data_cap;

    volatile uint32_t write_bytes;
    volatile uint32_t write_samples;
    volatile uint32_t write_ms;
    volatile int end;
    volatile int abort;
    volatile int failed;

    volatile uint32_t read_bytes;
    volatile uint32_t read_samples;
    volatile uint32_t read_ms;

    int sample_rate, channels, timescale;
    int asc_len;
    uint8_t asc[PF_MP4_MAX_ASC];
} PfAudioStream;

PfAudioStream *pf_astream_init(void *buf, size_t cap, const PfMp4Track *audio);
PfResult pf_astream_add(PfAudioStream *s, const PfMp4Sample *sample);
int pf_astream_take(PfAudioStream *s, uint8_t *scratch, size_t scratch_cap,
                    const uint8_t **out, size_t *out_len,
                    PfAudioStreamSample *meta);
void pf_astream_end(PfAudioStream *s);
void pf_astream_abort(PfAudioStream *s);
/* The network/decoder failed; this must not look like a normal end. */
void pf_astream_fail(PfAudioStream *s);
uint32_t pf_astream_buffered_ms(const PfAudioStream *s);
size_t   pf_astream_room(const PfAudioStream *s);

#endif
