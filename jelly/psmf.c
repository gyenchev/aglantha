/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "jelly/psmf.h"
#include "base/mem.h"

/* --------------------------------------------------------------- bit writer */

typedef struct {
    uint8_t b[16];
    int n;      /* bytes written */
    uint8_t cur;
    int bits;
} BitW;

static void bw_put(BitW *w, unsigned v, int nbits)
{
    int i;
    for (i = nbits - 1; i >= 0; i--) {
        w->cur = (uint8_t)((w->cur << 1) | ((v >> i) & 1));
        if (++w->bits == 8) {
            if (w->n < (int)sizeof(w->b)) w->b[w->n++] = w->cur;
            w->cur = 0;
            w->bits = 0;
        }
    }
}

static void bw_flush(BitW *w)
{
    if (w->bits && w->n < (int)sizeof(w->b))
        w->b[w->n++] = (uint8_t)(w->cur << (8 - w->bits));
    w->cur = 0;
    w->bits = 0;
}

/* -------------------------------------------------------- packet builders */

/* Pack header for a given SCR in 27 MHz ticks (90 kHz * 300). */
static int build_pack_header(uint8_t *out, int scr27)
{
    int base = scr27 / 300;
    int ext = scr27 % 300;
    BitW bw;
    memset(&bw, 0, sizeof(bw));
    bw_put(&bw, 1, 2);
    bw_put(&bw, (unsigned)((base >> 30) & 7), 3);
    bw_put(&bw, 1, 1);
    bw_put(&bw, (unsigned)((base >> 15) & 0x7FFF), 15);
    bw_put(&bw, 1, 1);
    bw_put(&bw, (unsigned)(base & 0x7FFF), 15);
    bw_put(&bw, 1, 1);
    bw_put(&bw, (unsigned)ext, 9);
    bw_put(&bw, 1, 1);
    bw_put(&bw, PF_PSMF_MUX_RATE, 22);
    bw_put(&bw, 1, 1);
    bw_put(&bw, 1, 1);
    bw_put(&bw, 0x1F, 5);
    bw_put(&bw, 0, 3);
    bw_flush(&bw);
    out[0] = 0; out[1] = 0; out[2] = 1; out[3] = 0xBA;
    memcpy(out + 4, bw.b, 10);
    return 14;
}

static void encode_ts(uint8_t *out, int prefix, uint32_t ts)
{
    out[0] = (uint8_t)((prefix << 4) | (((ts >> 30) & 7) << 1) | 1);
    out[1] = (uint8_t)((ts >> 22) & 0xFF);
    out[2] = (uint8_t)(((((ts >> 15) & 0x7F) << 1) | 1));
    out[3] = (uint8_t)((ts >> 7) & 0xFF);
    out[4] = (uint8_t)(((ts & 0x7F) << 1) | 1);
}

/* Video PES header.  pts < 0 writes a header without timestamps.  The first
 * PES of a GOP also carries the P-STD buffer extension, as in Sony's PMFs. */
static int build_video_pes(uint8_t *out, int payload, int pts, int dts,
                           int chunk_start)
{
    int n = 0;
    out[0] = 0; out[1] = 0; out[2] = 1; out[3] = 0xE0;
    if (pts < 0) {
        n = 3 + payload;
        out[4] = (uint8_t)(n >> 8);
        out[5] = (uint8_t)n;
        out[6] = 0x80; out[7] = 0; out[8] = 0;
        return 9;
    }
    n = (chunk_start ? 16 : 13) + payload;
    out[4] = (uint8_t)(n >> 8);
    out[5] = (uint8_t)n;
    out[6] = 0x81;
    if (chunk_start) {
        out[7] = 0xC1;             /* PTS + DTS + PES extension */
        out[8] = 0x0D;             /* 10 timestamp bytes + 3 extension */
        encode_ts(out + 9, 3, (uint32_t)pts);
        encode_ts(out + 14, 1, (uint32_t)dts);
        out[19] = 0x1E;
        out[20] = 0x60;
        out[21] = 0x55;            /* P-STD buffer: 85 KiB */
        return 22;
    }
    out[7] = 0xC0;                 /* PTS + DTS */
    out[8] = 0x0A;
    encode_ts(out + 9, 3, (uint32_t)pts);
    encode_ts(out + 14, 1, (uint32_t)dts);
    return 19;
}

