/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "jelly/audiostream.h"

#define ALIGN4(x) (((x) + 3u) & ~3u)

PfAudioStream *pf_astream_init(void *buf, size_t cap, const PfMp4Track *audio)
{
    PfAudioStream *s = (PfAudioStream *)buf;
    size_t header, table;
    if (!buf || !audio || cap < sizeof(*s)) return NULL;
    memset(s, 0, sizeof(*s));
    s->magic = PF_ASTREAM_MAGIC;
    s->cap = (uint32_t)cap;
    s->sample_rate = audio->sample_rate;
    s->channels = audio->channels;
    s->timescale = audio->timescale > 0 ? audio->timescale : s->sample_rate;
    if (audio->asc_len > 0 && audio->asc_len <= PF_MP4_MAX_ASC) {
        memcpy(s->asc, audio->asc, (size_t)audio->asc_len);
        s->asc_len = audio->asc_len;
    }
    header = ALIGN4(sizeof(*s));
    table = (size_t)PF_ASTREAM_SAMPLES * sizeof(PfAudioStreamSample);
    s->table_off = (uint32_t)header;
    s->table_cap = PF_ASTREAM_SAMPLES;
    s->data_off = (uint32_t)ALIGN4(header + table);
    s->data_cap = s->data_off < cap ? (uint32_t)cap - s->data_off : 0;
    if (s->data_cap == 0) return NULL;
    return s;
}

PfResult pf_astream_add(PfAudioStream *s, const PfMp4Sample *sample)
{
    PfAudioStreamSample *t;
    uint8_t *buf, *dst;
    uint32_t off, size, used, ms;

    if (!s || !sample || !sample->data || sample->size <= 0) return PF_E_ARG;
    if (s->magic != PF_ASTREAM_MAGIC) return PF_E_ARG;
    if (s->abort) return PF_E_BUSY;
    size = (uint32_t)sample->size;
    if (size > s->data_cap) return PF_E_ARG;
    if (s->write_samples - s->read_samples >= s->table_cap) return PF_E_BUSY;
    used = s->write_bytes - s->read_bytes;
    if (used + size > s->data_cap) return PF_E_BUSY;

    buf = (uint8_t *)s;
    off = s->write_bytes % s->data_cap;
    dst = buf + s->data_off + off;
    if (off + size <= s->data_cap) {
        memcpy(dst, sample->data, size);
    } else {
        uint32_t first = s->data_cap - off;
        memcpy(dst, sample->data, first);
        memcpy(buf + s->data_off, sample->data + first, size - first);
    }
    ms = (sample->duration > 0 && s->timescale > 0)
         ? (uint32_t)(((uint64_t)sample->duration * 1000u) /
                      (uint32_t)s->timescale)
         : 23u;
    t = (PfAudioStreamSample *)(buf + s->table_off) +
        (s->write_samples % s->table_cap);
    t->offset = s->write_bytes;
    t->size = size;
    t->ms = ms;
    __sync_synchronize();
    s->write_bytes += size;
    s->write_ms += ms;
    s->write_samples++;
    return PF_OK;
}

int pf_astream_take(PfAudioStream *s, uint8_t *scratch, size_t scratch_cap,
                    const uint8_t **out, size_t *out_len,
                    PfAudioStreamSample *meta)
{
    const PfAudioStreamSample *t;
    const uint8_t *buf, *src;
    uint32_t off, size;
    int empty;

    if (!s || s->magic != PF_ASTREAM_MAGIC) return -1;
    if (s->failed) return -3;
    empty = s->read_samples == s->write_samples;
    if (empty) return (s->end || s->abort) ? -1 : 0;
    __sync_synchronize();
    t = (const PfAudioStreamSample *)((const uint8_t *)s + s->table_off) +
        (s->read_samples % s->table_cap);
    size = t->size;
    if (!scratch || size > scratch_cap) return -2;
    buf = (const uint8_t *)s;
    off = t->offset % s->data_cap;
    src = buf + s->data_off + off;
    if (off + size <= s->data_cap) {
        memcpy(scratch, src, size);
    } else {
        uint32_t first = s->data_cap - off;
        memcpy(scratch, src, first);
        memcpy(scratch + first, buf + s->data_off, size - first);
    }
    if (meta) *meta = *t;
    if (out) *out = scratch;
    if (out_len) *out_len = size;
    __sync_synchronize();
    s->read_bytes += size;
    s->read_ms += t->ms;
    s->read_samples++;
    return 1;
}

void pf_astream_end(PfAudioStream *s)
{
    if (!s || s->magic != PF_ASTREAM_MAGIC) return;
    __sync_synchronize();
    s->end = 1;
}

void pf_astream_abort(PfAudioStream *s)
{
    if (!s || s->magic != PF_ASTREAM_MAGIC) return;
    s->abort = 1;
    __sync_synchronize();
    s->end = 1;
}

void pf_astream_fail(PfAudioStream *s)
{
    if (!s || s->magic != PF_ASTREAM_MAGIC) return;
    __sync_synchronize();
    s->failed = 1;
}

size_t pf_astream_room(const PfAudioStream *s)
{
    uint32_t used;
    if (!s || s->magic != PF_ASTREAM_MAGIC) return 0;
    used = s->write_bytes - s->read_bytes;
    return used < s->data_cap ? s->data_cap - used : 0;
}

uint32_t pf_astream_buffered_ms(const PfAudioStream *s)
{
    if (!s || s->magic != PF_ASTREAM_MAGIC) return 0;
    return s->write_ms - s->read_ms;
}
