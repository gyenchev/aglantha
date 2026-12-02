/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "jelly/mp4.h"

#include <limits.h>

typedef struct {
    const unsigned char *data;
    size_t len;
    size_t total;
} Box;

static uint32_t be32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static uint16_t be16(const unsigned char *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static uint64_t be64(const unsigned char *p)
{
    return ((uint64_t)be32(p) << 32) | be32(p + 4);
}

/* True when the length-prefixed sample carries an IDR slice.  Fragment sample
 * flags are unreliable across servers, but the NAL type never is. */
static int sample_has_idr(const unsigned char *p, int size)
{
    size_t off = 0;
    while (off + 4 <= (size_t)size) {
        uint32_t len = be32(p + off);
        off += 4;
        if (len == 0 || off + len > (size_t)size) break;
        if ((p[off] & 0x1f) == 5) return 1;
        off += len;
    }
    return 0;
}

static int box_at(const unsigned char *buf, size_t len, size_t off, Box *out,
                  uint32_t *type)
{
    uint32_t size, t;
    size_t hdr = 8;
    if (off + 8 > len) return 0;
    size = be32(buf + off);
    t = be32(buf + off + 4);
    if (size == 1) {
        if (off + 16 > len) return 0;
        size = (uint32_t)be64(buf + off + 8);
        hdr = 16;
    } else if (size == 0) {
        size = (uint32_t)(len - off);
    }
    if (size < hdr || off + size > len) return 0;
    out->data = buf + off + hdr;
    out->len = size - hdr;
    out->total = size;
    *type = t;
    return 1;
}

static int find_child(const unsigned char *p, size_t len, uint32_t type, Box *out)
{
    size_t off = 0;
    while (off + 8 <= len) {
        Box b;
        uint32_t t;
        if (!box_at(p, len, off, &b, &t)) break;
        if (t == type) { *out = b; return 1; }
        off += b.total;
    }
    return 0;
}

static void parse_avcc(const unsigned char *p, size_t len, PfMp4Track *t)
{
    int count, i;
    size_t off = 6;
    if (len < 6) return;
    t->nal_len = (p[4] & 0x03) + 1;
    count = p[5] & 0x1f;
    off = 6;
    for (i = 0; i < count && off + 2 <= len; i++) {
        int n = be16(p + off);
        off += 2;
        if (n <= 0 || off + (size_t)n > len) break;
        if (i == 0 && n <= PF_MP4_MAX_SPS) {
            memcpy(t->sps, p + off, (size_t)n);
            t->sps_len = n;
        }
        off += (size_t)n;
    }
    if (off < len) {
        int n = p[off++];
        if (n > 0 && off + 2 <= len) {
            int pl = be16(p + off);
            off += 2;
            if (pl > 0 && pl <= PF_MP4_MAX_PPS && off + (size_t)pl <= len) {
                memcpy(t->pps, p + off, (size_t)pl);
                t->pps_len = pl;
            }
        }
    }
}

static void parse_esds(const unsigned char *p, size_t len, PfMp4Track *t)
{
    size_t i;
    for (i = 4; i + 2 <= len; i++) {
        if (p[i] == 0x05) {
            size_t j = i + 1;
            int length = 0, k;
            for (k = 0; k < 4 && j < len; k++) {
                unsigned char b = p[j++];
                length = (length << 7) | (b & 0x7f);
                if (!(b & 0x80)) break;
            }
            if (length > 0 && length <= PF_MP4_MAX_ASC && j + (size_t)length <= len) {
                memcpy(t->asc, p + j, (size_t)length);
                t->asc_len = length;
            }
            return;
        }
    }
}

static void parse_stsd(const Box *stsd, PfMp4Track *t)
{
    const unsigned char *p;
    size_t left;
    if (stsd->len < 8) return;
    p = stsd->data + 8;
    left = stsd->len - 8;
    while (left >= 8) {
        uint32_t size = be32(p);
        uint32_t type = be32(p + 4);
        if (size < 8 || size > left) break;
        if (type == 0x61766331 || type == 0x61766333) {      /* avc1 / avc3 */
            Box c;
            t->is_video = 1;
            pf_strlcpy(t->codec, "h264", sizeof(t->codec));
            if (size >= 36) {
                t->width = be16(p + 32);
                t->height = be16(p + 34);
            }
            if (size > 86 && find_child(p + 86, size - 86, 0x61766343, &c))
                parse_avcc(c.data, c.len, t);
        } else if (type == 0x6d703461) {                     /* mp4a */
            Box c;
            t->is_video = 0;
            pf_strlcpy(t->codec, "aac", sizeof(t->codec));
            if (size >= 36) {
                t->channels = be16(p + 24);
                t->sample_rate = (int)(be32(p + 32) >> 16);
            }
            if (size > 36 && find_child(p + 36, size - 36, 0x65736473, &c))
                parse_esds(c.data, c.len, t);
        }
        p += size;
        left -= size;
    }
}

static void parse_trak(const Box *trak, PfMp4Track *out)
{
    Box tkhd, mdia, mdhd, hdlr, minf, stbl, stsd;
    PfMp4Track t;
    memset(&t, 0, sizeof(t));
    if (find_child(trak->data, trak->len, 0x746b6864, &tkhd)) {
        uint32_t version = tkhd.len ? tkhd.data[0] : 0;
        size_t off = version == 1 ? 20 : 12;
        if (off + 4 <= tkhd.len) t.track_id = (int)be32(tkhd.data + off);
        if (version == 1) {
            if (tkhd.len >= 96) {
                t.width = (int)(be32(tkhd.data + 88) >> 16);
                t.height = (int)(be32(tkhd.data + 92) >> 16);
            }
        } else if (tkhd.len >= 84) {
            t.width = (int)(be32(tkhd.data + 76) >> 16);
            t.height = (int)(be32(tkhd.data + 80) >> 16);
        }
    }
    if (!find_child(trak->data, trak->len, 0x6d646961, &mdia)) return;
    if (find_child(mdia.data, mdia.len, 0x6d646864, &mdhd)) {
        uint32_t version = mdhd.len ? mdhd.data[0] : 0;
        size_t off = 4 + (version == 1 ? 16 : 8);
        if (off + 4 <= mdhd.len) t.timescale = (int)be32(mdhd.data + off);
    }
    if (find_child(mdia.data, mdia.len, 0x68646c72, &hdlr) && hdlr.len >= 12) {
        uint32_t handler = be32(hdlr.data + 8);
        if (handler == 0x76696465) t.is_video = 1;        /* vide */
        else if (handler == 0x736f756e) t.is_video = 0;   /* soun */
        else return;
    } else {
        return;
    }
    if (!find_child(mdia.data, mdia.len, 0x6d696e66, &minf)) return;
    if (!find_child(minf.data, minf.len, 0x7374626c, &stbl)) return;
    if (!find_child(stbl.data, stbl.len, 0x73747364, &stsd)) return;
    parse_stsd(&stsd, &t);
    *out = t;
}

PfResult pf_mp4_parse_init(const unsigned char *buf, size_t len,
                           PfMp4Track *video, PfMp4Track *audio)
{
    Box moov;
    size_t off = 0;
    int found = 0;
    if (!buf) return PF_E_ARG;
    while (off + 8 <= len) {
        Box b;
        uint32_t t;
        if (!box_at(buf, len, off, &b, &t)) break;
        if (t == 0x6d6f6f76) { moov = b; found = 1; break; }
        off += b.total;
    }
    if (!found) return PF_E_PARSE;
    off = 0;
    while (off + 8 <= moov.len) {
        Box b;
        uint32_t t;
        PfMp4Track track;
        if (!box_at(moov.data, moov.len, off, &b, &t)) break;
        if (t == 0x7472616b) {                          /* trak */
            memset(&track, 0, sizeof(track));
            parse_trak(&b, &track);
            if (track.is_video && video && track.track_id) *video = track;
            else if (!track.is_video && audio && track.track_id) *audio = track;
        }
        off += b.total;
    }
    if (!(video && video->track_id) && !(audio && audio->track_id))
        return PF_E_PARSE;
    return PF_OK;
}

PfResult pf_mp4_parse_fragment(const unsigned char *buf, size_t len,
                               int wanted_track, PfMp4Fragment *out,
                               size_t *advance)
{
    Box moof, mdat;
    const unsigned char *moof_start = NULL;
    size_t off = 0;
    int have_moof = 0, have_mdat = 0;
    PfMp4Fragment frag;
    uint32_t traf_default_duration = 0, traf_default_size = 0;
    uint32_t traf_default_flags = 0;
    int track_id = 0;

    memset(&frag, 0, sizeof(frag));
    memset(&mdat, 0, sizeof(mdat));
    while (off + 8 <= len) {
        Box b;
        uint32_t t;
        if (!box_at(buf, len, off, &b, &t)) break;
        if (t == 0x6d6f6f66) {
            moof = b;
            moof_start = buf + off;
            have_moof = 1;
        } else if (t == 0x6d646174) {
            mdat = b;
            have_mdat = 1;
        }
        off += b.total;
        if (have_moof && have_mdat) break;
    }
    if (!have_moof || !have_mdat || !moof_start) return PF_E_PARSE;

    off = 0;
    while (off + 8 <= moof.len) {
        Box traf;
        uint32_t t;
        size_t toff = 0;
        if (!box_at(moof.data, moof.len, off, &traf, &t)) break;
        if (t != 0x74726166) { off += traf.total; continue; }   /* traf */
        track_id = 0;
        traf_default_duration = traf_default_size = traf_default_flags = 0;
        while (toff + 8 <= traf.len) {
            Box b;
            uint32_t bt;
            if (!box_at(traf.data, traf.len, toff, &b, &bt)) break;
            if (bt == 0x74666864) {                              /* tfhd */
                uint32_t flags = b.len >= 4 ? be32(b.data) & 0xffffff : 0;
                size_t p = 4;
                if (p + 4 > b.len) break;
                track_id = (int)be32(b.data + p);
                p += 4;
                if (flags & 0x1) p += 8;
                if (flags & 0x2) p += 4;
                if ((flags & 0x8) && p + 4 <= b.len) {
                    traf_default_duration = be32(b.data + p);
                    p += 4;
                }
                if ((flags & 0x10) && p + 4 <= b.len) {
                    traf_default_size = be32(b.data + p);
                    p += 4;
                }
                if ((flags & 0x20) && p + 4 <= b.len)
                    traf_default_flags = be32(b.data + p);
            } else if (bt == 0x7472756e) {                        /* trun */
                if (wanted_track && track_id && track_id != wanted_track) {
                    toff += b.total;
                    continue;
                }
                uint32_t version_flags = b.len >= 4 ? be32(b.data) : 0;
                uint32_t flags = version_flags & 0xffffff;
                size_t p = 4;
                uint32_t count, i;
                int32_t data_offset = 0;
                uint64_t data_pos;
                size_t moof_off = (size_t)(moof_start - buf);
                if (p + 4 > b.len) break;
                count = be32(b.data + p);
                p += 4;
                if (flags & 0x1) {
                    if (p + 4 > b.len) break;
                    data_offset = (int32_t)be32(b.data + p);
                    p += 4;
                }
                if (flags & 0x4) p += 4;
                /* trun data_offset is signed and relative to the moof start;
                 * a negative value points before the moof but must still land
                 * inside the buffer.  Keep the position in uint64_t so neither
                 * the signed add nor the per-sample bounds check can wrap. */
                if (flags & 0x1) {
                    int64_t base = (int64_t)moof_off + (int64_t)data_offset;
                    if (base < 0 || (uint64_t)base > (uint64_t)len) break;
                    data_pos = (uint64_t)base;
                } else {
                    data_pos = (uint64_t)(size_t)(mdat.data - buf);
                }
                frag.track_id = track_id;
                for (i = 0; i < count && frag.sample_count < PF_MP4_MAX_SAMPLES; i++) {
                    uint32_t duration = traf_default_duration;
                    uint32_t size = traf_default_size;
                    uint32_t sflags = traf_default_flags;
                    PfMp4Sample *s = &frag.samples[frag.sample_count];
                    if ((flags & 0x100) && p + 4 <= b.len) { duration = be32(b.data + p); p += 4; }
                    if ((flags & 0x200) && p + 4 <= b.len) { size = be32(b.data + p); p += 4; }
                    if ((flags & 0x400) && p + 4 <= b.len) { sflags = be32(b.data + p); p += 4; }
                    if (flags & 0x800) p += 4;
                    if (size == 0 || size > (uint32_t)INT_MAX) break;
                    if (data_pos > (uint64_t)len ||
                        (uint64_t)size > (uint64_t)len - data_pos) break;
                    s->data = buf + (size_t)data_pos;
                    s->size = (int)size;
                    s->duration = (int)duration;
                    s->keyframe = (sflags & 0x10000) ? 0 : 1;
                    if (sample_has_idr(s->data, s->size)) s->keyframe = 1;
                    data_pos += size;
                    frag.sample_count++;
                }
            }
            toff += b.total;
        }
        if (frag.sample_count > 0) break;
        off += traf.total;
    }
    if (frag.sample_count == 0) return PF_E_PARSE;
    *out = frag;
    if (advance) *advance = moof_start - buf + (moof.total + mdat.total);
    return PF_OK;
}

/* --------------------------------------------------------- classic output */

typedef struct {
    unsigned char *b;
    size_t cap;
    size_t n;
    int fail;
} W;

static void w8(W *w, unsigned v) { if (w->n < w->cap) w->b[w->n++] = (unsigned char)v; else w->fail = 1; }
static void w16(W *w, unsigned v) { w8(w, v >> 8); w8(w, v); }
static void w32(W *w, uint32_t v) { w8(w, v >> 24); w8(w, v >> 16); w8(w, v >> 8); w8(w, v); }
static void wmem(W *w, const void *p, size_t n)
{
    if (w->n + n > w->cap) { w->fail = 1; return; }
    memcpy(w->b + w->n, p, n);
    w->n += n;
}
static size_t wbegin(W *w, const char *type)
{
    size_t at = w->n;
    w32(w, 0);
    wmem(w, type, 4);
    return at;
}
static void wend(W *w, size_t at)
{
    if (w->fail) return;
    w->b[at + 0] = (unsigned char)((w->n - at) >> 24);
    w->b[at + 1] = (unsigned char)((w->n - at) >> 16);
    w->b[at + 2] = (unsigned char)((w->n - at) >> 8);
    w->b[at + 3] = (unsigned char)(w->n - at);
}

size_t pf_mp4_write_classic(const PfMp4Track *track, const PfMp4Fragment *frag,
                            unsigned char *out, size_t cap)
{
    W w;
    size_t moov, mvhd, trak, tkhd, mdia, mdhd, hdlr, minf, vmhd, dinf, dref, stbl;
    size_t stsd, avc1, avcc, stts, stsc, stsz, stco, mdat, stco_entry;
    unsigned i, duration = 0, keyframes = 0;
    int all_key;

    if (!track || !frag || !out || frag->sample_count <= 0) return 0;
    w.b = out;
    w.cap = cap;
    w.n = 0;
    w.fail = 0;
    for (i = 0; i < (unsigned)frag->sample_count; i++) {
        duration += (unsigned)frag->samples[i].duration;
        if (frag->samples[i].keyframe) keyframes++;
    }
    all_key = keyframes == (unsigned)frag->sample_count;

    moov = wbegin(&w, "ftyp");
    wmem(&w, "isom", 4);
    w32(&w, 0x200);
    wmem(&w, "isom", 4);
    wmem(&w, "iso2", 4);
    wmem(&w, "avc1", 4);
    wmem(&w, "mp41", 4);
    wend(&w, moov);

    moov = wbegin(&w, "moov");
    {
        mvhd = wbegin(&w, "mvhd");
        w32(&w, 0);
        w32(&w, 0);
        w32(&w, 0);
        w32(&w, (uint32_t)track->timescale);
        w32(&w, duration);
        w32(&w, 0x00010000);
        w16(&w, 0x0100);
        wmem(&w, "\0\0\0\0\0\0\0\0\0\0", 10);
        {
            static const uint32_t identity[9] = {
                0x00010000, 0, 0, 0, 0x00010000, 0, 0, 0, 0x40000000
            };
            for (i = 0; i < 9; i++) w32(&w, identity[i]);
        }
        for (i = 0; i < 6; i++) w32(&w, 0);
        w32(&w, 2);
        wend(&w, mvhd);
    }
    trak = wbegin(&w, "trak");
    tkhd = wbegin(&w, "tkhd");
    w32(&w, 0x00000007);
    w32(&w, 0);
    w32(&w, 0);
    w32(&w, 1);
    w32(&w, 0);
    w32(&w, duration);
    w32(&w, 0);
    w32(&w, 0);
    w16(&w, 0);
    w16(&w, 0);
    w16(&w, 0);
    w16(&w, 0);
    {
        static const uint32_t identity[9] = {
            0x00010000, 0, 0, 0, 0x00010000, 0, 0, 0, 0x40000000
        };
        for (i = 0; i < 9; i++) w32(&w, identity[i]);
    }
    w32(&w, (uint32_t)track->width << 16);
    w32(&w, (uint32_t)track->height << 16);
    wend(&w, tkhd);

    mdia = wbegin(&w, "mdia");
    mdhd = wbegin(&w, "mdhd");
    w32(&w, 0);
    w32(&w, 0);
    w32(&w, 0);
    w32(&w, (uint32_t)track->timescale);
    w32(&w, duration);
    w16(&w, 0x55c4);
    w16(&w, 0);
    wend(&w, mdhd);
    hdlr = wbegin(&w, "hdlr");
    w32(&w, 0);
    w32(&w, 0);
    wmem(&w, "vide", 4);
    for (i = 0; i < 3; i++) w32(&w, 0);
    wmem(&w, "VideoHandler\0", 13);
    wend(&w, hdlr);

    minf = wbegin(&w, "minf");
    vmhd = wbegin(&w, "vmhd");
    w32(&w, 1);
    w16(&w, 0);
    w16(&w, 0);
    w16(&w, 0);
    w16(&w, 0);
    wend(&w, vmhd);
    dinf = wbegin(&w, "dinf");
    dref = wbegin(&w, "dref");
    w32(&w, 0);
    w32(&w, 1);
    {
        size_t url = wbegin(&w, "url ");
        w32(&w, 1);
        wend(&w, url);
    }
    wend(&w, dref);
    wend(&w, dinf);

    stbl = wbegin(&w, "stbl");
    stsd = wbegin(&w, "stsd");
    w32(&w, 0);
    w32(&w, 1);
    avc1 = wbegin(&w, "avc1");
    for (i = 0; i < 6; i++) w8(&w, 0);
    w16(&w, 1);
    for (i = 0; i < 16; i++) w8(&w, 0);
    w16(&w, (unsigned)track->width);
    w16(&w, (unsigned)track->height);
    w32(&w, 0x00480000);
    w32(&w, 0x00480000);
    w32(&w, 0);
    w16(&w, 1);
    for (i = 0; i < 32; i++) w8(&w, 0);
    w16(&w, 0x0018);
    w16(&w, 0xffff);
    avcc = wbegin(&w, "avcC");
    w8(&w, 1);
    w8(&w, track->sps_len > 1 ? track->sps[1] : 0x42);
    w8(&w, track->sps_len > 2 ? track->sps[2] : 0);
    w8(&w, track->sps_len > 3 ? track->sps[3] : 0x1e);
    w8(&w, 0xff);
    w8(&w, 0xe1);
    w16(&w, (unsigned)track->sps_len);
    wmem(&w, track->sps, (size_t)track->sps_len);
    w8(&w, 1);
    w16(&w, (unsigned)track->pps_len);
    wmem(&w, track->pps, (size_t)track->pps_len);
    wend(&w, avcc);
    wend(&w, avc1);
    wend(&w, stsd);

    stts = wbegin(&w, "stts");
    w32(&w, 0);
    w32(&w, (uint32_t)frag->sample_count);
    for (i = 0; i < (unsigned)frag->sample_count; i++) {
        w32(&w, 1);
        w32(&w, (uint32_t)frag->samples[i].duration);
    }
    wend(&w, stts);

    stsc = wbegin(&w, "stsc");
    w32(&w, 0);
    w32(&w, 1);
    w32(&w, 1);
    w32(&w, (uint32_t)frag->sample_count);
    w32(&w, 1);
    wend(&w, stsc);

    stsz = wbegin(&w, "stsz");
    w32(&w, 0);
    w32(&w, 0);
    w32(&w, (uint32_t)frag->sample_count);
    for (i = 0; i < (unsigned)frag->sample_count; i++)
        w32(&w, (uint32_t)frag->samples[i].size);
    wend(&w, stsz);

    stco = wbegin(&w, "stco");
    w32(&w, 0);
    w32(&w, 1);
    stco_entry = w.n;
    w32(&w, 0);
    wend(&w, stco);

    if (!all_key) {
        size_t stss = wbegin(&w, "stss");
        w32(&w, 0);
        w32(&w, keyframes);
        for (i = 0; i < (unsigned)frag->sample_count; i++)
            if (frag->samples[i].keyframe) w32(&w, i + 1);
        wend(&w, stss);
    }
    wend(&w, stbl);
    wend(&w, minf);
    wend(&w, mdia);
    wend(&w, trak);
    wend(&w, moov);

    if (w.fail) return 0;
    {
        uint32_t payload = (uint32_t)(w.n + 8);
        w.b[stco_entry + 0] = (unsigned char)(payload >> 24);
        w.b[stco_entry + 1] = (unsigned char)(payload >> 16);
        w.b[stco_entry + 2] = (unsigned char)(payload >> 8);
        w.b[stco_entry + 3] = (unsigned char)payload;
    }
    mdat = wbegin(&w, "mdat");
    for (i = 0; i < (unsigned)frag->sample_count; i++)
        wmem(&w, frag->samples[i].data, (size_t)frag->samples[i].size);
    wend(&w, mdat);
    if (w.fail) return 0;
    return w.n;
}