/* Private stream 2 AU-size table (one entry per frame in the GOP).  The four
 * u16 header fields are the pack offsets (relative to the chunk) that hold
 * the last byte of each of the first four pictures. */
static int build_ep_map(uint8_t *out, const uint32_t *sizes, int count,
                        const uint32_t *first_packs)
{
    int i, n = 0;
    int table_size = 2 + count * 4;
    out[0] = 0; out[1] = 0; out[2] = 1; out[3] = 0xBF;
    n = 6;                         /* start code + PES_packet_length */
    out[n++] = 0x01;
    out[n++] = 0xE0;
    for (i = 0; i < 4; i++) {
        out[n++] = (uint8_t)(first_packs[i] >> 8);
        out[n++] = (uint8_t)first_packs[i];
    }
    out[n++] = 0; out[n++] = 0; out[n++] = 0; out[n++] = 0;
    out[n++] = (uint8_t)(table_size >> 8);
    out[n++] = (uint8_t)table_size;
    out[n++] = (uint8_t)(count >> 8);
    out[n++] = (uint8_t)count;
    for (i = 0; i < count; i++) {
        out[n++] = 0x00;
        /* The last entry marks the end of the GOP; the Media Engine waits
         * for another frame forever if it is set like the others. */
        out[n++] = (uint8_t)(i + 1 < count ? 0x80 : 0x00);
        out[n++] = (uint8_t)(sizes[i] >> 8);
        out[n++] = (uint8_t)sizes[i];
    }
    {
        int len = n - 6;
        out[4] = (uint8_t)(len >> 8);
        out[5] = (uint8_t)len;
    }
    return n;
}

static int build_padding(uint8_t *out, int total)
{
    int n, i;
    if (total <= 0) return 0;
    n = total - 6;
    if (n < 0) return 0;
    out[0] = 0; out[1] = 0; out[2] = 1; out[3] = 0xBE;
    out[4] = (uint8_t)(n >> 8);
    out[5] = (uint8_t)n;
    for (i = 0; i < n; i++) out[6 + i] = 0xFF;
    return total;
}

/* ------------------------------------------------------------ AVC samples */


/* ----------------------------------------------------------- SPS rewriting */
/* Jellyfin scales to fit the aspect ratio (e.g. 480x204).  The PSP Media
 * Engine only accepts macroblock-aligned pictures, so drop the SPS cropping
 * offsets: the coded 480x208 surface decodes and the player shows the real
 * 204 rows. */

typedef struct {
    const uint8_t *d;
    int bits;
    int pos;
} BitR;

static int br_bit(BitR *r)
{
    int v;
    if (r->pos >= r->bits) return 0;
    v = (r->d[r->pos >> 3] >> (7 - (r->pos & 7))) & 1;
    r->pos++;
    return v;
}

static unsigned br_u(BitR *r, int n)
{
    unsigned v = 0;
    while (n-- > 0) v = (v << 1) | (unsigned)br_bit(r);
    return v;
}

static unsigned br_ue(BitR *r)
{
    int zeros = 0;
    unsigned v;
    while (br_bit(r) == 0 && zeros < 32) zeros++;
    if (zeros == 0) return 0;
    v = (1u << zeros) - 1u + br_u(r, zeros);
    return v;
}

