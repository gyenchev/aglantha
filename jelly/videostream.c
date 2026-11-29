/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "jelly/videostream.h"

#define ALIGN4(x) (((x) + 3u) & ~3u)

PfVideoStream *pf_vstream_init(void *buf, size_t cap, const PfMp4Track *video)
{
    PfVideoStream *s = (PfVideoStream *)buf;
    size_t header, table;
    if (!buf || !video || cap < sizeof(*s)) return NULL;
    memset(s, 0, sizeof(*s));
    s->magic = PF_VSTREAM_MAGIC;
    s->cap = (uint32_t)cap;
    s->width = video->width;
    s->height = video->height;
    s->timescale = video->timescale > 0 ? video->timescale : 24000;
    s->nal_len = video->nal_len > 0 && video->nal_len <= 4 ? video->nal_len : 4;
    if (video->sps_len > 0 && video->sps_len <= PF_MP4_MAX_SPS) {
        memcpy(s->sps, video->sps, (size_t)video->sps_len);
        s->sps_len = video->sps_len;
    }
    if (video->pps_len > 0 && video->pps_len <= PF_MP4_MAX_PPS) {
        memcpy(s->pps, video->pps, (size_t)video->pps_len);
        s->pps_len = video->pps_len;
    }
    header = ALIGN4(sizeof(*s));
    table = (size_t)PF_VSTREAM_SAMPLES * sizeof(PfVideoStreamSample);
    s->table_off = (uint32_t)header;
    s->table_cap = PF_VSTREAM_SAMPLES;
    s->data_off = (uint32_t)ALIGN4(header + table);
    s->data_cap = s->data_off < cap ? (uint32_t)cap - s->data_off : 0;
    if (s->data_cap == 0) return NULL;
    return s;
}

PfResult pf_vstream_add(PfVideoStream *s, const PfMp4Sample *sample)
{
    PfVideoStreamSample *t;
    uint8_t *buf, *dst;
    uint32_t off, size, used;
    uint32_t ms;
    uint64_t ticks, pts;

    if (!s || !sample || !sample->data || sample->size <= 0) return PF_E_ARG;
    if (s->magic != PF_VSTREAM_MAGIC) return PF_E_ARG;
    if (s->timescale <= 0) return PF_E_ARG;
    if (s->abort) return PF_E_BUSY;
    size = (uint32_t)sample->size;
    if (size > s->data_cap) return PF_E_ARG;

    if (s->write_samples - s->read_samples >= s->table_cap)
        return PF_E_BUSY;
    used = s->write_bytes - s->read_bytes;
    if (used + size > s->data_cap)
        return PF_E_BUSY;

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

    ticks = sample->duration > 0 ? (uint64_t)sample->duration
                                 : (uint64_t)s->timescale / 25u;
    if (ticks == 0) ticks = 1;
    pts = s->pts_ticks;
    s->pts_ticks += ticks;
    ms = (uint32_t)(ticks * 1000u / (uint64_t)s->timescale);

    t = (PfVideoStreamSample *)(buf + s->table_off) +
        (s->write_samples % s->table_cap);
    t->offset = s->write_bytes;
    t->size = size;
    t->ms = ms;
    t->pts_ms = (uint32_t)(pts * 1000u / (uint64_t)s->timescale);
    t->keyframe = sample->keyframe ? 1u : 0u;

    /* Publish the table entry and the bytes before advancing the counters
     * the consumer waits on. */
    __sync_synchronize();
    s->write_bytes += size;
    s->write_ms += ms;
    s->write_samples++;
    return PF_OK;
}

int pf_vstream_take(PfVideoStream *s, uint8_t *scratch, size_t scratch_cap,
                    const uint8_t **out, size_t *out_len,
                    PfVideoStreamSample *meta)
{
    const PfVideoStreamSample *t;
    const uint8_t *buf, *src;
    uint32_t off, size;
    int empty;

    if (!s || s->magic != PF_VSTREAM_MAGIC) return -1;
    if (s->failed) return -3;
    empty = s->read_samples == s->write_samples;
    if (empty) return (s->end || s->abort) ? -1 : 0;

    __sync_synchronize();
    t = (const PfVideoStreamSample *)((const uint8_t *)s + s->table_off) +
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

void pf_vstream_end(PfVideoStream *s)
{
    if (!s || s->magic != PF_VSTREAM_MAGIC) return;
    __sync_synchronize();
    s->end = 1;
}

void pf_vstream_abort(PfVideoStream *s)
{
    if (!s || s->magic != PF_VSTREAM_MAGIC) return;
    s->abort = 1;
    __sync_synchronize();
    s->end = 1;
}

void pf_vstream_fail(PfVideoStream *s)
{
    if (!s || s->magic != PF_VSTREAM_MAGIC) return;
    __sync_synchronize();
    s->failed = 1;
}

uint32_t pf_vstream_buffered_ms(const PfVideoStream *s)
{
    if (!s || s->magic != PF_VSTREAM_MAGIC) return 0;
    return s->write_ms - s->read_ms;
}

size_t pf_vstream_room(const PfVideoStream *s)
{
    uint32_t used;
    if (!s || s->magic != PF_VSTREAM_MAGIC) return 0;
    used = s->write_bytes - s->read_bytes;
    return used < s->data_cap ? s->data_cap - used : 0;
}