static int sps_psp_fix(const uint8_t *nal, int len, uint8_t *out, int cap)
{
    uint8_t rbsp[256];
    uint8_t bits[2048];
    uint8_t nb[2048];
    uint8_t patched[256];
    int rlen = 0, nbits, i, zero = 0, crop_pos, after_crop, refs_pos, refs_end;
    int newbits = 0, wr = 0, have_crop = 0, refs = 0, changed = 0, vui = 0;
    BitR r;
    unsigned profile, poc;

    if (len < 8 || (nal[0] & 0x1f) != 7) return 0;
    for (i = 1; i < len && rlen < (int)sizeof(rbsp); i++) {
        if (zero >= 2 && nal[i] == 3) { zero = 0; continue; }
        rbsp[rlen++] = nal[i];
        if (nal[i] == 0) zero++; else zero = 0;
    }
    nbits = rlen * 8;
    for (i = 0; i < nbits; i++)
        bits[i] = (uint8_t)((rbsp[i >> 3] >> (7 - (i & 7))) & 1);

    r.d = rbsp;
    r.bits = nbits;
    r.pos = 0;
    profile = br_u(&r, 8);
    br_u(&r, 8);
    br_u(&r, 8);
    br_ue(&r);                          /* seq_parameter_set_id */
    if (profile == 100 || profile == 110 || profile == 122 || profile == 244 ||
        profile == 44 || profile == 83 || profile == 86 || profile == 118 ||
        profile == 128 || profile == 138 || profile == 139 || profile == 134 ||
        profile == 135) {
        unsigned chroma = br_ue(&r);
        if (chroma == 3) br_u(&r, 1);
        br_ue(&r); br_ue(&r);
        br_u(&r, 1);
        if (br_u(&r, 1)) {
            int lists = chroma != 3 ? 8 : 12, l;
            for (l = 0; l < lists; l++) {
                if (br_u(&r, 1)) {
                    int size = l < 6 ? 16 : 64, k, last = 8, next = 8;
                    for (k = 0; k < size; k++) {
                        if (next != 0)
                            next = (int)((last + (int)br_ue(&r) + 256) % 256);
                        last = next == 0 ? last : next;
                    }
                }
            }
        }
    }
    br_ue(&r);                          /* log2_max_frame_num_minus4 */
    poc = br_ue(&r);
    if (poc == 0) {
        br_ue(&r);
    } else if (poc == 1) {
        unsigned n;
        br_u(&r, 1);
        br_ue(&r); br_ue(&r);
        n = br_ue(&r);
        while (n-- > 0) br_ue(&r);
    }
    refs_pos = r.pos;
    refs = (int)br_ue(&r);              /* max_num_ref_frames */
    refs_end = r.pos;
    br_u(&r, 1);                        /* gaps_in_frame_num */
    br_ue(&r); br_ue(&r);               /* width / height in mbs */
    if (br_u(&r, 1) == 0) br_u(&r, 1);
    br_u(&r, 1);                        /* direct_8x8_inference */
    crop_pos = r.pos;
    have_crop = (int)br_u(&r, 1);
    after_crop = crop_pos + 1;
    if (have_crop) {
        br_ue(&r); br_ue(&r); br_ue(&r); br_ue(&r);
        after_crop = r.pos;
    }
    if (refs_pos <= 0 || crop_pos >= nbits) return 0;
    /* The Media Engine expects at least H.264 level 3.0 for 480-wide video;
     * software encoders may declare 2.1 for a small crop. */
    if (rbsp[2] < 30) {
        bits[16] = 0; bits[17] = 0; bits[18] = 0; bits[19] = 1;
        bits[20] = 1; bits[21] = 1; bits[22] = 1; bits[23] = 0;   /* 0x1E */
    }
    if (after_crop < nbits) vui = (int)br_u(&r, 1);
    changed = have_crop || refs > 2 || vui;
    if (!changed) return 0;
    refs = 2;

    /* Rebuild: prefix, ue(refs), between refs and crop, no crop flag, tail. */
    for (i = 0; i < refs_pos && wr < (int)sizeof(nb) * 8; i++) nb[wr++] = bits[i];
    {
        unsigned v = (unsigned)refs + 1u;
        int nz = 0;
        while ((v >> (nz + 1)) != 0) nz++;
        for (i = 0; i < nz && wr < (int)sizeof(nb) * 8; i++) nb[wr++] = 0;
        for (i = nz; i >= 0 && wr < (int)sizeof(nb) * 8; i--)
            nb[wr++] = (uint8_t)((v >> i) & 1);
    }
    for (i = refs_end; i < crop_pos && wr < (int)sizeof(nb) * 8; i++)
        nb[wr++] = bits[i];
    if (wr < (int)sizeof(nb) * 8) nb[wr++] = 0;     /* frame_cropping_flag = 0 */
    if (wr < (int)sizeof(nb) * 8) nb[wr++] = 0;     /* vui_parameters_present = 0 */
    if (wr < (int)sizeof(nb) * 8) nb[wr++] = 1;     /* rbsp_stop_one_bit */
    newbits = wr;

    memset(patched, 0, sizeof(patched));
    for (i = 0; i < newbits; i++)
        if (nb[i]) patched[i >> 3] |= (uint8_t)(0x80 >> (i & 7));

    out[0] = nal[0];
    zero = 0;
    rlen = 1;
    for (i = 0; i < (newbits + 7) / 8 && rlen + 2 < cap; i++) {
        uint8_t b = patched[i];
        if (zero >= 2 && b <= 3) { out[rlen++] = 3; zero = 0; }
        out[rlen++] = b;
        if (b == 0) zero++; else zero = 0;
    }
    return rlen;
}

/* Writes a NAL in Annex B form, patching SPS cropping when needed. */
static size_t nal_write(const uint8_t *data, int len, uint8_t *out, size_t cap)
{
    uint8_t fixed[256];
    int n = 0;
    if (len > 4 && (data[0] & 0x1f) == 7)
        n = sps_psp_fix(data, len, fixed, sizeof(fixed));
    if (n > 0) {
        if ((size_t)n + 4 > cap) return 0;
        out[0] = 0; out[1] = 0; out[2] = 0; out[3] = 1;
        memcpy(out + 4, fixed, (size_t)n);
        return (size_t)n + 4;
    }
    if ((size_t)len + 4 > cap) return 0;
    out[0] = 0; out[1] = 0; out[2] = 0; out[3] = 1;
    memcpy(out + 4, data, (size_t)len);
    return (size_t)len + 4;
}

static size_t nal_size(const uint8_t *data, int len)
{
    uint8_t fixed[256];
    int n = 0;
    if (len > 4 && (data[0] & 0x1f) == 7)
        n = sps_psp_fix(data, len, fixed, sizeof(fixed));
    return (size_t)(n > 0 ? n : len) + 4;
}

/* Sony's PMF streams start every access unit with an AUD; the Media Engine
 * uses it as the AU boundary.  The primary_pic_type byte is 0x10 for I and
 * 0x30 for P (0xF0, "all", also works). */
#define AUD_SIZE 6

/* Size of a sample once converted from length-prefixed NALs to Annex B. */
static int sample_has_params(const PfMp4Sample *s);
static size_t param_size(const PfMp4Track *t);
static size_t param_write(const PfMp4Track *t, uint8_t *out, size_t cap);

static size_t annexb_size(const PfMp4Sample *s, const PfMp4Track *t, int key)
{
    size_t off = 0, n = AUD_SIZE;
    if (key && !sample_has_params(s)) n += param_size(t);
    while (off + 4 <= (size_t)s->size) {
        uint32_t len = ((uint32_t)s->data[off] << 24) |
                       ((uint32_t)s->data[off + 1] << 16) |
                       ((uint32_t)s->data[off + 2] << 8) |
                       s->data[off + 3];
        off += 4;
        if (len == 0 || off + len > (size_t)s->size) break;
        n += nal_size(s->data + off, (int)len);
        off += len;
    }
    return n;
}

static size_t annexb_write(const PfMp4Sample *s, const PfMp4Track *t, int key,
                           uint8_t *out, size_t cap)
{
    static const uint8_t aud_hdr[5] = { 0x00, 0x00, 0x00, 0x01, 0x09 };
    size_t off = 0, n = 0;
    if (AUD_SIZE > cap) return 0;
    memcpy(out, aud_hdr, sizeof(aud_hdr));
    out[5] = (uint8_t)(key ? 0x10 : 0x30);
    n = AUD_SIZE;
    if (key && !sample_has_params(s))
        n += param_write(t, out + n, cap - n);
    while (off + 4 <= (size_t)s->size) {
        uint32_t len = ((uint32_t)s->data[off] << 24) |
                       ((uint32_t)s->data[off + 1] << 16) |
                       ((uint32_t)s->data[off + 2] << 8) |
                       s->data[off + 3];
        size_t wlen;
        off += 4;
        if (len == 0 || off + len > (size_t)s->size) break;
        wlen = nal_write(s->data + off, (int)len, out + n, cap - n);
        if (wlen == 0) break;
        n += wlen;
        off += len;
    }
    return n;
}

/* True when the first NAL of the sample is an SPS (encoders put SPS/PPS in
 * front of every IDR; only add the avcC copies when they are missing). */
static int sample_has_params(const PfMp4Sample *s)
{
    uint32_t len;
    if (s->size < 5) return 0;
    len = ((uint32_t)s->data[0] << 24) | ((uint32_t)s->data[1] << 16) |
          ((uint32_t)s->data[2] << 8) | s->data[3];
    if (len == 0 || (int)(len + 4) > s->size) return 0;
    return (s->data[4] & 0x1f) == 7;
}

static size_t param_size(const PfMp4Track *t)
{
    size_t n = 0;
    if (t->sps_len > 0) n += nal_size(t->sps, t->sps_len);
    if (t->pps_len > 0) n += nal_size(t->pps, t->pps_len);
    return n;
}

static size_t param_write(const PfMp4Track *t, uint8_t *out, size_t cap)
{
    size_t n = 0;
    if (t->sps_len > 0)
        n += nal_write(t->sps, t->sps_len, out + n, cap - n);
    if (t->pps_len > 0)
        n += nal_write(t->pps, t->pps_len, out + n, cap - n);
    return n;
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static void put_be16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put_be48(uint8_t *p, uint32_t v)
{
    uint64_t x = v;
    p[0] = (uint8_t)(x >> 40); p[1] = (uint8_t)(x >> 32);
    p[2] = (uint8_t)(x >> 24); p[3] = (uint8_t)(x >> 16);
    p[4] = (uint8_t)(x >> 8);  p[5] = (uint8_t)x;
}

/* --------------------------------------------------------------- muxer */

static void write_header(PfPsmf *m, size_t stream_size, uint32_t start,
                         uint32_t end)
{
    uint8_t *h = m->buf;
    memset(h, 0, PF_PSMF_HEADER_SIZE);
    memcpy(h, "PSMF", 4);
    memcpy(h + 4, "0014", 4);
    put_be32(h + 8, PF_PSMF_HEADER_SIZE);
    put_be32(h + 12, (uint32_t)stream_size);

    put_be32(h + 0x50, 0x3E);
    put_be48(h + 0x54, start);
    put_be48(h + 0x5A, end);
    put_be32(h + 0x60, PF_PSMF_MUX_RATE);
    put_be32(h + 0x64, start);
    h[0x68] = 1;                       /* video streams */
    h[0x69] = 1;                       /* audio streams (none) */
    put_be32(h + 0x6A, 0x24);
    put_be32(h + 0x70, start);
    put_be16(h + 0x74, 0);
    put_be32(h + 0x76, end);
    put_be16(h + 0x7A, 1);
    put_be32(h + 0x7C, 0x12);
    put_be16(h + 0x80, 1);
    h[0x82] = 0xE0;                    /* video stream id */
    h[0x83] = 0x00;
    h[0x84] = 0x20;
    h[0x85] = 0x55;                    /* P-STD buffer: 85 KiB */
    /* PSMF stores dimensions in units of 16; the stream may be e.g. 480x204
     * (16:9 inside the PSP screen), which the Media Engine still needs
     * described as the next whole macroblock row. */
    h[0x8E] = (uint8_t)((m->width + 15) / 16);
    h[0x8F] = (uint8_t)((m->height + 15) / 16);
}

PfResult pf_psmf_begin(PfPsmf *m, void *buf, size_t cap, int width, int height,
                       int timescale)
{
    if (!m || !buf || cap < PF_PSMF_HEADER_SIZE + PF_PSMF_PACK_SIZE ||
        width <= 0 || height <= 0)
        return PF_E_ARG;
    memset(m, 0, sizeof(*m));
    m->buf = (uint8_t *)buf;
    m->cap = cap;
    m->width = width;
    m->height = height;
    m->timescale = timescale > 0 ? timescale : 24000;
    m->scratch_cap = 512u * 1024u;
    m->scratch = (uint8_t *)pf_mem_alloc(m->scratch_cap);
    if (!m->scratch) return PF_E_MEM;
    m->len = PF_PSMF_HEADER_SIZE;
    /* A window is appended as it arrives; declare room for an hour so the
     * header never has to be rewritten while the decoder reads it. */
    write_header(m, 0x7FFFFF00u, PF_PSMF_START_PTS,
                 PF_PSMF_START_PTS + 90000u * 3600u);
    return PF_OK;
}

static const uint8_t sys_header_video[] = {
    0x00, 0x00, 0x01, 0xbb, 0x00, 0x0c, 0x80, 0xc3, 0x51,
    0x80, 0xf0, 0x7f, 0xb9, 0xe0, 0x55, 0xbd, 0xe0, 0x08,
};

/* Packs an AU occupies in this muxer (one AU starts a fresh pack). */
static int au_pack_count(size_t size, int chunk_start, size_t ep_len, int sys)
{
    size_t off = 0;
    int packs = 0, first = 1;
    while (off < size && packs < 4096) {
        size_t cap = PF_PSMF_PACK_SIZE - 14u -
                     (first ? (chunk_start ? 22u : 19u) : 9u) -
                     (first ? ep_len : 0) - (first && sys ? 18u : 0);
        size_t left = size - off;
        size_t take = left < cap ? left : cap;
        if (left <= cap && cap - take > 0 && cap - take < 6)
            take -= 6 - (cap - take);
        off += take;
        packs++;
        first = 0;
    }
    return packs;
}

/* Writes one sector worth of video payload with a fresh pack header. */
static int write_sector(PfPsmf *m, const uint8_t *payload, size_t len,
                        const uint32_t *ep_sizes, int ep_count,
                        const uint32_t *first_packs, int sys,
                        int chunk_start, int pts, int dts, int *scr)
{
    uint8_t *out;
    uint8_t ep[0x800];
    int ep_len = 0, pes_len, pad, total;
    int pes_hdr = chunk_start ? 22 : (pts >= 0 ? 19 : 9);
    size_t capacity;

    if (m->len + PF_PSMF_PACK_SIZE > m->cap) return -1;
    out = m->buf + m->len;
    if (ep_sizes && ep_count > 0)
        ep_len = build_ep_map(ep, ep_sizes, ep_count, first_packs);

    capacity = PF_PSMF_PACK_SIZE - 14u - (size_t)ep_len - (size_t)pes_hdr -
               (sys ? sizeof(sys_header_video) : 0);
    if (len > capacity) return -1;

    {
        int target = (pts - 56850) * 300;
        if (target < 0) target = 0;
        if (*scr + 44237 > target) *scr += 44237;
        else *scr = target;
    }
    total = build_pack_header(out, *scr);
    if (sys) {
        memcpy(out + total, sys_header_video, sizeof(sys_header_video));
        total += (int)sizeof(sys_header_video);
    }
    if (ep_len > 0) {
        memcpy(out + total, ep, (size_t)ep_len);
        total += ep_len;
    }
    pes_len = build_video_pes(out + total, (int)len, pts, dts, chunk_start);
    total += pes_len;
    if (total + (int)len > PF_PSMF_PACK_SIZE) return -1;
    memcpy(out + total, payload, len);
    total += (int)len;
    pad = build_padding(out + total, PF_PSMF_PACK_SIZE - total);
    total += pad;
    if (total != PF_PSMF_PACK_SIZE) return -1;
    m->len += PF_PSMF_PACK_SIZE;
    return 0;
}

PfResult pf_psmf_fragment(PfPsmf *m, const PfMp4Track *track,
                          const PfMp4Fragment *frag)
{
    uint8_t *au;
    uint32_t ep_sizes[PF_MP4_MAX_SAMPLES];
    int i;

    if (!m || !track || !frag || frag->sample_count <= 0) return PF_E_ARG;
    au = m->scratch;
    if (!au) return PF_E_MEM;
    if (!m->timescale) m->timescale = track->timescale;

    for (i = 0; i < frag->sample_count; i++) {
        const PfMp4Sample *s = &frag->samples[i];
        size_t n = 0, total, off = 0;
        uint32_t dur_ts = s->duration > 0 ? (uint32_t)s->duration
                                          : (uint32_t)m->timescale / 30u;
        uint32_t dur90 = (uint32_t)(((uint64_t)dur_ts * 90000u) /
                                    (uint32_t)m->timescale);
        uint32_t pts90 = PF_PSMF_START_PTS +
                         (uint32_t)(((uint64_t)m->ticks * 90000u) /
                                    (uint32_t)m->timescale);
        uint32_t dts90 = pts90 > dur90 ? pts90 - dur90 : pts90;
        int key = s->keyframe;
        int ep_count = 0;
        uint32_t ep_first[4] = { 0, 0, 0, 0 };

        if (annexb_size(s, track, key) > m->scratch_cap) {
            m->failed = 1;
            return PF_E_MEM;
        }
        n = annexb_write(s, track, key, au, m->scratch_cap);
        if (n == 0) continue;

        if (key) {
            /* AU-size index for the frames that follow this keyframe in the
             * fragment (the Media Engine uses it to find AU boundaries). */
            uint32_t sizes[PF_MP4_MAX_SAMPLES];
            int k;
            ep_count = 0;
            for (k = i; k < frag->sample_count && ep_count < PF_MP4_MAX_SAMPLES; k++) {
                size_t sz = annexb_size(&frag->samples[k], track,
                                        frag->samples[k].keyframe);
                if (k > i && frag->samples[k].keyframe) break;
                if (sz > 0xFFFF) break;
                sizes[ep_count++] = (uint32_t)sz;
            }
            for (k = 0; k < ep_count; k++) ep_sizes[k] = sizes[k];
            /* Packs holding the last byte of the first four pictures. */
            {
                size_t eplen = (size_t)(24 + ep_count * 4);
                int pack = 0, p;
                for (p = 0; p < 4 && p < ep_count; p++) {
                    pack += au_pack_count(sizes[p], 1, p == 0 ? eplen : 0,
                                          p == 0 && m->au_count == 0);
                    ep_first[p] = (uint32_t)(pack - 1);
                }
                for (; p < 4; p++) ep_first[p] = ep_first[ep_count - 1];
            }
        }

        total = n;
        while (off < total) {
            int first = (off == 0);
            int chunk_start = first && key;
            /* Only the very first pack of the file carries the system header;
             * every later GOP starts with just the index + video PES. */
            int sys = chunk_start && m->au_count == 0;
            const uint32_t *eps = (first && ep_count > 0) ? ep_sizes : NULL;
            int epn = (first && ep_count > 0) ? ep_count : 0;
            size_t len = total - off;
            int pes_hdr = chunk_start ? 22 : (first ? 19 : 9);
            size_t capacity = PF_PSMF_PACK_SIZE - 14u - (size_t)pes_hdr -
                              (eps ? (size_t)(24 + epn * 4) : 0) -
                              (sys ? sizeof(sys_header_video) : 0);
            size_t take;
            if (len > capacity) take = capacity;
            else {
                take = len;
                /* Avoid leaving a 1..5 byte padding packet. */
                if (capacity - take > 0 && capacity - take < 6) take -= 6 - (capacity - take);
            }
            if (write_sector(m, au + off, take, eps, epn, ep_first, sys,
                             chunk_start, first ? (int)pts90 : -1,
                             first ? (int)dts90 : -1, &m->scr) != 0) {
                m->failed = 1;
                return PF_E_MEM;
            }
            off += take;
            if (take == 0) break;
        }
        m->ticks += dur_ts;
        m->frame_dur = dur90;
        m->au_count++;
    }
    return PF_OK;
}

size_t pf_psmf_finish(PfPsmf *m)
{
    uint32_t end;
    size_t len;
    if (!m) return 0;
    if (m->scratch) { pf_mem_free(m->scratch); m->scratch = NULL; }
    if (m->failed) return 0;
    end = PF_PSMF_START_PTS + 90000u +
          (uint32_t)(((uint64_t)m->ticks * 90000u) / (uint32_t)m->timescale);
    write_header(m, m->len - PF_PSMF_HEADER_SIZE, PF_PSMF_START_PTS, end);
    len = m->len;
    return len;
}

int pf_psmf_frames(const PfPsmf *m) { return m ? m->au_count : 0; }
